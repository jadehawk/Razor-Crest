#if CROSSPOINT_DESSEN_APPS
#include <BoardConfig.h>
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include "activities/settings/AudiobookSession.h"
#endif
#include "DessenAppActivity.h"

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <esp_random.h>
#include <sdk/dessen_abi.h>  // DSN_HOME_*

#include <cstdio>
#include <utility>
#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <esp_attr.h>
#include <esp_system.h>
#include <wolfssl/wolfcrypt/aes.h>

#include <algorithm>
#include <cstring>
#endif

#include "MappedInputManager.h"
#include "StatsImportActivity.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "network/HttpDownloader.h"
#include "network/MetalioWifiDiagnostics.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"
#include "util/ReadingHistoryMigration.h"

namespace fui = freeink::ui;

namespace {
void cleanupDessenTemporaryFiles() {
  Storage.remove("/.crosspoint/dsn-write.tmp");
  std::string path, normalized;
  if (Storage.readFileToString("DSN", "/.crosspoint/dsn-download.tmp", 512, path) &&
      DessenPermissions::canonical(path, normalized) && normalized.ends_with(".part"))
    Storage.remove(path.c_str());
  Storage.remove("/.crosspoint/dsn-download.tmp");
}
}  // namespace

extern void silentRestartToDessen(const std::string& appPath);
extern void silentRestart();

namespace {
constexpr unsigned long FORCE_QUIT_HOLD_MS = 1000;
// Instruction budget per render pass, so a busy app still yields to the UI.
// A compute-heavy app advances STEP_BUDGET*MAX_STEPS_PER_RENDER instructions per
// render pass; passes are separated by the ~10ms UI-loop tick, so fewer, larger
// passes mean less wall-clock spent waiting between them. Force-quit (the Back
// long-press) is checked in loop() before the render lock, so raising this does
// not slow it. ponytail: tuned by eye; raise if a heavy app's first frame drags.
constexpr uint32_t STEP_BUDGET = 200000;
constexpr int MAX_STEPS_PER_RENDER = 16;

bool hasEvent(const fui::InputSnapshot& s) {
  return s.confirm || s.back || s.prev || s.next || s.focusPrev || s.focusNext || (s.touchReleased && s.touchX >= 0);
}
}  // namespace

DessenAppActivity::DessenAppActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string appPath,
                                     bool homeLauncher)
    : Activity("DessenApp", renderer, mappedInput),
      appPath(std::move(appPath)),
      homeLauncher(homeLauncher),
      uiTarget(makeUiTarget(renderer)) {
#ifdef BOARD_HAS_PSRAM
  host.setPsram(true);
#endif
  // Fixed-size app fonts are independent of theme font scaling.
#ifndef OMIT_FONTS
  uiTarget.setFont(fui::GfxRendererTarget::FONT_NOTOSANS_12, NOTOSANS_12_FONT_ID);
  uiTarget.setFont(fui::GfxRendererTarget::FONT_NOTOSANS_14, NOTOSANS_14_FONT_ID);
  uiTarget.setFont(fui::GfxRendererTarget::FONT_NOTOSANS_16, NOTOSANS_16_FONT_ID);
  uiTarget.setFont(fui::GfxRendererTarget::FONT_NOTOSANS_18, NOTOSANS_18_FONT_ID);
#else
  uiTarget.setFont(fui::GfxRendererTarget::FONT_NOTOSANS_12, NOTOSANS_14_FONT_ID);
  uiTarget.setFont(fui::GfxRendererTarget::FONT_NOTOSANS_14, NOTOSANS_14_FONT_ID);
  uiTarget.setFont(fui::GfxRendererTarget::FONT_NOTOSANS_16, NOTOSANS_14_FONT_ID);
  uiTarget.setFont(fui::GfxRendererTarget::FONT_NOTOSANS_18, NOTOSANS_14_FONT_ID);
#endif
}

#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS

namespace {
constexpr uint32_t SNAPSHOT_BLOCK = 256;
constexpr uint32_t SNAPSHOT_TAG = 16;
constexpr uint32_t RESUME_MAGIC = 0xD5C03A91;
constexpr uint32_t NETWORK_MAGIC = 0xD5C03A92;
constexpr uint32_t LAUNCH_MAGIC = 0xD5C03A93;
constexpr const char* REQUEST_SNAPSHOT = "/.crosspoint/dsn-request.snapshot";
constexpr const char* VM_SNAPSHOT = "/.crosspoint/dsn-vm.snapshot";
constexpr const char* RESPONSE_SNAPSHOT = "/.crosspoint/dsn-response.snapshot";

struct ResumeTicket {
  uint32_t magic;
  char appPath[192];
  uint8_t key[32], manifestDigest[32];
  dessen::FreeInkHost::Continuation continuation;
  uint32_t responseOffset, responseSize, requestSize;
  int result;
  bool homeLauncher;
};
alignas(ResumeTicket) RTC_NOINIT_ATTR uint8_t rebootTicketStorage[sizeof(ResumeTicket)];
ResumeTicket& rebootTicket = *reinterpret_cast<ResumeTicket*>(rebootTicketStorage);
ResumeTicket activeTicket{};
bool haveResume = false;
bool haveNetwork = false;
bool haveLaunchRetry = false;

void clearTicket(ResumeTicket& ticket) {
  volatile uint8_t* bytes = reinterpret_cast<volatile uint8_t*>(&ticket);
  for (size_t i = 0; i < sizeof(ticket); ++i) bytes[i] = 0;
}

bool transferSnapshot(HalFile& file, uint8_t* memory, uint32_t size, const uint8_t* key, bool save,
                      uint8_t domain = 0) {
  auto aes = makeUniqueNoThrow<Aes>();
  auto scratch = makeUniqueNoThrow<uint8_t[]>(SNAPSHOT_BLOCK + SNAPSHOT_TAG);
  if (!aes || !scratch || wc_AesInit(aes.get(), nullptr, INVALID_DEVID) != 0) {
    LOG_ERR("DSN", "Could not allocate snapshot encryption state");
    return false;
  }
  bool ok = wc_AesGcmSetKey(aes.get(), key, 32) == 0;
  uint8_t* encrypted = scratch.get();
  uint8_t* tag = encrypted + SNAPSHOT_BLOCK;
  for (uint32_t offset = 0; ok && offset < size; offset += SNAPSHOT_BLOCK) {
    const uint32_t count = std::min(SNAPSHOT_BLOCK, size - offset);
    uint8_t nonce[12]{};
    nonce[8] = domain;
    for (unsigned i = 0; i < 4; ++i) nonce[i] = static_cast<uint8_t>(offset >> (8 * i));
    if (save) {
      ok = wc_AesGcmEncrypt(aes.get(), encrypted, memory + offset, count, nonce, sizeof(nonce), tag, SNAPSHOT_TAG,
                            nullptr, 0) == 0 &&
           file.write(encrypted, count) == count && file.write(tag, SNAPSHOT_TAG) == SNAPSHOT_TAG;
    } else {
      ok = file.read(encrypted, count) == static_cast<int>(count) &&
           file.read(tag, SNAPSHOT_TAG) == static_cast<int>(SNAPSHOT_TAG) &&
           wc_AesGcmDecrypt(aes.get(), memory + offset, encrypted, count, nonce, sizeof(nonce), tag, SNAPSHOT_TAG,
                            nullptr, 0) == 0;
    }
  }
  wc_AesFree(aes.get());
  return ok;
}

bool readSnapshot(const char* path, uint8_t* memory, uint32_t size, const uint8_t* key, uint8_t domain) {
  HalFile file;
  const size_t expected = size + ((size + SNAPSHOT_BLOCK - 1) / SNAPSHOT_BLOCK) * SNAPSHOT_TAG;
  return Storage.openFileForRead("DSN", path, file) && file.fileSize() == expected &&
         transferSnapshot(file, memory, size, key, false, domain);
}
}  // namespace

bool DessenAppActivity::takeResumePath(std::string& path, bool& launchHome) {
  haveResume = false;
  haveNetwork = false;
  haveLaunchRetry = false;
  cleanupDessenTemporaryFiles();
  if (esp_reset_reason() != ESP_RST_SW ||
      (rebootTicket.magic != RESUME_MAGIC && rebootTicket.magic != NETWORK_MAGIC &&
       rebootTicket.magic != LAUNCH_MAGIC) ||
      !memchr(rebootTicket.appPath, 0, sizeof(rebootTicket.appPath))) {
    clearTicket(rebootTicket);
    Storage.remove(VM_SNAPSHOT);
    Storage.remove(RESPONSE_SNAPSHOT);
    Storage.remove(REQUEST_SNAPSHOT);
    return false;
  }
  activeTicket = rebootTicket;
  clearTicket(rebootTicket);  // consume before opening any guest or SD state
  std::string normalized;
  if (!DessenPermissions::canonical(activeTicket.appPath, normalized) ||
      normalized.size() >= sizeof(activeTicket.appPath) || !normalized.ends_with("/app.bin") ||
      activeTicket.continuation.memorySize > MAX_APP_MEMORY) {
    clearTicket(activeTicket);
    Storage.remove(VM_SNAPSHOT);
    Storage.remove(RESPONSE_SNAPSHOT);
    Storage.remove(REQUEST_SNAPSHOT);
    return false;
  }
  path = activeTicket.appPath;
  launchHome = activeTicket.homeLauncher;
  haveNetwork = activeTicket.magic == NETWORK_MAGIC;
  haveLaunchRetry = activeTicket.magic == LAUNCH_MAGIC;
  haveResume = activeTicket.magic == RESUME_MAGIC;
  return true;
}

void DessenAppActivity::abandonResume() {
  haveResume = false;
  haveNetwork = false;
  haveLaunchRetry = false;
  clearTicket(activeTicket);
  clearTicket(rebootTicket);
  Storage.remove(VM_SNAPSHOT);
  Storage.remove(RESPONSE_SNAPSHOT);
  Storage.remove(REQUEST_SNAPSHOT);
}

void DessenAppActivity::discardSnapshot() {
  if (!snapshotPath.empty()) {
    Storage.remove(VM_SNAPSHOT);
    Storage.remove(RESPONSE_SNAPSHOT);
    Storage.remove(REQUEST_SNAPSHOT);
    snapshotPath.clear();
  }
  volatile uint8_t* key = snapshotKey;
  for (size_t i = 0; i < sizeof(snapshotKey); ++i) key[i] = 0;
}

bool DessenAppActivity::suspendNetwork() {
  if (suspended || !memory || !services->permissions().allowsHandoff() ||
      appPath.size() >= sizeof(activeTicket.appPath) || !host.saveContinuation(activeTicket.continuation))
    return false;
  const uint32_t size = host.vm().mem_size;
  if (!Storage.ensureDirectoryExists("/.crosspoint")) return false;
  snapshotPath = VM_SNAPSHOT;
  esp_fill_random(snapshotKey, sizeof(snapshotKey));
  HalFile file;
  bool saved = Storage.openFileForWrite("DSN", snapshotPath, file) &&
               transferSnapshot(file, memory.get(), size, snapshotKey, true);
  if (file) saved = file.close() && saved;
  if (!saved || !services->detachNetworkBuffers(memory.get(), size)) {
    discardSnapshot();
    return false;
  }
  std::unique_ptr<uint8_t[]> request;
  uint32_t requestSize = 0;
  HalFile requestFile;
  bool requestSaved = services->exportNetworkRequest(request, requestSize) &&
                      Storage.openFileForWrite("DSN", REQUEST_SNAPSHOT, requestFile) &&
                      transferSnapshot(requestFile, request.get(), requestSize, snapshotKey, true, 2);
  if (requestFile) requestSaved = requestFile.close() && requestSaved;
  request.reset();
  if (!requestSaved || !host.detachMemory()) {
    services->restoreNetworkBuffers(memory.get());
    discardSnapshot();
    return false;
  }
  memory.reset();
  suspended = true;
  activeTicket.magic = 0;
  memcpy(activeTicket.appPath, appPath.c_str(), appPath.size() + 1);
  memcpy(activeTicket.key, snapshotKey, sizeof(snapshotKey));
  memcpy(activeTicket.manifestDigest, services->permissionDigest(), 32);
  activeTicket.requestSize = requestSize;
  activeTicket.homeLauncher = homeLauncher;
  activeTicket.responseSize = 0;
  activeTicket.responseOffset = 0;
  activeTicket.result = DSN_ERR_IO;
  host.setServices(nullptr);
  services.reset();
  LOG_INF("DSN", "Network handoff: clean restart before transport; guest=%u free=%u max_block=%u",
          static_cast<unsigned>(size), static_cast<unsigned>(ESP.getFreeHeap()),
          static_cast<unsigned>(ESP.getMaxAllocHeap()));
  rebootTicket = activeTicket;
  rebootTicket.magic = NETWORK_MAGIC;
  silentRestartToDessen(appPath);
  // Sleep may supersede the restart. Never continue with a detached guest.
  abandonResume();
  discardSnapshot();
  return true;
}

bool DessenAppActivity::resumeNetwork() {
  if (!suspended) return false;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  // PSRAM can hold the restored guest while the station remains connected.
  // Only the pre-join reset is necessary; do not reset a successful radio.
  return restoreWifiContinuation();
#else
  services->releaseNetworkRadio();
  activeTicket.magic = 0;
  activeTicket.responseOffset = services->networkResponseOffset();
  activeTicket.responseSize = services->networkResponseSize();
  activeTicket.result = services->networkResult();
  activeTicket.homeLauncher = homeLauncher;
  HalFile response;
  if (activeTicket.responseSize) {
    const bool saved =
        Storage.openFileForWrite("DSN", RESPONSE_SNAPSHOT, response) &&
        transferSnapshot(response, services->networkResponse(), activeTicket.responseSize, activeTicket.key, true, 1);
    if (!saved || !response.close()) {
      clearTicket(activeTicket);
      discardSnapshot();
      return false;
    }
  } else {
    Storage.remove(RESPONSE_SNAPSHOT);
    Storage.remove(REQUEST_SNAPSHOT);
  }
  LOG_INF("DSN", "Network result ready: %d", activeTicket.result);
  rebootTicket = activeTicket;
  rebootTicket.magic = RESUME_MAGIC;  // arm only after all output is durable
  silentRestartToDessen(appPath);
  clearTicket(rebootTicket);  // sleep may supersede a requested reboot
  clearTicket(activeTicket);
  discardSnapshot();
  return false;
#endif
}

bool DessenAppActivity::restoreContinuation() {
  if (!haveResume || appPath != activeTicket.appPath ||
      memcmp(services->permissionDigest(), activeTicket.manifestDigest, 32) != 0 ||
      host.vm().mem_size != activeTicket.continuation.memorySize)
    return false;
  haveResume = false;
  const uint32_t size = host.vm().mem_size;
  const uint32_t offset = activeTicket.responseOffset, count = activeTicket.responseSize;
  bool ok =
      offset <= size && count <= size - offset && readSnapshot(VM_SNAPSHOT, memory.get(), size, activeTicket.key, 0);
  if (ok && count) ok = readSnapshot(RESPONSE_SNAPSHOT, memory.get() + offset, count, activeTicket.key, 1);
  if (ok) ok = host.resumeContinuation(activeTicket.continuation, activeTicket.result);
  clearTicket(activeTicket);
  Storage.remove(VM_SNAPSHOT);
  Storage.remove(RESPONSE_SNAPSHOT);
  Storage.remove(REQUEST_SNAPSHOT);
  return ok;
}
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
bool DessenAppActivity::restoreWifiContinuation() {
  activeTicket.responseOffset = activeTicket.responseSize = 0;
  activeTicket.result = services->networkResult();
  haveResume = true;
  auto restore = [this] {
    if (!loadApp()) return false;
    services->restoreNetworkBuffers(memory.get());
    if (!restoreContinuation()) return false;
    // Keep ownership until this activity exits, not just until restoration.
    suspended = false;
    discardSnapshot();
    requestUpdate();
    LOG_INF("DSN", "Metalio Wi-Fi recovery: guest restored without another restart");
    return true;
  };
  if (RenderLock::heldByCurrentTask()) return restore();
  RenderLock lock;
  return restore();
}

bool DessenAppActivity::recoverWifiJoin(bool afterFailure) {
  if (suspended || !memory || !services || !services->wifiJoinPending()) return false;
  auto& audio = AudiobookSession::instance();
  if (audio.isPlaying() || audio.isRecovering() || audio.hasPendingResume()) return false;
  audio.prepareForNetwork();
  const auto heap = HalMemory::getInternalHeap();
  if (!afterFailure && heap.freeBytes >= 96 * 1024 && heap.largestBlockBytes >= 48 * 1024) return false;
  if (!services->prepareWifiRestart(afterFailure)) return false;
  LOG_INF("DSN", "Metalio Wi-Fi recovery: %s; internal free=%u largest=%u",
          afterFailure ? "saved connection failed" : "heap pressure before join",
          static_cast<unsigned>(heap.freeBytes), static_cast<unsigned>(heap.largestBlockBytes));
  // This can only serialize an untransmitted standalone Wi-Fi join. If the
  // snapshot cannot be made, the resident path/picker remains available.
  return suspendNetwork();
}
#endif
#else
void DessenAppActivity::abandonResume() {}
bool DessenAppActivity::takeResumePath(std::string&, bool&) {
  cleanupDessenTemporaryFiles();
  return false;
}
#endif

DessenAppActivity::~DessenAppActivity() {
  stopNetworkWork();
#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (services) services->cancelSuspendedNetwork();
  discardSnapshot();
  clearTicket(activeTicket);
  haveResume = false;
  haveNetwork = false;
  haveLaunchRetry = false;
  Storage.remove(VM_SNAPSHOT);
  Storage.remove(RESPONSE_SNAPSHOT);
  Storage.remove(REQUEST_SNAPSHOT);
#endif
}

void DessenAppActivity::onExit() {
#ifdef BOARD_HAS_PSRAM
  renderer.grayMasks.clear();
#endif
  // ActivityManager holds the RenderLock for onExit(), including direct
  // book/app launches. Do not reacquire it here.
  if (frameStored) {
    renderer.discardStoredBwBuffer();
    frameStored = false;
  }
  stopNetworkWork();
  if (services) services->cancelReadingStats();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (services) services->releaseNetworkRadio();
#endif
#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (suspended) {
    discardSnapshot();
    clearTicket(activeTicket);
    clearTicket(rebootTicket);
#ifndef BOARD_HAS_PSRAM
    silentRestart();
#endif
  }
#endif
  Activity::onExit();
}

void DessenAppActivity::stopNetworkWork() {
  if (!networkRunning.load(std::memory_order_acquire)) return;
  services->cancelNetwork();
  if (networkOnLoop) {
    // Cancellation finishes the nonblocking operation without a worker.
    services->serviceAsyncWork();
    networkDone.store(true, std::memory_order_release);
    networkOnLoop = false;
  }
  while (!networkDone.load(std::memory_order_acquire)) delay(10);
  networkRunning.store(false, std::memory_order_release);
  networkTask = nullptr;
}

void DessenAppActivity::runNetworkWork(void* context) {
  auto* activity = static_cast<DessenAppActivity*>(context);
  while (!activity->services->serviceAsyncWork()) vTaskDelay(pdMS_TO_TICKS(10));
  activity->networkDone.store(true, std::memory_order_release);
  vTaskDelete(nullptr);
}

bool DessenAppActivity::startNetworkWork() {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  auto& audio = AudiobookSession::instance();
  audio.prepareForNetwork();
  // Reject a new radio initialization before allocating the worker if audio
  // is using the heap. Do not interrupt playback or silently restart it.
  if (services->wifiJoinPending() &&
      (audio.isPlaying() || audio.isRecovering() || audio.hasPendingResume()) &&
      !MetalioWifiDiagnostics::canInitialize(MetalioWifiDiagnostics::WORKER_RESERVE)) {
    const char* message = MetalioWifiDiagnostics::initializationFailureMessage();
    LOG_ERR("DSN", "%s", message);
    services->failNetwork();
    auto notice = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, "Wi-Fi unavailable", message,
                                                         tr(STR_BACK), tr(STR_OK_BUTTON), true);
    if (notice) startActivityForResult(std::move(notice), [this](const ActivityResult&) { requestUpdate(); });
    return false;
  }
  if (services->standaloneWifiWork()) {
    // No extra 8 KB stack before the S31 radio allocates its internal buffers.
    networkOnLoop = true;
    networkDone.store(false, std::memory_order_relaxed);
    networkRunning.store(true, std::memory_order_release);
    const auto heap = HalMemory::getInternalHeap();
    LOG_INF("DSN", "Metalio Wi-Fi join on activity loop: free=%u largest=%u",
            static_cast<unsigned>(heap.freeBytes), static_cast<unsigned>(heap.largestBlockBytes));
    return true;
  }
  const auto heap = HalMemory::getInternalHeap();
  // Connected HTTP needs no second stack; preserve the existing TLS reserve.
  if (services->connectedHttpWork() &&
      (heap.freeBytes < HttpDownloader::MIN_TLS_FREE_HEAP + MetalioWifiDiagnostics::WORKER_RESERVE ||
       heap.largestBlockBytes < HttpDownloader::MIN_TLS_MAX_ALLOC_PSRAM + MetalioWifiDiagnostics::WORKER_RESERVE)) {
    networkOnLoop = true;
    networkDone.store(false, std::memory_order_relaxed);
    networkRunning.store(true, std::memory_order_release);
    LOG_INF("DSN", "Metalio HTTP on activity loop: free=%u largest=%u",
            static_cast<unsigned>(heap.freeBytes), static_cast<unsigned>(heap.largestBlockBytes));
    return true;
  }
  LOG_INF("DSN", "Before network worker: internal free=%u largest=%u",
          static_cast<unsigned>(heap.freeBytes), static_cast<unsigned>(heap.largestBlockBytes));
#endif
  networkDone.store(false, std::memory_order_relaxed);
  networkRunning.store(true, std::memory_order_release);
  // Networking owns this bounded stack only while the guest is parked.
  if (xTaskCreate(runNetworkWork, "DessenNetwork", 8192, this, 1, &networkTask) != pdPASS) {
    LOG_ERR("DSN", "Could not allocate 8192-byte network worker");
    networkRunning.store(false, std::memory_order_release);
    networkTask = nullptr;
    services->failNetwork();
    return false;
  }
  return true;
}

bool DessenAppActivity::loadApp() {
  HalFile file;
  if (!Storage.openFileForRead("DSN", appPath, file)) return false;
  const size_t size = file.fileSize();
  // Peek the header for the memory block the app asked for (2nd u32, little-endian).
  uint8_t hdr[DSN_HEADER_SIZE];
  if (size < DSN_HEADER_SIZE || file.read(hdr, DSN_HEADER_SIZE) != static_cast<int>(DSN_HEADER_SIZE)) return false;
  const uint32_t memSize = dessenlaunch::readHeaderLe32(hdr, 4);
  if (!dessenlaunch::validHeader(hdr, size, DSN_MAGIC, DSN_API_VERSION)) {
    LOG_ERR("DSN", "Invalid app header: magic=%08x memory=%u entry=%u abi=%u file=%u path=%s",
            static_cast<unsigned>(dessenlaunch::readHeaderLe32(hdr, 0)), static_cast<unsigned>(memSize),
            static_cast<unsigned>(dessenlaunch::readHeaderLe32(hdr, 8)),
            static_cast<unsigned>(dessenlaunch::readHeaderLe32(hdr, 12)), static_cast<unsigned>(size), appPath.c_str());
    return false;
  }
  if (memSize < size || memSize > MAX_APP_MEMORY) {
    LOG_ERR("DSN", "App wants %u bytes (file %u, cap %u): out of range", static_cast<unsigned>(memSize),
            static_cast<unsigned>(size), static_cast<unsigned>(MAX_APP_MEMORY));
    return false;
  }
  memory = makeUniqueNoThrow<uint8_t[]>(memSize);  // > ~4 KB -> PSRAM on an S3
  if (!memory) {
    LOG_ERR("DSN", "OOM: %u bytes of app memory (free=%u max_block=%u)", static_cast<unsigned>(memSize),
            static_cast<unsigned>(ESP.getFreeHeap()), static_cast<unsigned>(ESP.getMaxAllocHeap()));
#ifndef BOARD_HAS_PSRAM
    allocationFailed = true;
#endif
    return false;
  }
  if (!file.seek(0) || file.read(memory.get(), size) != static_cast<int>(size)) {
    LOG_ERR("DSN", "Unreadable app: %s", appPath.c_str());
    return false;
  }
  if (!host.load(memory.get(), static_cast<uint32_t>(size), memSize)) {
    LOG_ERR("DSN", "Not a valid dessen app: %s", appPath.c_str());
    return false;
  }
  host.setRandom(esp_random);
  if (!services || !services->permissions().ready()) return false;
  host.setServices(services.get());
  return true;
}

void DessenAppActivity::onEnter() {
  Activity::onEnter();
#ifndef BOARD_HAS_PSRAM
  // A launch retry is a fresh start, not a VM/network continuation.
  launchRecovery = dessenlaunch::Recovery(haveLaunchRetry);
#endif
  const size_t slash = appPath.find_last_of('/');
  if (slash == appPath.npos) {
    leaveApp();
    return;
  }
  const std::string directory = appPath.substr(0, slash);
  const size_t name = directory.find_last_of('/');
  services = makeUniqueNoThrow<CrosspointServices>(directory.substr(name + 1), directory);
  if (!services || !services->loadPermissions()) {
    leaveApp();
    return;
  }
  services->setHintContext(&renderer, &mappedInput);
#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (haveLaunchRetry) {
    const bool valid =
        appPath == activeTicket.appPath && memcmp(services->permissionDigest(), activeTicket.manifestDigest, 32) == 0;
    abandonResume();
    if (!valid) {
      LOG_ERR("DSN", "Launch retry no longer matches requested app permissions");
      leaveApp();
      return;
    }
    LOG_INF("DSN", "Clean launch retry: free=%u max_block=%u", static_cast<unsigned>(ESP.getFreeHeap()),
            static_cast<unsigned>(ESP.getMaxAllocHeap()));
  }
  if (haveResume || haveNetwork) {
    if (appPath != activeTicket.appPath || memcmp(services->permissionDigest(), activeTicket.manifestDigest, 32) != 0) {
      abandonResume();
      leaveApp();
      return;
    }
    services->permissions().authorize();
    if (haveNetwork) {
      haveNetwork = false;
      suspended = true;
      snapshotPath = VM_SNAPSHOT;
      if (auto* fcm = renderer.getFontCacheManager()) fcm->releaseSdFontCaches();
      const uint32_t size = activeTicket.requestSize;
      auto request =
          size && size <= CrosspointServices::MAX_NETWORK_REQUEST ? makeUniqueNoThrow<uint8_t[]>(size) : nullptr;
      const bool ready = request && readSnapshot(REQUEST_SNAPSHOT, request.get(), size, activeTicket.key, 2) &&
                         services->importNetworkRequest(request.get(), size, activeTicket.continuation.memorySize);
      request.reset();
      Storage.remove(REQUEST_SNAPSHOT);
      if (!ready) services->failNetwork();
      LOG_INF("DSN", "Clean network boot: free=%u max_block=%u", static_cast<unsigned>(ESP.getFreeHeap()),
              static_cast<unsigned>(ESP.getMaxAllocHeap()));
      if (!ready || !startNetworkWork()) {
        if (!resumeNetwork()) leaveApp();
      }
      return;
    }
    startAuthorizedApp();
    return;
  }
#endif
  services->permissions().authorize();
  startAuthorizedApp();
}

void DessenAppActivity::startAuthorizedApp() {
  {
    RenderLock lock;
#ifndef BOARD_HAS_PSRAM
    if (auto* fcm = renderer.getFontCacheManager()) fcm->releaseSdFontCaches();
    allocationFailed = false;
#endif
    if (loadApp()) {
#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS
      if (haveResume && !restoreContinuation()) {
        lock.unlock();
        leaveApp();
        return;
      }
#endif
      requestUpdate();
      return;
    }
  }
#ifndef BOARD_HAS_PSRAM
  // No guest instructions have run on allocation failure. Preserve only the
  // requested path and permission digest, not a guest memory snapshot.
  if (launchRecovery.tryRestart(allocationFailed, haveResume || haveNetwork) &&
      appPath.size() < sizeof(rebootTicket.appPath)) {
    std::string normalized;
    if (DessenPermissions::canonical(appPath, normalized) && normalized.ends_with("/app.bin")) {
      clearTicket(rebootTicket);
      memcpy(rebootTicket.appPath, appPath.c_str(), appPath.size() + 1);
      memcpy(rebootTicket.manifestDigest, services->permissionDigest(), 32);
      rebootTicket.homeLauncher = homeLauncher;
      rebootTicket.magic = LAUNCH_MAGIC;
      LOG_INF("DSN", "Launch memory recovery: restarting once for %s", appPath.c_str());
      silentRestartToDessen(appPath);
      // Sleep can supersede the reboot. Never leave an armed retry behind.
      clearTicket(rebootTicket);
    }
  }
  if (allocationFailed && launchRecovery.attempted())
    LOG_ERR("DSN", "Launch memory recovery exhausted; returning without another restart");
#endif
  leaveApp();
}

void DessenAppActivity::leaveApp() {
  if (homeLauncher
#ifndef BOARD_HAS_PSRAM
      || launchRecovery.attempted()
#endif
  ) {
    activityManager.goHome(HomeMenuItem::NONE, /*cleanInitialRefresh=*/false, /*forceDefaultHome=*/true);
  } else {
    finish();
  }
}

bool DessenAppActivity::handleHomeGesture() {
  // A home-launcher app IS the home screen, so the Home button does nothing
  // (like pressing Home on the built-in Home) instead of dropping to the default
  // home. The escape hatches are a long Back press and a top-left header long-press (see loop()).
  // A normal plugin app still returns false so the Home gesture exits it.
  if (networkRunning.load(std::memory_order_acquire) && services && services->fetchPending()) {
    fetchHomePending = !homeLauncher;
    services->cancelNetwork();
    return true;
  }
  return homeLauncher;
}

bool DessenAppActivity::storeOverlayFrame() {
#ifndef BOARD_HAS_PSRAM
  // Keep working memory available for native screens and radio services.
  constexpr size_t reserve = 40000;
  if (ESP.getFreeHeap() < renderer.getBufferSize() + reserve || ESP.getMaxAllocHeap() < 8000) {
    return false;
  }
#endif
  return renderer.storeBwBuffer();
}

void DessenAppActivity::openKeyboard() {
  {
    RenderLock lock;
    // Button-only boards do not need a permanent backup for touch overlays.
    // A keyboard is an explicit native screen, so take a best-effort snapshot here.
    if (!frameStored) frameStored = storeOverlayFrame();
  }
  const char* prompt = services->keyboardPrompt().c_str();
  auto kbd = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, prompt);
  if (!kbd) {
    RenderLock lock;
    services->cancelText();
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(kbd), [this](const ActivityResult& result) {
    RenderLock lock;
    if (result.isCancelled || !std::holds_alternative<KeyboardResult>(result.data)) {
      services->cancelText();
    } else {
      services->deliverText(std::get<KeyboardResult>(result.data).text.c_str());
    }
    requestUpdate();
  });
}

void DessenAppActivity::openWifiPicker() {
  // The worker is finished and has not transmitted the request. On C3
  // the encrypted guest continuation is already on SD, with RAM released.
  auto complete = [this](bool connected) {
    RenderLock lock;
    if (services->wifiPickerFinished(connected)) {
      if (startNetworkWork()) return;
    }
#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS
    if (suspended && !resumeNetwork()) {
      lock.unlock();
      leaveApp();
      return;
    }
#endif
    requestUpdate();
  };
  auto picker = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput, false);
  if (!picker) {
    complete(false);
    return;
  }
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  services->claimWifiPickerRadio();
#endif
  startActivityForResult(std::move(picker), [complete](const ActivityResult& result) {
    complete(!result.isCancelled && std::holds_alternative<WifiResult>(result.data));
  });
}

void DessenAppActivity::loop() {
  if (!services || !services->permissions().ready()) return;
  if (mappedInput.wasLongPressed(MappedInputManager::Button::Back, FORCE_QUIT_HOLD_MS)) {
    LOG_INF("DSN", "Force quit: %s", appPath.c_str());
    if (networkRunning.load(std::memory_order_acquire)) {
      leaveAfterNetwork = true;
      services->cancelNetwork();
      return;
    }
    leaveApp();
    return;
  }

  if (networkRunning.load(std::memory_order_acquire)) {
    if (networkOnLoop && !networkDone.load(std::memory_order_acquire)) {
      if (mappedInput.wasReleased(MappedInputManager::Button::Back)) services->cancelNetwork();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
      if (!services->standaloneWifiWork()) {
        // HTTP runs synchronously here, outside the render lock. Poll input
        // from transport callbacks rather than allocating another task.
        auto lastPoll = millis();
        const auto pollAbort = [&] {
          const auto now = millis();
          if (now - lastPoll < 10) return false;
          lastPoll = now;
          mappedInput.update(true);
          if (!homeLauncher && mappedInput.wasHomeGesture()) {
            fetchHomePending = true;
          } else if (mappedInput.wasLongPressed(MappedInputManager::Button::Back, FORCE_QUIT_HOLD_MS)) {
            leaveAfterNetwork = true;
          } else if (!mappedInput.wasReleased(MappedInputManager::Button::Back)) {
            return false;
          }
          services->cancelNetwork();
          return true;
        };
        if (services->serviceAsyncWork(pollAbort)) networkDone.store(true, std::memory_order_release);
      } else
#endif
      if (services->serviceAsyncWork()) networkDone.store(true, std::memory_order_release);
    }
    if (!networkDone.load(std::memory_order_acquire)) {
      if (services->fetchPending() && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
        fetchBackPending = true;
        services->cancelNetwork();
      }
      return;
    }
    networkRunning.store(false, std::memory_order_release);
    networkOnLoop = false;
    networkTask = nullptr;
    if (fetchHomePending) {
      fetchHomePending = false;
      onGoHome();
      return;
    }
    if (leaveAfterNetwork) {
      leaveApp();
      return;
    }
    if (services->takeWifiPickerRequest()) {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
      {
        RenderLock lock;
        if (recoverWifiJoin(true)) {
          lock.unlock();
          leaveApp();  // only reached if shutdown superseded the reboot
          return;
        }
      }
#endif
      openWifiPicker();
      return;
    }
    RenderLock lock;
#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS
    if (suspended && !resumeNetwork()) {
      lock.unlock();
      leaveApp();
      return;
    }
#endif
    requestUpdate();
    return;
  }

  fui::InputSnapshot snap = touchSnapshotFrom(mappedInput, /*withLongPress=*/true);
  // Escape hatch for a home launcher (where the Home button is a no-op): a
  // press-and-hold in the top-left header "back" area leaves to the default
  // home. A swipe would clash with the app's own paging, so use a long-press
  // on the spot a header back button lives. touchX/Y are panel coordinates;
  // the safe-area origin is the app's (0,0).
  if (homeLauncher && snap.longPress) {
    const fui::DeviceContext dev = uiTarget.deviceContext();
    const int ox = dev.safeArea.left, oy = dev.safeArea.top;
    if (snap.touchX >= ox && snap.touchX < ox + 88 && snap.touchY >= oy && snap.touchY < oy + 72) {
      leaveApp();
      return;
    }
  }
  using Button = MappedInputManager::Button;
  using SwipeDir = MappedInputManager::SwipeDir;
  snap.confirm = mappedInput.wasReleased(Button::Confirm);
  const bool confirmHeld = snap.confirm && mappedInput.getHeldTime() >= 500;
  snap.back = mappedInput.wasReleased(Button::Back);
  snap.prev = mappedInput.wasReleased(Button::Left);
  snap.next = mappedInput.wasReleased(Button::Right);
  snap.focusPrev = mappedInput.wasReleased(Button::PageBack);
  snap.focusNext = mappedInput.wasReleased(Button::PageForward);
  // Touch swipes are their own events (distinct from the buttons), so an app can
  // use the page keys to move a selection AND a swipe to scroll. Clear the
  // release so the swipe is never also read as a tap on what it passed over.
  int swipeStartX = -1, swipeStartY = -1;
  const SwipeDir swipe = mappedInput.wasSwipe(&swipeStartX, &swipeStartY);
  dessen::FreeInkHost::Swipe appSwipe = dessen::FreeInkHost::SwipeNone;
  if (swipe != SwipeDir::None) {
    snap.touchReleased = false;  // never also read the swipe as a tap on what it passed over
    snap.touchX = swipeStartX;
    snap.touchY = swipeStartY;
    snap.back = false;
    appSwipe = swipe == SwipeDir::Up     ? dessen::FreeInkHost::SwipeUp
               : swipe == SwipeDir::Down ? dessen::FreeInkHost::SwipeDown
               : swipe == SwipeDir::Left ? dessen::FreeInkHost::SwipeLeft
                                         : dessen::FreeInkHost::SwipeRight;
  }

  dessen::State state;
  bool deliver = false;
  {
    RenderLock lock;
    state = host.state();
    if (state == dessen::State::Busy) {
      pendingInput = fui::InputSnapshot{};
      pendingSwipe = dessen::FreeInkHost::SwipeNone;
      if (services->wantsKeyboard()) {
        lock.unlock();
        openKeyboard();
        return;
      }
      if (frameStored && services->needsNetworkHeap()) {
        renderer.discardStoredBwBuffer();
        frameStored = false;
      }
      if (services->needsNetworkHeap()) {
#ifndef BOARD_HAS_PSRAM
        if (!suspendNetwork()) {
          services->failNetwork();
          requestUpdate();
        } else {
          lock.unlock();
          leaveApp();  // only reached if the reboot was superseded
        }
#else
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
        if (recoverWifiJoin(false)) {
          lock.unlock();
          leaveApp();
          return;
        }
#endif
        if (!startNetworkWork()) requestUpdate();
#endif
      } else if (services->readingStatsBusy()) {
        if (services->serviceAsyncWork()) {
          historyProgressAt = 0;
          requestUpdate();
        } else {
          // Leave fast queries alone; display progress after roughly a second
          // and then at most every five seconds to avoid excessive e-ink refreshes.
          const auto now = millis();
          if (!historyProgressAt) historyProgressAt = now - 4000;
          if (now - historyProgressAt >= 5000) {
            historyProgressAt = now;
            requestUpdate();
          }
          lock.unlock();
          // skipLoopDelay keeps the CPU awake. A real RTOS yield permits idle
          // and other tasks to run, even during a long continuous scan.
          vTaskDelay(1);
        }
      } else if (services->serviceAsyncWork()) {
        requestUpdate();
      }
      return;
    }
    if (state == dessen::State::Waiting && fetchBackPending) {
      snap.back = true;
      fetchBackPending = false;
    }
    if (state == dessen::State::Waiting && !hasEvent(snap) && appSwipe == dessen::FreeInkHost::SwipeNone &&
        host.timerInterval() && millis() - lastWakeMs >= host.timerInterval()) {
      lastWakeMs = millis();
      appSwipe = dessen::FreeInkHost::WakeTick;
      suppressTimerFrameRestore = true;
    }
    // Keep a single pending input across a yielding redraw. A button release
    // while the guest is Running must not be discarded before wait_event.
    if ((state == dessen::State::Waiting || state == dessen::State::Running) &&
        (hasEvent(snap) || appSwipe != dessen::FreeInkHost::SwipeNone) && !hasEvent(pendingInput) &&
        pendingSwipe == dessen::FreeInkHost::SwipeNone) {
      pendingInput = snap;
      pendingSwipe = appSwipe;
      pendingHeld = confirmHeld;
    }
    deliver =
        state == dessen::State::Waiting && (hasEvent(pendingInput) || pendingSwipe != dessen::FreeInkHost::SwipeNone);
  }

  // A launcher/home app asked to open a firmware screen and end. goTo*/goHome
  // replace this activity, so there is nothing to finish afterwards.
  if (state == dessen::State::Launch) {
    switch (host.launch()) {
      case dessen::Launch::Reader:
        if (!services->permissions().allowsBook(host.launchPath()) || !activityManager.goToReader(host.launchPath()))
          leaveApp();
        break;
      case dessen::Launch::App: {
        // A home launcher (or any app) opening another dessen app as a shortcut.
        // Replace this activity like open_book does: when the opened app exits,
        // the stack empties and goHome() re-runs the launcher.
        std::string target = host.launchPath();
        auto app = Storage.exists(target.c_str())
                       ? makeUniqueNoThrow<DessenAppActivity>(renderer, mappedInput, std::move(target))
                       : nullptr;
        if (app)
          activityManager.replaceActivity(std::move(app));
        else
          leaveApp();  // missing binary / OOM: fall back home
        break;
      }
      case dessen::Launch::Settings:
        activityManager.goToSettings();
        break;
      case dessen::Launch::Browser:
        activityManager.goToFileBrowser();
        break;
      case dessen::Launch::Home: {
        // open_home(dest): open the destination directly, the same way the home
        // menu does. goHome(item) only lands on the home menu with the item
        // highlighted, which reads as "back to the default home".
        switch (host.launchHomeDest()) {
          case DSN_HOME_SETTINGS:
            activityManager.goToSettings();
            break;
          case DSN_HOME_LIBRARY:
            if (!activityManager.goToLibrary()) leaveApp();
            break;
          case DSN_HOME_PLUGINS:
            activityManager.goToPlugins();
            break;
          case DSN_HOME_OPDS:
            activityManager.goToBrowser();
            break;
          case DSN_HOME_TRANSFER:
            activityManager.goToFileTransfer();
            break;
          case DSN_HOME_FILES:
          default:
            activityManager.goToFileBrowser();
            break;
        }
        break;
      }
      default:
        leaveApp();
        break;
    }
    return;
  }

  if (state == dessen::State::Exited || state == dessen::State::Faulted) {
    if (state == dessen::State::Exited && host.exitCode() == DSN_STATS_IMPORT_EXIT && services &&
        services->permissions().allowsHistoryImport()) {
      auto importer = makeUniqueNoThrow<StatsImportActivity>(renderer, mappedInput, appPath);
      if (importer) {
        // Replacing the activity releases guest memory before native import.
        activityManager.replaceActivity(std::move(importer));
        return;
      }
    }
    if (state == dessen::State::Faulted) {
      LOG_ERR("DSN", "App fault at 0x%08x (pc 0x%08x): %s", static_cast<unsigned>(host.vm().fault_addr),
              static_cast<unsigned>(host.vm().pc), appPath.c_str());
    } else {
      LOG_INF("DSN", "App exited: code=%d sp=%u path=%s", host.exitCode(), static_cast<unsigned>(host.vm().x[2]),
              appPath.c_str());
    }
    leaveApp();
    return;
  }
  if (deliver || state == dessen::State::Running) requestUpdate();
}

void DessenAppActivity::render(RenderLock&&) {
  if (networkRunning.load(std::memory_order_acquire)) return;
  if (!services || !memory || !services->permissions().ready() || host.state() == dessen::State::Launch) return;
  if (host.state() == dessen::State::Busy && services->readingStatsBusy()) {
    // Native progress belongs to the optional host service, not to a particular
    // plugin. The guest stays parked and will redraw after the query completes.
    if (frameStored) {
      renderer.discardStoredBwBuffer();
      frameStored = false;
    }
    const auto percent = services->readingStatsProgress();
    const int w = renderer.getScreenWidth(), h = renderer.getScreenHeight();
    const int barW = w * 3 / 4, barX = (w - barW) / 2, barY = h / 2;
    char progress[16];
    snprintf(progress, sizeof(progress), "%u%%", percent);
    renderer.clearScreen();
    renderer.drawCenteredText(UI_12_FONT_ID, barY - 44, tr(STR_LOADING), true, EpdFontFamily::BOLD);
    renderer.drawRect(barX, barY, barW, 14, true);
    const int filled = (barW - 4) * static_cast<int>(percent) / 100;
    if (filled > 0) renderer.fillRect(barX + 2, barY + 2, filled, 10, true);
    renderer.drawCenteredText(UI_10_FONT_ID, barY + 24, progress);
    renderer.drawCenteredText(SMALL_FONT_ID, barY + 56, "Hold Back to cancel");
    renderer.displayBuffer();
    return;
  }
  // Carries the board's bezel insets for the current rotation; the app draws inside them.
  const fui::DeviceContext device = uiTarget.deviceContext();
  bool drew = false;
  dessen::State state = dessen::State::Running;
  for (int i = 0; i < MAX_STEPS_PER_RENDER; i++) {
    const bool waitingForInput = host.state() == dessen::State::Waiting;
    if (waitingForInput && pendingHeld) host.markHeld();
    state = host.step(uiTarget, device, pendingInput, pendingSwipe, STEP_BUDGET);
    if (waitingForInput) {
      pendingHeld = false;
      pendingInput = fui::InputSnapshot{};
      pendingSwipe = dessen::FreeInkHost::SwipeNone;
    }
    if (host.takeRefreshRequest()) {
#if defined(BOARD_HAS_PSRAM) && !CROSSPOINT_GRAY_UI
      if (!renderer.displayCoverFrame()) renderer.displayBuffer();
#else
      renderer.displayBuffer();
#endif
      // Only touch devices can open the global control-center overlay.
      // discard first: the slot holds the previous frame and storeBwBuffer()
      // errors on a double store.
      renderer.discardStoredBwBuffer();
      frameStored = mappedInput.hasTouch() && storeOverlayFrame();
      drew = true;
    }
    if (state != dessen::State::Running) break;  // still running: loop() asks for another pass
  }
  services->showBackButton();
  // We were re-rendered with no new frame of our own while the app is parked —
  // i.e. a system overlay (the frontlight panel) popped and ActivityManager asked
  // us to repaint. The parked app can't redraw itself, so restore its last frame
  // to wipe the overlay. Gated on a parked state so long in-VM work (e.g. puzzle
  // generation, which also produces no frame) does not repaint every pass.
  const bool skipFrameRestore = suppressTimerFrameRestore;
  suppressTimerFrameRestore = false;
  if (!drew && !skipFrameRestore && frameStored && (state == dessen::State::Waiting || state == dessen::State::Busy)) {
    renderer.restoreBwBuffer();  // repaints the saved frame; frees the slot
#if defined(BOARD_HAS_PSRAM) && !CROSSPOINT_GRAY_UI
    if (!renderer.displayCoverFrame()) renderer.displayBuffer();
#else
    renderer.displayBuffer();
#endif
    frameStored = mappedInput.hasTouch() && storeOverlayFrame();  // only touch overlays need a standing copy
  }
}

#endif  // CROSSPOINT_DESSEN_APPS
