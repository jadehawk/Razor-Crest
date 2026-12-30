#include <Arduino.h>
#include <AsciiText.h>
#include <BlePageTurner.h>
#include <BoardConfig.h>
#include <Epub.h>
#include <FontCacheManager.h>
#include <FontDecompressor.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <HalGPIO.h>
#include <HalMemory.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <HalSystem.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <Preferences.h>
#include <SPI.h>
#include <TrustedTime.h>
#include <VectorFontSupport.h>
#include <WiFi.h>
#include <XteinkDetect.h>
#ifdef CROSSPOINT_PACKED_BUILTIN_FONTS
#include <BuiltinFontsShared.generated.h>
#else
// Builds and runs, but without the shared tables and compact glyph records.
#warning "share_builtin_tables.py did not run; built-in fonts are unpacked and use more flash"
#include <builtinFonts/all.h>
#endif
#include <esp_heap_caps.h>
#include <esp_wifi.h>
#include <time.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "KOReaderCredentialStore.h"
#include "LcpPassphraseStore.h"
#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "OpdsTokenStore.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "WifiCredentialStore.h"
#include "activities/Activity.h"
#include "activities/ActivityManager.h"
#include "activities/boot_sleep/SleepActivity.h"
#include "sync/SyncEngine.h"
#include "util/ReadingHistoryMigration.h"
#include "util/ReadingStatsStore.h"
#if CROSSPOINT_DESSEN_APPS
#include "activities/plugins/DessenAppActivity.h"
#endif
#include "activities/reader/KOReaderSyncActivity.h"
#include "activities/settings/SdFirmwareUpdateActivity.h"
#include "activities/settings/AudiobookSession.h"
#if CROSSPOINT_TTS
#include "audio/ReadAloudService.h"
#include <MetalioAudio.h>
#endif
#include "components/UITheme.h"
#include "components/themes/ThemePackRegistry.h"
#include "components/icons/hiResIcons.h"
#include "fontIds.h"
#include "network/LastUsedWifi.h"
#include "network/CrossPointWebServer.h"
#include "platform/UsbSerialJtagHandoff.h"
#include "util/ButtonNavigator.h"
#include "util/Gray16Tuning.h"
#include "util/PluginEvents.h"
#include "util/ScreenshotUtil.h"
#include "util/SleepScreenSource.h"
#include "util/SlideSwitch.h"
#include "util/TaskWatchdog.h"
#include "util/Timezones.h"

#if CROSSPOINT_VECTOR_FONTS
// Rendering (incl. FreeType TTF rasterization) runs on the Arduino loop task.
// The default 8 KB stack overflows inside FreeType's FT_Open_Face / variable-font
// parsing. This runtime override applies even with the prebuilt (dio_opi) core,
// where CONFIG_ARDUINO_LOOP_STACK_SIZE from sdkconfig is baked in and ignored.
// Vector-font boards only: without TTF the stock loop stack has always sufficed,
// and non-PSRAM boards need the 16KB back in DRAM.
SET_LOOP_TASK_STACK_SIZE(24 * 1024)
#endif

GfxRenderer renderer(display);
MappedInputManager mappedInputManager(gpio, renderer);
ActivityManager activityManager(renderer, mappedInputManager);
FontDecompressor fontDecompressor;
SdCardFontSystem sdFontSystem;
FontCacheManager fontCacheManager(renderer.getFontMap(), renderer.getSdCardFonts(), renderer.getTtfFonts());
static unsigned long allowSleepAt = 0;

// Debug hook: CMD:WIFI:<ssid>:<password> over serial joins WiFi and starts
// the web server directly, bypassing on-device button navigation. Useful for
// exercising the web server (e.g. reproducing network-related bugs) without
// physical access to the device.
static bool debugWifiConnecting = false;
static unsigned long debugWifiStartedAt = 0;
// A join that has not finished by then is a bad network or credentials; the
// hook gives up so the device can return to its normal sleep behavior.
static constexpr unsigned long kWifiDebugConnectTimeoutMs = 30000;
static std::unique_ptr<CrossPointWebServer> debugWebServer;

// Fonts
EpdFont notosans14RegularFont(&notosans_14_regular);
EpdFont notosans14BoldFont(&notosans_14_bold);
EpdFont notosans14ItalicFont(&notosans_14_italic);
EpdFont notosans14BoldItalicFont(&notosans_14_bolditalic);
EpdFontFamily notosans14FontFamily(14, &notosans14RegularFont, &notosans14BoldFont, &notosans14ItalicFont,
                                   &notosans14BoldItalicFont);
#ifndef OMIT_FONTS
EpdFont notosans12RegularFont(&notosans_12_regular);
EpdFont notosans12BoldFont(&notosans_12_bold);
EpdFont notosans12ItalicFont(&notosans_12_italic);
EpdFont notosans12BoldItalicFont(&notosans_12_bolditalic);
EpdFontFamily notosans12FontFamily(12, &notosans12RegularFont, &notosans12BoldFont, &notosans12ItalicFont,
                                   &notosans12BoldItalicFont);
EpdFont notosans16RegularFont(&notosans_16_regular);
EpdFont notosans16BoldFont(&notosans_16_bold);
EpdFont notosans16ItalicFont(&notosans_16_italic);
EpdFont notosans16BoldItalicFont(&notosans_16_bolditalic);
EpdFontFamily notosans16FontFamily(16, &notosans16RegularFont, &notosans16BoldFont, &notosans16ItalicFont,
                                   &notosans16BoldItalicFont);
EpdFont notosans18RegularFont(&notosans_18_regular);
EpdFont notosans18BoldFont(&notosans_18_bold);
EpdFont notosans18ItalicFont(&notosans_18_italic);
EpdFont notosans18BoldItalicFont(&notosans_18_bolditalic);
EpdFontFamily notosans18FontFamily(18, &notosans18RegularFont, &notosans18BoldFont, &notosans18ItalicFont,
                                   &notosans18BoldItalicFont);

#endif  // OMIT_FONTS

// Boards with a UI scale draw the UI faces from 2-bit data. A 1.5x board has
// the faces at their drawn sizes (12, 15 and 18 pt); another scale gets the
// 8, 10 and 12 pt faces scaled at runtime (GfxRenderer::insertUiFont).
// Unscaled boards keep the 1-bit faces; the faces a build does not pick are
// dropped by the linker.
#include <builtinFonts/ubuntu_10_bold_2bit.h>
#include <builtinFonts/ubuntu_10_regular_2bit.h>
#include <builtinFonts/ubuntu_12_bold_2bit.h>
#include <builtinFonts/ubuntu_12_regular_2bit.h>
#include <builtinFonts/ubuntu_15_bold_2bit.h>
#include <builtinFonts/ubuntu_15_regular_2bit.h>
#include <builtinFonts/ubuntu_18_bold_2bit.h>
#include <builtinFonts/ubuntu_18_regular_2bit.h>
#include <builtinFonts/ubuntu_8_regular_2bit.h>
constexpr bool kScaledUi = BoardConfig::DEFAULT_DEVICE.uiScale != 1.0f;
constexpr bool kNativeUiFaces = BoardConfig::DEFAULT_DEVICE.uiScale == 1.5f;

EpdFont smallFont(kNativeUiFaces ? &ubuntu_12_regular_2bit : kScaledUi ? &ubuntu_8_regular_2bit : &ubuntu_8_regular);
EpdFontFamily smallFontFamily(kNativeUiFaces ? 12 : 8, &smallFont);

EpdFont ui10RegularFont(kNativeUiFaces ? &ubuntu_15_regular_2bit
                        : kScaledUi    ? &ubuntu_10_regular_2bit
                                       : &ubuntu_10_regular);
EpdFont ui10BoldFont(kNativeUiFaces ? &ubuntu_15_bold_2bit : kScaledUi ? &ubuntu_10_bold_2bit : &ubuntu_10_bold);
EpdFontFamily ui10FontFamily(kNativeUiFaces ? 15 : 10, &ui10RegularFont, &ui10BoldFont);

EpdFont ui12RegularFont(kNativeUiFaces ? &ubuntu_18_regular_2bit
                        : kScaledUi    ? &ubuntu_12_regular_2bit
                                       : &ubuntu_12_regular);
EpdFont ui12BoldFont(kNativeUiFaces ? &ubuntu_18_bold_2bit : kScaledUi ? &ubuntu_12_bold_2bit : &ubuntu_12_bold);
EpdFontFamily ui12FontFamily(kNativeUiFaces ? 18 : 12, &ui12RegularFont, &ui12BoldFont);

// Definitions for SilentRestart.h. RTC_NOINIT survives ESP.restart() but not power loss.
RTC_NOINIT_ATTR uint32_t silentRebootMagic;
RTC_NOINIT_ATTR uint32_t silentRebootTarget;
RTC_NOINIT_ATTR uint32_t silentRebootPayload;
constexpr uint32_t SILENT_REBOOT_MAGIC = 0xC1EAB007;
constexpr uint32_t SILENT_REBOOT_TARGET_HOME = 0;
constexpr uint32_t SILENT_REBOOT_TARGET_READER = 1;
constexpr uint32_t SILENT_REBOOT_TARGET_SETTINGS = 2;
constexpr uint32_t SILENT_REBOOT_TARGET_JOIN_NETWORK = 3;
constexpr uint32_t SILENT_REBOOT_TARGET_DESSEN = 4;
constexpr uint32_t SILENT_REBOOT_TARGET_XTC_RECOVERY = 5;
constexpr uint32_t SILENT_REBOOT_TARGET_AUDIOBOOK = 6;
constexpr uint32_t SILENT_REBOOT_TARGET_MAX = SILENT_REBOOT_TARGET_AUDIOBOOK;
constexpr uint32_t SILENT_REBOOT_LIGHT_ON = 1U << 0;
constexpr uint32_t SILENT_REBOOT_READER_ORIENTATION_VALID = 1U << 1;
constexpr uint32_t SILENT_REBOOT_READER_ORIENTATION_SHIFT = 2;
constexpr uint32_t SILENT_REBOOT_READER_ORIENTATION_MASK = 0x3U;
// Bits 1-3 belong to Razor-Crest's reader orientation snapshot.
constexpr uint32_t SILENT_REBOOT_SUPPRESS_POWER = 1U << 4;
constexpr uint32_t SILENT_REBOOT_AUDIOBOOK_BT = 1U << 5;

// How the device is coming back to life, resolved once at boot. Both resume
// flows suppress the splash and leave the panel holding its pre-boot frame; a
// plain boot shows the splash. See setup() for the resolution.
enum class BootResume : uint8_t {
  Splash,          // cold boot, flash, panic, or plain reboot
  Silent,          // heap-defrag ESP.restart() (RTC flag; lost on power loss)
  SplashlessWake,  // wake from deep sleep with the splash suppressed by the SD flag
};

// Latched true once enterDeepSleep() commits to sleeping, before it tears down
// the current activity. WiFi activities call silentRestart() in onExit() to
// clear heap fragmentation on the way out, but deep sleep is a full chip reset
// on wake and already clears the heap, so rebooting here would just power the
// device back up against the user's sleep gesture. Never cleared:
// startDeepSleep() does not return, so a set latch only ends at the wakeup reset.
static bool deepSleepInProgress = false;
static unsigned long lastInputTime = 0;

// Screens that block auto-sleep can hold one static image for as long as they
// run. Once input stops, power the panel down as sleep does; the next paint wakes it.
// The EEGO A4 does this on every screen, as its stock firmware does: its panel
// fuzzes and shows earlier screens when left powered. Its driver times the
// power-off itself, 500 ms after the last refresh, whatever the input does.
static void idleDisplayWhileAwake() {
  if (!BoardConfig::isEegoA4() && (!activityManager.preventAutoSleep() || millis() - lastInputTime < 30000)) return;
  RenderLock lock(RenderLock::Mode::Try);
  if (lock.ownsLock()) display.controllerIdle();
}

// A silent restart is internal maintenance, so the light must come back exactly
// as the user left it. SETTINGS.frontlightOn is the saved preference and
// legitimately diverges from the live state (a wake with Restore Light on Wake
// off leaves the light off while the saved "was on" preference is kept), so
// carry the live state across the reboot instead of re-deriving it from
// settings. Cleared with the magic in setup().
static void armSilentReboot(const uint32_t target) {
  silentRebootTarget = target;
  silentRebootPayload = Frontlight.isOn() ? SILENT_REBOOT_LIGHT_ON : 0;
  // Auto-rotation updates SETTINGS.orientation in RAM but intentionally avoids
  // an SD write on every turn. A sync return must restore that live orientation
  // after the heap-defragmenting restart, not the older on-disk value.
  if (target == SILENT_REBOOT_TARGET_READER && SETTINGS.orientation < CrossPointSettings::ORIENTATION_COUNT) {
    silentRebootPayload |= SILENT_REBOOT_READER_ORIENTATION_VALID |
                           (static_cast<uint32_t>(SETTINGS.orientation) << SILENT_REBOOT_READER_ORIENTATION_SHIFT);
  }
  if (mappedInputManager.suppressPowerAfterRestart()) silentRebootPayload |= SILENT_REBOOT_SUPPRESS_POWER;
  silentRebootMagic = SILENT_REBOOT_MAGIC;
}

// Returns instead of rebooting when sleep supersedes the reboot; callers keep
// running in that case.
static void silentRestartTo(const uint32_t target, const char* targetName, uint32_t extraPayload = 0) {
  if (deepSleepInProgress) return;  // sleeping supersedes the heap-defrag reboot
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  AudiobookSession::instance().release();
#endif
  armSilentReboot(target);
  silentRebootPayload |= extraPayload;
  LOG_DBG("MAIN", "Silent restart (target=%s)", targetName);
  // E-ink retains the previous frame until the target's first paint lands
  // (~2-3s). Without an overlay, users don't see the reboot and fire input
  // through to the new activity. On Home, Select on the default
  // selectorIndex=0 opens the most-recent book, looking like a trampoline back
  // to the reader they just exited.
#if CROSSPOINT_DESSEN_APPS
  if (target != SILENT_REBOOT_TARGET_DESSEN) GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
#else
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
#endif
  delay(50);
  ESP.restart();
}

void silentRestart() { silentRestartTo(SILENT_REBOOT_TARGET_HOME, "home"); }

void silentRestartToReader() { silentRestartTo(SILENT_REBOOT_TARGET_READER, "reader"); }

void silentRestartToXtcReader() { silentRestartTo(SILENT_REBOOT_TARGET_XTC_RECOVERY, "xtc-recovery"); }

void silentRestartToSettings() { silentRestartTo(SILENT_REBOOT_TARGET_SETTINGS, "settings"); }
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
void silentRestartToAudiobook(bool bluetooth) {
  silentRestartTo(SILENT_REBOOT_TARGET_AUDIOBOOK, "audiobook",
                  bluetooth ? SILENT_REBOOT_AUDIOBOOK_BT : 0);
}
#endif

#if CROSSPOINT_DESSEN_APPS
void silentRestartToDessen(const std::string&) { silentRestartTo(SILENT_REBOOT_TARGET_DESSEN, "dessen"); }
#endif

void silentRestartToJoinNetwork() {
  if (deepSleepInProgress) return;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  auto& audio = AudiobookSession::instance();
  const bool listening = audio.isPlaying() || audio.hasPendingResume() || audio.isRecovering();
  audio.prepareForNetwork();
  const auto heap = HalMemory::getInternalHeap();
  // Wi-Fi plus TLS consumes internal (not PSRAM) memory. Only restart when
  // pressure warrants it, and never interrupt a listening session.
  LOG_INF("WIFI", "Before join: internal free=%u largest=%u",
          static_cast<unsigned>(heap.freeBytes), static_cast<unsigned>(heap.largestBlockBytes));
  if (listening ||
      (heap.freeBytes >= 96 * 1024 && heap.largestBlockBytes >= 48 * 1024)) return;
  audio.release();
#elif FREEINK_CAP_TOUCH
  // A software reset would cycle touch/frontlight rails; those boards proceed
  // into Join Network without the fresh-heap reboot (return, don't stop WiFi —
  // this runs on the way *in*, unlike the exit-time silentRestart()).
  if (BoardConfig::hasTouch()) return;
#endif
  armSilentReboot(SILENT_REBOOT_TARGET_JOIN_NETWORK);
  LOG_DBG("MAIN", "Silent restart (target=join-network)");
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  delay(50);
  ESP.restart();
}

void restartToHomeAfterStorageHandoff() {
  if (deepSleepInProgress) return;  // sleeping supersedes the storage handoff reboot
  armSilentReboot(SILENT_REBOOT_TARGET_HOME);
  LOG_DBG("MAIN", "Restart after storage handoff (target=home)");
  // Keep the USB artwork visible until Home redraws after restart.
  // Theme fonts are unavailable while the SD card is owned by the USB host.
  handoffUsbOtgToSerialJtag();
  ESP.restart();
}

void toggleFrontlight() {
  if (!Frontlight.present()) return;
  const bool lightOn = !Frontlight.isOn();
  Frontlight.setOn(lightOn);
  SETTINGS.frontlightOn = lightOn ? 1 : 0;
  SETTINGS.saveToFile();
  LOG_INF("LIGHT", "Frontlight toggled %s", lightOn ? "on" : "off");
}

// Applies the slide switch's position to the bound function at boot, on each
// change, and when its binding changes; the physical position stays the source
// of truth, as on stock.
void handleSlideSwitch() {
  static int appliedAction = -1;
  static int appliedOn = -1;
  if (!gpio.hasToggleSwitch()) return;
  // Compare the position, not the change edge: transfer loops poll input and
  // clear the edge before this runs.
  const bool on = gpio.isToggleSwitchOn();
  if (appliedAction == SETTINGS.slideSwitchAction && appliedOn == static_cast<int>(on)) return;
  appliedAction = SETTINGS.slideSwitchAction;
  appliedOn = on;
  switch (SETTINGS.slideSwitchAction) {
    case CrossPointSettings::SLIDE_SWITCH_NIGHT_MODE:
      if ((SETTINGS.screenInverted != 0) == on) return;
      SETTINGS.screenInverted = on ? 1 : 0;
      break;
    case CrossPointSettings::SLIDE_SWITCH_TOUCH_CONTROLS:
      if ((SETTINGS.touchReaderControls != CrossPointSettings::TOUCH_READER_OFF) == on) return;
      SETTINGS.touchReaderControls = on ? CrossPointSettings::TOUCH_READER_ON : CrossPointSettings::TOUCH_READER_OFF;
      break;
    default:
      // Also compare the saved state: setup() lit the light from the switch
      // without updating it.
      if (!Frontlight.present() || (Frontlight.isOn() == on && (SETTINGS.frontlightOn != 0) == on)) return;
      Frontlight.setOn(on);
      SETTINGS.frontlightOn = on ? 1 : 0;
      break;
  }
  SETTINGS.saveToFile();
  activityManager.requestUpdate();
  LOG_INF("SWITCH", "Slide switch %s", on ? "on" : "off");
}

// Bluetooth page turner (lib/BlePageTurner): what the module may ask of this firmware. The module
// owns the radio; loop() tells it what is on screen, and the screen changes and sleep ask it to stop.
namespace pageturner {
std::atomic<bool> holdsCpu{false};

bleturner::Heap heap() {
  const auto h = HalMemory::getInternalHeap();
  return {h.freeBytes, h.largestBlockBytes};
}

// Runs on the radio's start task. Only TRIES the render lock: the render task can hold it through a
// chapter build that is waiting for this very radio.
bool releaseCaches() {
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) return false;
  fontCacheManager.releaseSdFontCaches();
  return true;
}

bool deliver(const bleturner::Action action) {
  switch (action) {
    case bleturner::Action::NextPage:
      return activityManager.remoteTurn(true, false);
    case bleturner::Action::PrevPage:
      return activityManager.remoteTurn(false, false);
    case bleturner::Action::NextChapter:
      return activityManager.remoteTurn(true, true);
    case bleturner::Action::PrevChapter:
      return activityManager.remoteTurn(false, true);
    case bleturner::Action::Confirm:
      return activityManager.remoteClick(RemoteButton::Confirm);
    case bleturner::Action::Back:
      return activityManager.remoteClick(RemoteButton::Back);
    case bleturner::Action::ReaderMenu:
      return activityManager.remoteShortcut(true);
    case bleturner::Action::SaveQuote:
      return activityManager.remoteShortcut(false);
    case bleturner::Action::None:
      return false;
  }
  return false;
}

bool yieldForRadio() { return true; }        // the reader keeps no parser alive between pages
bool fileTransferActive() { return false; }  // file transfer is a screen of its own: the radio is off there
void restartIntoBook() { silentRestartToReader(); }

// The radio needs a steady clock while it is up or changing state.
void holdFullSpeed(const bool hold) {
  holdsCpu.store(hold);
  if (hold) powerManager.setPowerSaving(false);
}

void log(const bool error, const char* format, va_list args) {
#ifdef ENABLE_SERIAL_LOG
  if (!error && LOG_LEVEL < 1) return;
  char line[160];
  vsnprintf(line, sizeof(line), format, args);
  logPrintf(error ? "ERR" : "INF", "BLE", "%s", line);
#else
  (void)error;
  (void)format;
  (void)args;
#endif
}

const bleturner::Host host{heap,          releaseCaches, deliver, yieldForRadio, fileTransferActive, restartIntoBook,
                           holdFullSpeed, log,           nullptr};
}  // namespace pageturner

constexpr char SLEEP_FRAME_FILE[] = "/.crosspoint/sleep_frame.bin";

static void saveSleepFrameBuffer() {
  HalFile file;
  if (!Storage.openFileForWrite("SLP", SLEEP_FRAME_FILE, file)) return;
  file.write(renderer.getFrameBuffer(), renderer.getBufferSize());
  file.close();
}

static bool loadSleepFrameBuffer() {
  HalFile file;
  if (!Storage.openFileForRead("SLP", SLEEP_FRAME_FILE, file)) return false;
  const size_t bufferSize = display.getBufferSize();
  const size_t bytesRead = file.read(display.getFrameBuffer(), bufferSize);
  file.close();
  if (bytesRead != bufferSize) {
    Storage.remove(SLEEP_FRAME_FILE);
    return false;
  }
  Storage.remove(SLEEP_FRAME_FILE);
  return true;
}

// The saved networks to try at sleep, best first, at most two. One saved
// network is tried directly. With several, a scan finds which are in range:
// the last-used one comes first, then the strongest. The scan costs a few
// seconds but avoids waiting out the join deadline on a network that is not there.
static std::vector<WifiCredential> pickSleepNetworks() {
  std::vector<WifiCredential> picked;
  if (WIFI_STORE.getCredentialCount() <= 1) {
    if (auto only = WIFI_STORE.getCredentialAt(0)) picked.push_back(std::move(*only));
    return picked;
  }
  const std::string last = WIFI_STORE.getLastConnectedSsid();
  std::vector<std::pair<int32_t, WifiCredential>> inRange;
  const int16_t found = WiFi.scanNetworks();
  for (int16_t i = 0; i < found; i++) {
    auto cred = WIFI_STORE.findCredential(WiFi.SSID(i).c_str());
    if (!cred) continue;
    // A network can be listed once per access point; keep its strongest entry.
    const int32_t rssi = cred->ssid == last ? INT32_MAX : WiFi.RSSI(i);
    const auto same = std::find_if(inRange.begin(), inRange.end(),
                                   [&](const auto& entry) { return entry.second.ssid == cred->ssid; });
    if (same == inRange.end()) {
      inRange.emplace_back(rssi, std::move(*cred));
    } else if (rssi > same->first) {
      same->first = rssi;
    }
  }
  WiFi.scanDelete();
  for (size_t i = 0; i < inRange.size() && i < 2; i++) {
    const auto best = std::max_element(inRange.begin(), inRange.end(),
                                       [](const auto& a, const auto& b) { return a.first < b.first; });
    picked.push_back(std::move(best->second));
    best->first = INT32_MIN;  // taken
  }
  return picked;
}

// Joins a saved network for work done on the way into sleep.
// Bounded by a 10-second deadline per network, two networks at most, and
// skipped below 20% battery; every reason
// for not connecting is logged, because sleep itself never reports a failure.
static bool joinWifiForSleep(const bool showPopup) {
  if (WiFi.status() == WL_CONNECTED) return true;
  // A failed reading is not a low battery: only a known low level skips the join.
  uint16_t battery = 0;
  if (!powerManager.readBatteryPercentage(battery)) {
    LOG_INF("SLP", "Battery level unreadable; joining WiFi anyway");
  } else if (battery < 20) {
    LOG_INF("SLP", "Sleep WiFi join skipped: battery %u%% is below 20%%", battery);
    return false;
  }
  // Sleep can be the first WiFi use since boot or deep-sleep wake.
  WIFI_STORE.loadFromFile();
  if (showPopup) GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  AudiobookSession::instance().prepareForNetwork();
#endif
  WiFi.mode(WIFI_STA);
  const std::vector<WifiCredential> networks = pickSleepNetworks();
  if (networks.empty()) {
    LOG_INF("SLP", "Sleep WiFi join skipped: no saved network in range");
    return false;
  }
  // A network can be in range and still refuse the join (changed password, weak
  // signal), so a second saved network gets one attempt.
  // Same preparation as the WiFi screen's connect: no SDK-stored network, a
  // clean station state after the scan, and the strongest access point of a
  // network that has several.
  WiFi.persistent(false);
  WiFi.setScanMethod(WIFI_ALL_CHANNEL_SCAN);
  WiFi.setSortMethod(WIFI_CONNECT_AP_BY_SIGNAL);
  for (const WifiCredential& network : networks) {
    LOG_INF("SLP", "Joining %s", network.ssid.c_str());
    WiFi.disconnect(true, true);
    delay(100);
    WiFi.begin(network.ssid.c_str(), network.password.c_str());
    const unsigned long joinDeadline = millis() + 10000;
    while (WiFi.status() != WL_CONNECTED && millis() < joinDeadline) {
      delay(100);
    }
    if (WiFi.status() == WL_CONNECTED) break;
    LOG_INF("SLP", "Join of %s timed out (status %d)", network.ssid.c_str(), static_cast<int>(WiFi.status()));
  }
  if (WiFi.status() != WL_CONNECTED) return false;
  // Modem sleep can stall requests for seconds; the radio is torn down right after this work.
  WiFi.setSleep(false);
  trustedtime::startSync();  // snap the clock floor while the network is up
  return true;
}

constexpr pluginevents::DrainLimits SLEEP_DRAIN_LIMITS{4, 15000};


// sleep.enter must be queued before the sleep screen replaces the reader
// activity: the event carries the reader snapshot, and activity teardown fires
// reader.exit later. Network delivery is split around the paint below.
static void emitSleepPluginEvents() {
  // Activity-owned state must be queued before sleep.enter and before the
  // same-sleep drains. The hook is idempotent with ordinary activity teardown.
  activityManager.prepareForSleep();

  pluginevents::Var vars[3];
  size_t varCount = 0;
  char percent[8];
  char endPercent[8];
  const ScreenshotInfo info = activityManager.getScreenshotInfo();
  if (info.readerType != ScreenshotInfo::ReaderType::None && !APP_STATE.openEpubPath.empty()) {
    snprintf(percent, sizeof(percent), "%d", info.progressPercent);
    snprintf(endPercent, sizeof(endPercent), "%d", info.endProgressPercent);
    vars[varCount++] = {"book", APP_STATE.openEpubPath.c_str()};
    vars[varCount++] = {"percent", percent};
    vars[varCount++] = {"end_percent", endPercent};
  }
  pluginevents::emit(pluginevents::Event::SleepEnter, vars, varCount);
}

// True when this sleep paints the custom source a plugin download can replace.
// Covers, Quick Resume and selected wallpaper packs
// never read /sleep.bmp, so a sleep-image download would be invisible.
static bool showsPluginSleepImage(const bool quickResume) {
  if (quickResume) return false;
  // A selected wallpaper pack replaces the /sleep.bmp +
  // wallpaper-pool source, so plugin images are ignored.
  if (SETTINGS.wallpaperPackId[0] != '\0') return false;
  return sleepscreen::showsCustomSource(SETTINGS.sleepScreen, APP_STATE.lastSleepFromReader,
                                        /*coverFallback=*/false);
}

// Reused by sleep-event delivery and automatic book-open sync. The standard
// network picker remains exclusive to interactive Wi-Fi operations.
bool connectLastUsedWifi(const uint32_t timeoutMs, const bool showPopup) {
  if (powerManager.getBatteryPercentage() < 20) return false;
  if (WiFi.status() == WL_CONNECTED) return true;
  WIFI_STORE.loadFromFile();
  const auto cred = WIFI_STORE.findCredential(WIFI_STORE.getLastConnectedSsid());
  if (!cred) return false;

  if (showPopup) GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  AudiobookSession::instance().prepareForNetwork();
#endif
  WiFi.mode(WIFI_STA);
  WiFi.begin(cred->ssid.c_str(), cred->password.c_str());
  const unsigned long startedAt = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - startedAt < timeoutMs) {
    delay(100);
  }
  return WiFi.status() == WL_CONNECTED;
}

// The optional popup is painted over by the sleep screen; post-paint callers
// never request it, preserving the retained frame.
static bool joinSleepWifi(const bool showPopup) { return joinWifiForSleep(showPopup); }

// Runs one half of the sleep-entry drain. SleepImage must run before the sleep
// screen paints so a fetched image appears on this sleep; Deferred runs after
// the paint with no renderer, so plugin toasts cannot overwrite the retained
// frame. Sleep never blocks on the network: one sleep makes at most one saved-network join
// sequence (joinFailed), and a failure leaves the events queued for the next
// online drain (at-least-once).
static void drainSleepPlugins(const pluginevents::DrainKind kind, const bool showPopup, bool& joinFailed) {
  const bool alreadyOnline = WiFi.status() == WL_CONNECTED;
  if (!alreadyOnline && !pluginevents::wantsConnect(kind)) return;
  if (!alreadyOnline) {
    if (joinFailed) return;
    if (!joinSleepWifi(showPopup)) {
      joinFailed = true;
      LOG_DBG("MAIN", "Sleep-event WiFi join timed out; deferring delivery");
      return;
    }
  }
  pluginevents::drain(nullptr, kind, 4, SLEEP_DRAIN_LIMITS);
}

uint64_t timedSleepScreenRefreshUs() {
  // The timer is a deep-sleep refresh scheduler, not just a wallpaper
  // carousel. Virtual sources (e.g. Reading Statistics) can repaint on wake.
  // In Cover + Custom only the custom-source sleeps are worth waking for: a
  // cover painted at sleep entry must stay untouched and must not cause wakes.
  if (!sleepscreen::showsCustomSource(SETTINGS.sleepScreen, APP_STATE.lastSleepFromReader,
                                      APP_STATE.lastSleepCoverFallback))
    return 0;
  return SETTINGS.getTimedSleepScreenRefreshUs();
}

#if FREEINK_DEVICE_PICCO
// Charge strip along the bottom of the retained sleep screen.
static void drawSleepChargeStrip(const bool charging, const uint16_t percent) {
  RenderLock lock;
  const int h = renderer.getLineHeight(SMALL_FONT_ID) + 12;
  const int y = renderer.getScreenHeight() - h;
  renderer.fillRect(0, y, renderer.getScreenWidth(), h, false);
  char text[48];
  snprintf(text, sizeof(text), "%s  %u%%", charging ? tr(STR_CHARGING) : tr(STR_CHARGED), percent);
  renderer.drawCenteredText(SMALL_FONT_ID, y + 6, text);
  if (!renderer.displayRetainedGrayscaleOverlay(0, y, renderer.getScreenWidth(), h)) {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}

// Shows the charge strip while the power HAL holds sleep on USB power, and
// removes it again if USB goes away. Returns true when the power button ended
// the hold.
static bool holdSleepWhileUsbPowered() {
  if (!gpio.isUsbConnected()) return false;
  // Keep the sleep frame so unplugging can remove the strip. 48 KB of PSRAM,
  // freed when the hold ends.
  const size_t frameSize = renderer.getBufferSize();
  auto* const sleepFrame = static_cast<uint8_t*>(heap_caps_malloc(frameSize, MALLOC_CAP_SPIRAM));
  if (sleepFrame) memcpy(sleepFrame, renderer.getFrameBuffer(), frameSize);
  const bool buttonPressed = powerManager.holdWhileUsbPowered(gpio, drawSleepChargeStrip);
  if (!buttonPressed) {
    RenderLock lock;
    if (sleepFrame) memcpy(renderer.getFrameBuffer(), sleepFrame, frameSize);
    const int h = renderer.getLineHeight(SMALL_FONT_ID) + 12;
    const int y = renderer.getScreenHeight() - h;
    if (!renderer.displayRetainedGrayscaleOverlay(0, y, renderer.getScreenWidth(), h, true) && sleepFrame) {
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    }
  }
  heap_caps_free(sleepFrame);
  return buttonPressed;
}

// The Picco USB charge-strip hold accepted a Power press. The press may be
// released during later touch/storage teardown, before a level-sensitive ESP
// deep-sleep wake source could use it. Resume from saved state immediately
// instead of risking a sleep that cannot be woken by the completed click.
static bool resumeAfterPiccoUsbHold() {
  if (!holdSleepWhileUsbPowered()) return false;
  const bool resumeBook = APP_STATE.lastSleepFromReader && !APP_STATE.openEpubPath.empty();
  armSilentReboot(resumeBook ? SILENT_REBOOT_TARGET_READER : SILENT_REBOOT_TARGET_HOME);
  // This is a user wake, not maintenance. Restore the saved wake-light policy,
  // not the temporary light-off state used for the sleep/charge strip.
  silentRebootPayload =
      SETTINGS.frontlightOn != 0 && SETTINGS.frontlightRestoreOnWake != 0 ? SILENT_REBOOT_LIGHT_ON : 0;
  ESP.restart();
  return true;
}
#endif

// Enter deep sleep mode
#if FREEINK_DEVICE_PAPERS3
// The side button cuts chip power for an instant instead of reaching a GPIO,
// so a click while running looks like a cold boot. This flash record tells the
// two apart: it stays non-zero unless the last session ended in a clean sleep.
enum class RunState : uint8_t { Asleep = 0, Running = 1, Reading = 2 };

RunState loadRunState() {
  Preferences prefs;
  if (!prefs.begin("cprun", true)) return RunState::Asleep;
  const uint8_t raw = prefs.getUChar("state", 0);
  prefs.end();
  return raw <= static_cast<uint8_t>(RunState::Reading) ? static_cast<RunState>(raw) : RunState::Asleep;
}

// Returns false when the record could not be written; the next call retries.
bool noteRunState(const RunState state) {
  static uint8_t stored = 0xFF;
  if (stored == static_cast<uint8_t>(state)) return true;
  Preferences prefs;
  if (!prefs.begin("cprun", false)) return false;
  const bool written = prefs.putUChar("state", static_cast<uint8_t>(state)) != 0;
  prefs.end();
  if (written) stored = static_cast<uint8_t>(state);
  return written;
}

// Quick Resume and the transparent sleep screens draw over the page on screen.
// A click cuts power and loses the framebuffer, so paint the page again first.
// Outside a book the last screen is not recorded; Home stands in for it.
void repaintForClickSleep() {
  if (SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME &&
      SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::TRANSPARENT_CUSTOM &&
      SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::COVER_TRANSPARENT) {
    return;
  }
  if (APP_STATE.lastSleepFromReader && !APP_STATE.openEpubPath.empty()) {
    // Cleared in RAM only while the reader opens, so another power cut or a
    // failed paint does not forget the book. The panel shows this page: refresh fast.
    const auto path = std::exchange(APP_STATE.openEpubPath, {});
    activityManager.goToReader(path, true);
    activityManager.requestUpdateAndWait();
    APP_STATE.openEpubPath = path;
  } else {
    activityManager.goHome();
    activityManager.requestUpdateAndWait();
    activityManager.requestUpdateAndWait();  // the first paint can leave the cover-loading popup up
  }
}
#endif

void enterDeepSleep(bool fromTimeout = false) {
  HalPowerManager::Lock powerLock;  // Ensure we are at normal CPU frequency for sleep preparation
#if FREEINK_DEVICE_PAPERS3
  noteRunState(RunState::Asleep);
#endif
  // Go dark before Bluetooth shutdown, sleep-image downloads, and screen rendering.
  // Keep the saved frontlight preference for restore-on-wake.
  Frontlight.setOn(false);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  AudiobookSession::instance().release();
#endif
  APP_STATE.lastSleepFromReader = activityManager.isReaderActivity();
  APP_STATE.lastSleepCoverFallback = false;

  // Sleep may end in a power-off (battery death, latch); persist the clock
  // floor now so a later cold boot resumes from it.
  trustedtime::note();

  // Stop Bluetooth before plugin delivery can start WiFi; a timeout defers delivery.
  deepSleepInProgress = true;
  const bool bluetoothStopped = bleturner::beforeSleep(2000);
  if (!bluetoothStopped) LOG_ERR("SLP", "Bluetooth did not stop; deferring sleep-event delivery");
  const bool isQuickResumeSleep =
      SETTINGS.sleepScreen == CrossPointSettings::SLEEP_SCREEN_MODE::QUICK_RESUME ||
      (fromTimeout &&
       SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT);

  emitSleepPluginEvents();
  CrossPointPosition sleepLocal{};
  SavedProgressPosition sleepSaved{};
  KOReaderMetadata sleepMetadata;
  const bool syncOnSleepReady = bluetoothStopped && powerManager.getBatteryPercentage() >= 20 &&
                                KOREADER_STORE.getSyncOnSleep() && KOREADER_STORE.hasCredentials() &&
                                activityManager.captureSleepSyncProgress(sleepLocal, sleepSaved, sleepMetadata);
  bool sleepWifiJoinFailed = false;
  if (bluetoothStopped && showsPluginSleepImage(isQuickResumeSleep)) {
    // Only a sleep image this mode actually paints is worth joining for; the
    // popup is painted over by goToSleep() below.
    drainSleepPlugins(pluginevents::DrainKind::SleepImage, /*showPopup=*/true, sleepWifiJoinFailed);
  }

  // Every sleep mode leaves a complete retained frame on the e-ink panel. Keep
  // it visible until the first useful reader or home paint replaces it.
  APP_STATE.showBootScreen = false;

  APP_STATE.saveToFile();

  const bool canSaveSleepFrame = activityManager.goToSleep(fromTimeout);
  // Cover rendering may have fallen back to the custom source. Persist that
  // outcome before timer wake so a reader-origin fallback can refresh.
  if (APP_STATE.lastSleepCoverFallback) APP_STATE.saveToFile();

  if (canSaveSleepFrame && isQuickResumeSleep) {
    saveSleepFrameBuffer();
  } else if (Storage.exists(SLEEP_FRAME_FILE)) {
    // A stale Quick Resume frame must not replace the selected sleep screen during wake.
    Storage.remove(SLEEP_FRAME_FILE);
  }

  // The sleep screen is on the panel now, so deferred plugin actions cannot
  // disturb it: drain() gets no renderer (no toasts), and requests plus
  // non-image downloads run here instead of delaying the paint.
  if (bluetoothStopped) {
    drainSleepPlugins(pluginevents::DrainKind::Deferred, /*showPopup=*/false, sleepWifiJoinFailed);
  }

  if (syncOnSleepReady) {
    bool connected = WiFi.status() == WL_CONNECTED;
    if (!connected && !sleepWifiJoinFailed) {
      connected = joinSleepWifi(/*showPopup=*/false);
      if (!connected) sleepWifiJoinFailed = true;
    }
    if (connected) {
      KOReaderSyncActivity::syncOnSleep(APP_STATE.openEpubPath, sleepLocal, sleepSaved, std::move(sleepMetadata));
    } else {
      LOG_DBG("KOSync", "Sleep sync skipped: saved WiFi unavailable");
    }
  }

  // Tear down WiFi so the modem power domain isn't held alive across deep sleep.
  // Wake from deep sleep is effectively a chip reset, so no state needs to survive.
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
  }

  const uint64_t timerWakeUs = isQuickResumeSleep ? 0 : timedSleepScreenRefreshUs();
#if FREEINK_DEVICE_PICCO
  if (resumeAfterPiccoUsbHold()) return;
#endif

  halTiltSensor.deepSleep();
  display.deepSleep();
  Storage.prepareForDeepSleep();
  LOG_DBG("MAIN", "Entering deep sleep");

  powerManager.startDeepSleep(gpio, timerWakeUs);
}

void setupDisplayAndFonts(bool seamless = false) {
#if !FREEINK_MCU_C3
  // C3 resolves its controller in HalGPIO::begin() before SPI claims the
  // display pins. X4 Pro skips that C3-only path, so probe here before
  // display.begin() selects and initializes its panel driver.
  static bool controllerResolved = false;
  if (!controllerResolved) {
    controllerResolved = true;
    if (freeink::applyXteinkDisplayController()) {
      LOG_DBG("MAIN", "Panel controller: UltraChip UC81xx variant detected");
    }
  }
#endif

  display.begin(seamless);
  {
    uint8_t levels[4];
    display.imageGrayLevels(levels);
    setPanelGrayLevels(levels);
  }
  renderer.begin();
  activityManager.begin();
  LOG_DBG("MAIN", "Display initialized");

  // Initialize font decompressor for compressed reader fonts
  if (!fontDecompressor.init()) {
    LOG_ERR("MAIN", "Font decompressor init failed");
  }
  fontCacheManager.setFontDecompressor(&fontDecompressor);
  renderer.setFontCacheManager(&fontCacheManager);
  renderer.insertFont(NOTOSANS_14_FONT_ID, notosans14FontFamily);
#ifndef OMIT_FONTS
  renderer.insertFont(NOTOSANS_12_FONT_ID, notosans12FontFamily);
  renderer.insertFont(NOTOSANS_16_FONT_ID, notosans16FontFamily);
  renderer.insertFont(NOTOSANS_18_FONT_ID, notosans18FontFamily);
#endif  // OMIT_FONTS
#if CROSSPOINT_HIRES_UI_ICONS
  renderer.setHiResIcons(kHiResIcons, sizeof(kHiResIcons) / sizeof(kHiResIcons[0]));
#endif
  // UI faces follow the board's UI scale; reader fonts keep their own sizes.
  if (kNativeUiFaces) {
    renderer.insertFont(UI_10_FONT_ID, ui10FontFamily);
    renderer.insertFont(UI_12_FONT_ID, ui12FontFamily);
    renderer.insertFont(SMALL_FONT_ID, smallFontFamily);
  } else {
    renderer.insertUiFont(UI_10_FONT_ID, ui10FontFamily);
    renderer.insertUiFont(UI_12_FONT_ID, ui12FontFamily);
    renderer.insertUiFont(SMALL_FONT_ID, smallFontFamily);
  }

  // Restrict weight changes to UI slots, even when a reader font has the same face.
  renderer.setBoldUiPredicate([](int id) {
    return (id == UI_10_FONT_ID || id == UI_12_FONT_ID || id == SMALL_FONT_ID || id == ThemeFonts::DISPLAY_ID) &&
           SETTINGS.themeFontWeight == CrossPointSettings::WEIGHT_BOLD;
  });
  sdFontSystem.begin(renderer, smallFontFamily, ui10FontFamily, ui12FontFamily);
  UITheme::getInstance().syncFonts();

  LOG_DBG("MAIN", "Fonts setup");
}

RTC_NOINIT_ATTR uint32_t timedPowerWakeStamp;
static constexpr uint32_t TIMED_POWER_PRESS = 0x54505750;
static constexpr uint32_t TIMED_POWER_VERIFIED = 0x54505756;

static HalGPIO::PowerWakeRequest consumeTimedPowerWake() {
  const uint32_t stamp = timedPowerWakeStamp;
  timedPowerWakeStamp = 0;
  if (esp_reset_reason() != ESP_RST_SW) return HalGPIO::PowerWakeRequest::None;
  if (stamp == TIMED_POWER_VERIFIED) return HalGPIO::PowerWakeRequest::Verified;
  if (stamp == TIMED_POWER_PRESS) return HalGPIO::PowerWakeRequest::Pressed;
  return HalGPIO::PowerWakeRequest::None;
}

static void restartForTimerPower() {
  auto request = gpio.powerWakeRequest();
  if (request == HalGPIO::PowerWakeRequest::None) return;
  // Finish the normal 10 ms stability check if the press arrived at teardown.
  const uint32_t started = millis();
  while (request == HalGPIO::PowerWakeRequest::Pressed && millis() - started < HalGPIO::POWER_WAKE_STABILITY_MS) {
    delay(1);
    request = gpio.powerWakeRequest();
  }
  timedPowerWakeStamp = request == HalGPIO::PowerWakeRequest::Verified ? TIMED_POWER_VERIFIED : TIMED_POWER_PRESS;
  gpio.endPowerWakeCapture();
  ESP.restart();  // Peripherals may already be down; resume through ordinary boot.
}

void setup() {
  BoardConfig::holdPowerRails();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  // A deep-sleep wake is the power-off fallback (the Plus's only deep sleep),
  // woken by the expander's INT, which any key or the accelerometer can pull.
  // Unless the power key is held, sleep again now: before the rest of setup, so
  // a short press is still down, and without repeating the power-off pulses.
  if (BoardConfig::isMetalioEInk4Plus() && esp_reset_reason() == ESP_RST_DEEPSLEEP &&
      !freeink::metalioplus::powerKeyHeld()) {
    powerManager.sleepOnExpanderKey();
  }
#endif

#ifdef ENABLE_SERIAL_LOG
#ifdef CROSSPOINT_WAIT_FOR_USB_SERIAL
  // Development builds preserve reliable early CDC logs; release builds let
  // enumeration proceed asynchronously so users do not pay this startup cost.
  delay(250);
#endif
  Serial.begin(115200);
#if LOG_SERIAL_HAS_TX_TIMEOUT
  logSerial.setTxTimeoutMs(1);  // This is a load-bearing 1. Do not modify.
#endif
#endif

  HalSystem::begin();
  // checkPanic() clears the watchdog capture marker after a successful SD
  // dump, so retain the boot classification for the later activity route.
  const bool rebootedFromPanic = HalSystem::isRebootFromPanic();

  // Read-and-clear so a panic later in setup() doesn't loop into silent reboot.
  // Bound the target range too — RTC_NOINIT memory is uninitialized on cold boot.
  const bool isSilentReboot = (silentRebootMagic == SILENT_REBOOT_MAGIC);
  const uint32_t snapshotTarget =
      (isSilentReboot && silentRebootTarget <= SILENT_REBOOT_TARGET_MAX) ? silentRebootTarget : 0;
  const bool silentRebootLightOn = isSilentReboot && (silentRebootPayload & SILENT_REBOOT_LIGHT_ON) != 0;

  const bool restoreReaderOrientation = isSilentReboot && snapshotTarget == SILENT_REBOOT_TARGET_READER &&
                                        (silentRebootPayload & SILENT_REBOOT_READER_ORIENTATION_VALID) != 0;
  const uint8_t readerOrientation = static_cast<uint8_t>(
      (silentRebootPayload >> SILENT_REBOOT_READER_ORIENTATION_SHIFT) & SILENT_REBOOT_READER_ORIENTATION_MASK);
  const bool suppressRestartPower = isSilentReboot && (silentRebootPayload & SILENT_REBOOT_SUPPRESS_POWER) != 0;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const bool resumeAudiobookBluetooth = isSilentReboot && (silentRebootPayload & SILENT_REBOOT_AUDIOBOOK_BT) != 0;
#endif
  silentRebootMagic = 0;
  silentRebootTarget = 0;
  silentRebootPayload = 0;

  gpio.begin();
  powerManager.begin();

#if !FREEINK_DEVICE_METALIO_EINK4_PLUS
  // Board TX-power ceiling. It can only be set once WiFi has started, so it is
  // applied on every STA/AP start rather than at each place that brings WiFi up.
  if (BoardConfig::ACTIVE.wifiMaxTxPower != 0) {
    const auto applyTxCap = [](arduino_event_id_t, arduino_event_info_t) {
      const esp_err_t err = esp_wifi_set_max_tx_power(static_cast<int8_t>(BoardConfig::ACTIVE.wifiMaxTxPower));
      if (err != ESP_OK) LOG_ERR("WIFI", "TX power cap failed: %d", err);
    };
    WiFi.onEvent(applyTxCap, ARDUINO_EVENT_WIFI_STA_START);
    WiFi.onEvent(applyTxCap, ARDUINO_EVENT_WIFI_AP_START);
  }
#else
  // Metalio Plus applies its radio policy synchronously through the driver
  // wrappers in MetalioWifiDiagnostics.cpp. Never mutate the station from
  // the asynchronous STA_START callback: changing protocol can restart it.
  WiFi.onEvent(
      [](arduino_event_id_t, arduino_event_info_t info) {
        LOG_INF("WIFI", "STA disconnected: reason=%u",
                static_cast<unsigned>(info.wifi_sta_disconnected.reason));
      },
      ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
#endif

  const auto resumedTimerPower = consumeTimedPowerWake();
  // Consume PaperMono RTC wake state even after a Power handoff.
  const auto detectedWakeupReason = gpio.getWakeupReason();
  const auto wakeupReason =
      resumedTimerPower != HalGPIO::PowerWakeRequest::None ? HalGPIO::WakeupReason::PowerButton : detectedWakeupReason;
  const bool timerPowerCaptureReady = wakeupReason != HalGPIO::WakeupReason::Timer || gpio.beginPowerWakeCapture();
  // Sample the wake hold now — a click wake is released within milliseconds of
  // boot — but defer the sleep-or-boot decision until SETTINGS is loaded below:
  // click-to-wake is a setting, and an X4 battery power-off cuts all power, so
  // only SD state survives to the next boot.
  constexpr unsigned long WAKE_HOLD_MS = PowerButtonInput::LONG_PRESS_MS;
  // The Metalio boots after the button is released, so it skips the check.
  const bool wakeHoldVerified = resumedTimerPower == HalGPIO::PowerWakeRequest::Verified ||
                                wakeupReason != HalGPIO::WakeupReason::PowerButton || BoardConfig::isMetalioEInk4() ||
                                BoardConfig::isMetalioEInk4Plus() || gpio.verifyPowerButtonWakeup(WAKE_HOLD_MS);
  // EEGO A4: a power-button wake needs the button held until 400 ms after boot
  // unless a click is set to wake. Sampled here, at the deadline; the decision
  // waits for SETTINGS like the one above. A released button ends the wait.
  constexpr unsigned long EEGO_WAKE_HOLD_MS = 400;
  bool eegoWakeHeld = true;
  if (BoardConfig::isEegoA4() && wakeupReason == HalGPIO::WakeupReason::PowerButton) {
    while (millis() < EEGO_WAKE_HOLD_MS && gpio.isPowerButtonPhysicallyPressed()) delay(5);
    eegoWakeHeld = gpio.isPowerButtonPhysicallyPressed();
  }

  // X4 Pro and X4 Classic both map BTN_UP to GPIO0 — an ESP32-S3 boot strap — so
  // gate recovery on the non-strap Down key (GPIO7) to avoid a stuck-in-recovery loop.
  const auto recoveryButton = (BoardConfig::isX4Pro() || BoardConfig::isX4Classic()) ? MappedInputManager::Button::Down
                                                                                     : MappedInputManager::Button::Up;
  // The Picco has no second app slot to flash into (partitions_picco.csv).
  const bool recoveryFirmwareMode = wakeupReason == HalGPIO::WakeupReason::PowerButton && !BoardConfig::isPaperMono() &&
                                    !BoardConfig::isPicco() && mappedInputManager.isPressed(recoveryButton);

  halTiltSensor.begin();
  halClock.begin();

#if FREEINK_DEVICE_X4 || FREEINK_DEVICE_X3
  LOG_INF("MAIN", "Hardware detect: %s", gpio.deviceIsX3() ? "X3" : "X4");
#else
  LOG_INF("MAIN", "Device: %s", BoardConfig::ACTIVE.name);
#endif

  // SD Card Initialization
  // We need 6 open files concurrently when parsing a new chapter
  if (!Storage.begin()) {
    LOG_ERR("MAIN", "SD card initialization failed");
    if (wakeupReason == HalGPIO::WakeupReason::Timer) {
      // An unattended maintenance wake must never strand the reader awake.
      // Settings live on SD, so do not re-arm a timer we can no longer verify.
      halTiltSensor.deepSleep();
      powerManager.startDeepSleep(gpio, 0, true);
      restartForTimerPower();
      ESP.restart();
      return;
    }
    setupDisplayAndFonts(isSilentReboot);
    activityManager.goToFullScreenMessage("SD card error", EpdFontFamily::BOLD);
    return;
  }

  HalSystem::checkPanic();

  APP_STATE.loadFromFile();
  const bool isSleepWake = wakeupReason == HalGPIO::WakeupReason::PowerButton;
  const bool isPersistedSleepWake = isSleepWake && !APP_STATE.showBootScreen;

#if CROSSPOINT_DESSEN_APPS
  std::string resumeDessenPath;
  bool resumeDessenHome = false;
  const bool resumeDessenAvailable = DessenAppActivity::takeResumePath(resumeDessenPath, resumeDessenHome);
#endif
  if (recoveryFirmwareMode) {
    LOG_INF("MAIN", "Recovery firmware mode (%s + POWER held at boot)",
            (BoardConfig::isX4Pro() || BoardConfig::isX4Classic()) ? "DOWN" : "UP");
  }

  // Touch boards default the reader menu to the toolbar overlay instead of the
  // full-screen list. Seeded before the load: fromJson() falls back to the
  // in-memory value only when the file carries no readerMenuStyle key, so a
  // user's saved choice (either style) still wins.
  if (gpio.hasTouch()) {
    SETTINGS.readerMenuStyle = CrossPointSettings::READER_MENU_TOOLBAR;
  }
  SETTINGS.loadFromFile();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  AudiobookSession::instance().initializeFeature();
#if CROSSPOINT_TTS
  readaloud::ReadAloudService::logBoot();
#endif
#endif
  if (restoreReaderOrientation && readerOrientation < CrossPointSettings::ORIENTATION_COUNT) {
    SETTINGS.orientation = readerOrientation;  // Restore the live reader layout without writing to SD.
    LOG_DBG("MAIN", "Restored reader orientation after silent reboot: %u", static_cast<unsigned>(readerOrientation));
  }
  // Push the saved timezone's POSIX rule into the clock (migrating the legacy
  // UTC-offset setting on first boot after the update).
  timezones::applyToClock();
  RECENT_BOOKS.loadFromFile();
  I18N.setLanguage(static_cast<Language>(SETTINGS.language));
  KOREADER_STORE.loadFromFile();
  OPDS_STORE.loadFromFile();
  OPDS_TOKENS.loadFromFile();
  LCP_PASSPHRASES.loadFromFile();
  ThemePackRegistry::getInstance().scan();
  UITheme::getInstance().reload();
  ButtonNavigator::setMappedInputManager(mappedInputManager);
  pluginevents::refreshSubscriptions();
  // Seed the system clock from the battery-backed RTC: on RTC boards it is the
  // only real clock across power-off, and time() is what plugin event
  // timestamps, TLS and file dates read. Placed before trustedtime::init(),
  // whose floor restore vetoes a lagging RTC and restores the floor instead.
  struct tm rtcLocal;
  if (halClock.localTime(rtcLocal)) {
    // localTime() renders the RTC's UTC epoch under the TZ rule applied above,
    // so mktime() inverts it exactly (tm_isdst included).
    trustedtime::adopt(static_cast<int64_t>(mktime(&rtcLocal)));
    LOG_INF("CLK", "RTC clock read: %04d-%02d-%02d %02d:%02d", rtcLocal.tm_year + 1900, rtcLocal.tm_mon + 1,
            rtcLocal.tm_mday, rtcLocal.tm_hour, rtcLocal.tm_min);
  }
  // Restore the monotonic clock floor before anything reads time() (event
  // timestamps, loan-expiry checks).
  trustedtime::init();
  bleturner::begin(pageturner::host, SETTINGS.ble);

  switch (wakeupReason) {
    case HalGPIO::WakeupReason::Timer: {
      restartForTimerPower();
      const uint64_t timerWakeUs =
          timerPowerCaptureReady && !isSilentReboot && !rebootedFromPanic ? timedSleepScreenRefreshUs() : 0;
      LOG_DBG("MAIN", "Wakeup reason: Timer; timed sleep refresh interval=%llu us",
              static_cast<unsigned long long>(timerWakeUs));
      if (timerWakeUs > 0) {
        setupDisplayAndFonts(/*seamless=*/true);
        display.setInverted(false);
        restartForTimerPower();
        SleepActivity timedSleep(renderer, mappedInputManager);
        timedSleep.renderTimedSleepScreen();
        restartForTimerPower();
        display.deepSleep();
      }
      halTiltSensor.deepSleep();
      Storage.prepareForDeepSleep();
      powerManager.startDeepSleep(gpio, timerWakeUs, true);
      restartForTimerPower();
      ESP.restart();
      break;
    }
    case HalGPIO::WakeupReason::PowerButton:
      // With Short Power Button Press = Sleep, a single click wakes on any
      // device; otherwise the button must remain held for a long press.
      // Picco: plugging in USB pulses the wake line; power on, as stock does.
      if (!wakeHoldVerified && SETTINGS.shortPwrBtn != CrossPointSettings::SHORT_PWRBTN::SLEEP &&
          !(FREEINK_DEVICE_PICCO && gpio.isUsbConnected())) {
        LOG_DBG("MAIN", "Power-button wake not held through verification, sleeping");
        Storage.prepareForDeepSleep();
        const uint64_t timerWakeUs =
            resumedTimerPower != HalGPIO::PowerWakeRequest::None ? timedSleepScreenRefreshUs() : 0;
        powerManager.startDeepSleep(gpio, timerWakeUs);
      }
      if (!eegoWakeHeld && SETTINGS.shortPwrBtn != CrossPointSettings::SHORT_PWRBTN::SLEEP) {
        LOG_DBG("MAIN", "Power-button wake released before %lu ms, sleeping", EEGO_WAKE_HOLD_MS);
        Storage.prepareForDeepSleep();
        powerManager.startDeepSleep(gpio);
      }
      break;
    case HalGPIO::WakeupReason::AfterUSBPower:
      // Most devices return to sleep after a USB-powered cold boot.
      LOG_DBG("MAIN", "Wakeup reason: After USB Power");
#if FREEINK_DEVICE_X4PRO || FREEINK_DEVICE_X4CLASSIC || FREEINK_DEVICE_PAPERMONO || FREEINK_DEVICE_EEGO_A4 || \
    FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_PICCO || FREEINK_DEVICE_WS397 || FREEINK_DEVICE_PAPERS3
      // X4 Pro must stay awake so USB Serial/JTAG remains available after leaving
      // USB Drive and reconnecting the cable. Paper Mono and PaperS3 have no
      // armable GPIO wake (the button is behind the PMIC or power latch).
      // Metalio also needs native USB available
      // after a USB-powered boot, as does the Picco. EEGO A4's post-flash reset reads as
      // POWERON (native-USB), so a flash would otherwise be misclassified as a
      // USB-power cold boot and sleep. The Waveshare 3.97 reads the same way (its
      // USB detect is a PMIC register, and charge termination reads as "no USB").
      // Sleeping any of these here would strand the device in a USB-replug boot
      // loop (or sleep right after a flash).
      break;
#else
      Storage.prepareForDeepSleep();
      powerManager.startDeepSleep(gpio);
      break;
#endif
    case HalGPIO::WakeupReason::AfterFlash:
      // After flashing, just proceed to boot
    case HalGPIO::WakeupReason::Other:
    default:
      break;
  }

  // Recover/convert the native history before readers or plugin activities run.
  // Timer wakes and the recovery firmware picker do not access statistics.
  if (!recoveryFirmwareMode &&
      !readingHistory::migrateLegacy(syncEngine::documentId, readingstats::recoverLegacyImport, []() { delay(1); })) {
    LOG_ERR("RMIG", "Native history cutover blocked; legacy files retained");
  }

  // Restore the light only after accepting the wake, so rejected wakes stay dark.
  // Brightness and warmth are always restored, but only once this boot is going
  // to stay awake: a released short press that fails the wake-hold check above
  // must not light the panel on its way back to sleep, and timer/USB
  // maintenance boots never reach this point. A normal wake starts with the
  // light off unless Restore Light on Wake is enabled; silent maintenance
  // reboots replay the live state captured at restart, so they neither go dark
  // nor light up against the user's wake preference. A slide switch bound to
  // the light decides it from its position instead.
  const bool restoreLightOn = isSilentReboot ? silentRebootLightOn
                              : slideSwitchOwnsLight()
                                  ? gpio.isToggleSwitchOn()
                                  : (SETTINGS.frontlightOn != 0 && SETTINGS.frontlightRestoreOnWake != 0);
  Frontlight.begin(SETTINGS.frontlightBrightness, SETTINGS.frontlightWarmth, restoreLightOn);
  // No light to toggle: drop the action so single clicks do not wait for a double click.
  if (!Frontlight.present() && SETTINGS.doublePwrBtn == CrossPointSettings::PWR_FRONTLIGHT) {
    SETTINGS.doublePwrBtn = CrossPointSettings::IGNORE;
  }

  LOG_DBG("MAIN", "Starting CrossPoint version " CROSSPOINT_VERSION);

  // Apply a switch moved during sleep before the first paint, so the wake
  // screen does not draw in the old night mode and then repaint.
  handleSlideSwitch();

  // Resolve the single boot-presentation decision. Skipping the splash also
  // skips the panel-clearing pass and the X3 initial-full-sync arming (see
  // HalDisplay::begin), so the first paint is FAST_REFRESH (~500ms) over the
  // retained frame and input dispatches against a visible UI.
  // Only a verified deep-sleep wake may use the one-shot persisted flag.
  // Otherwise a stale flag could suppress the splash on a cold boot.
  const BootResume resume = isSilentReboot         ? BootResume::Silent
                            : isPersistedSleepWake ? BootResume::SplashlessWake
                                                   : BootResume::Splash;
  bool allowFastInitialReaderRefresh = false;
  bool cleanInitialHome = false;

  setupDisplayAndFonts(resume != BootResume::Splash);

#if FREEINK_DEVICE_PAPERS3
  // A power-on that follows a running session is a button click: show the
  // sleep screen and power off, since the button cannot be read while running.
  // Power lost mid-session reads the same and costs one extra click. The record
  // is cleared first: if that write fails, boot normally instead of sleeping on
  // every power-on.
  if (const RunState lastRun = loadRunState(); lastRun != RunState::Asleep && esp_reset_reason() == ESP_RST_POWERON &&
                                               !recoveryFirmwareMode && noteRunState(RunState::Asleep)) {
    LOG_INF("MAIN", "Power button clicked while running, sleeping");
    APP_STATE.lastSleepFromReader = lastRun == RunState::Reading;
    // The power cut skipped the reader's exit, which clears this load guard.
    // A saved path means the book did open.
    if (APP_STATE.lastSleepFromReader && !APP_STATE.openEpubPath.empty()) APP_STATE.readerActivityLoadCount = 0;
    APP_STATE.saveToFile();
    repaintForClickSleep();
    bleturner::beforeSleep(2000);
    activityManager.goToSleep(false);
    display.deepSleep();
    Storage.prepareForDeepSleep();
    powerManager.startDeepSleep(gpio);
  }
#endif

  uint32_t splashPaintedAtMs = 0;
  switch (resume) {
    case BootResume::Silent:
      // Splash skipped: the routing block below picks the target activity; the
      // panel keeps showing the pre-reboot popup until that first paint lands.
      break;
    case BootResume::SplashlessWake:
      cleanInitialHome = BoardConfig::isMetalioEInk4Plus();
      // One-shot flag: re-arm the splash for the next ordinary boot. Save
      // before any painting so a hang in the blocking paint path can't strand
      // us in a splashless-with-no-frame loop on the next boot.
      APP_STATE.showBootScreen = true;
      APP_STATE.saveToFile();
      if (Storage.exists(SLEEP_FRAME_FILE) && loadSleepFrameBuffer()) {
        if (gpio.deviceIsX3()) {
          // begin() clears the X3 controller RAM, so restore the saved frame as
          // the baseline for the first reader paint without refreshing the panel.
          renderer.cleanupGrayscaleWithFrameBuffer();
          allowFastInitialReaderRefresh = true;
        } else {
          // The sleep image is still on the glass; drivers that track the
          // glass draw the first frame from it instead of from white. Quick
          // Resume leaves it in night polarity.
          display.setInverted(SETTINGS.screenInverted != 0);
          display.setGlassFrame(display.getFrameBuffer());
        }
      } else {
        // With the fading fix the X3 wake refresh is not promoted to HALF, and
        // controller RAM is white; clean the retained sleep image on the first Home paint.
        cleanInitialHome = true;
      }
      break;
    case BootResume::Splash:
      activityManager.goToBoot();
      splashPaintedAtMs = millis();  // BootActivity::onEnter uses a blocking panel refresh.
#if FREEINK_DEVICE_EEGO_A4
      // The A4 splash logo otherwise shows through the first Home selection.
      cleanInitialHome = BoardConfig::isEegoA4();
#endif
      break;
  }

  // Output polarity is resolved per render by ActivityManager (night mode
  // inverts only the reading surfaces), so nothing to restore here.

#if CROSSPOINT_DESSEN_APPS
  // A consumed ticket must not affect a later launch if a recovery/panic
  // screen or another boot destination supersedes its intended app.
  if (resumeDessenAvailable && (recoveryFirmwareMode || rebootedFromPanic || resume != BootResume::Silent ||
                                snapshotTarget != SILENT_REBOOT_TARGET_DESSEN)) {
    DessenAppActivity::abandonResume();
  }
#endif

  const bool isSharedBackPower = (BoardConfig::ACTIVE.input.back == BoardConfig::ACTIVE.input.power &&
                                  BoardConfig::ACTIVE.input.back != BoardConfig::PIN_UNASSIGNED);
  if (recoveryFirmwareMode) {
    // Skip normal home/reader routing: jump straight into the SD firmware picker.
    activityManager.replaceActivity(
        std::make_unique<SdFirmwareUpdateActivity>(renderer, mappedInputManager, /*recoveryMode=*/true));
  } else if (rebootedFromPanic) {
    // If we rebooted from a panic, go to crash report screen to show the panic info
    activityManager.goToCrashReport();
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_XTC_RECOVERY &&
             !APP_STATE.openEpubPath.empty()) {
    if (!activityManager.goToReader(APP_STATE.openEpubPath, /*fastRefresh=*/false, /*autoSync=*/false,
                                    {}, /*xtcRecoveryRetry=*/true)) {
      activityManager.goHome();
    }
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_READER &&
             !APP_STATE.openEpubPath.empty()) {
    activityManager.goToReader(APP_STATE.openEpubPath, /*fastRefresh=*/false, /*autoSync=*/false);
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_JOIN_NETWORK) {
    // Rebooted on the way *into* File Transfer > Join Network for a fresh heap;
    // resume that flow directly instead of landing on home.
    activityManager.goToJoinNetwork();
#if CROSSPOINT_DESSEN_APPS
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_DESSEN && resumeDessenAvailable) {
    auto app = makeUniqueNoThrow<DessenAppActivity>(renderer, mappedInputManager, resumeDessenPath, resumeDessenHome);
    if (app) {
      activityManager.replaceActivity(std::move(app));
    } else {
      LOG_ERR("DSN", "Could not allocate resumed application activity");
      DessenAppActivity::abandonResume();
      activityManager.goHome(HomeMenuItem::NONE, false, true);
    }
#endif
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_AUDIOBOOK &&
             AudiobookSession::instance().featureEnabled()) {
    if (!activityManager.goToAudiobook(true, resumeAudiobookBluetooth)) activityManager.goHome();
#endif
  } else if (resume == BootResume::Silent && snapshotTarget == SILENT_REBOOT_TARGET_SETTINGS) {
    // Back out of the WiFi rows and the user is where they left off, not on Home.
    activityManager.goToSettings(SettingsSection::Network);
  } else if (resume == BootResume::Silent) {
    // target == home (or reader with no open book): land on home — don't fall
    // through to the sleep-wake "resume reader" logic, which fires on stale
    // openEpubPath + lastSleepFromReader from a prior session.
    activityManager.goHome();
  } else if (APP_STATE.openEpubPath.empty() || !APP_STATE.lastSleepFromReader ||
             (!isSharedBackPower && mappedInputManager.isPressed(MappedInputManager::Button::Back)) ||
             APP_STATE.readerActivityLoadCount > 0) {
    // Boot to home screen if no book is open, last sleep was not from reader, back button is held, or reader activity
    // crashed (indicated by readerActivityLoadCount > 0)
    activityManager.goHome(HomeMenuItem::NONE, cleanInitialHome);
  } else {
    // Clear app state to avoid getting into a boot loop if the epub doesn't load
    const auto path = APP_STATE.openEpubPath;
    APP_STATE.openEpubPath = "";
    APP_STATE.readerActivityLoadCount++;
    APP_STATE.saveToFile();
    activityManager.goToReader(path, allowFastInitialReaderRefresh, /*autoSync=*/false);
  }

  // A normal splash should remain visible after its physical panel refresh.
  // The startup route above may consume some of the minimum dwell time.
  // Recovery, panic, silent reboots and splashless wakes remain unaffected.
  if (resume == BootResume::Splash && !recoveryFirmwareMode && !rebootedFromPanic) {
    constexpr uint32_t kMinimumSplashMs = 2000;
    const uint32_t elapsedMs = millis() - splashPaintedAtMs;
    if (elapsedMs < kMinimumSplashMs) delay(kMinimumSplashMs - elapsedMs);
  }

  if (resume == BootResume::Silent) {
    // Wait for the first paint before dispatching input. A boot-time
    // confirm edge could otherwise open the most recent book before Home is visible.
    activityManager.requestUpdateAndWait();
    // Absorb any button held at this point into currentState as a non-edge:
    // two gpio.update() calls separated by > InputManager's 5ms debounce
    // transition the held bit through lastDebounceTime into currentState
    // without setting pressedEvents, so the first loop()'s own gpio.update()
    // sees state == currentState and emits nothing.
    gpio.update();
    delay(10);
    gpio.update();
  }

  mappedInputManager.beginPowerInput(!isSilentReboot || suppressRestartPower, mappedInputManager.isPowerHeld());
  allowSleepAt = millis() + (isSilentReboot ? 0 : 2000);
}

#ifdef CROSSPOINT_SERIAL_TEST_HOOKS
// `end` must be a terminator or point into a terminated buffer: strtol stops at
// the first non-digit, so a token ending at whitespace or '\0' is read bounded.
static bool parseSerialNumber(const char* start, const char* end, long& value) {
  char* next;
  errno = 0;
  value = strtol(start, &next, 10);
  return next != start && next == end && errno != ERANGE && value >= 0;
}

// Takes the next whitespace-separated token out of [cursor, end), leaving cursor
// just after it. The view is empty once only whitespace is left.
static std::string_view nextSerialToken(const char*& cursor, const char* end) {
  while (cursor < end && isspace(static_cast<unsigned char>(*cursor))) ++cursor;
  const char* start = cursor;
  while (cursor < end && !isspace(static_cast<unsigned char>(*cursor))) ++cursor;
  return {start, static_cast<size_t>(cursor - start)};
}

// Parses a whole token as a 0..1 fraction, in decimal or scientific notation.
// NaN and infinity parse but fail the range test, so they are rejected too.
static bool parseSerialFraction(const std::string_view token, float& value) {
  return tryParseNumber(token, value) && value >= 0.0f && value <= 1.0f;
}
#endif

void loop() {
  static unsigned long maxLoopDuration = 0;
  const unsigned long loopStartTime = millis();
  static unsigned long lastMemPrint = 0;

  gpio.setSharedConfirmPowerShortPressEmitsPower(SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP);
  mappedInputManager.update();

  // Bluetooth page turner, before the USB drive's early return: a card handed to USB stops the radio
  // before anything else.
  bleturner::Scene scene{};
  // Home counts only for builds whose radio may start there (the S3 profile, RadioPolicy.h).
  const bool homeShown = activityManager.isForegroundHomeShown();
  const bool remoteContext = activityManager.isRemoteReaderContext();
  scene.where = remoteContext ? bleturner::Where::Reader
                : homeShown   ? bleturner::Where::Home
                              : bleturner::Where::Elsewhere;
  scene.visit = activityManager.visit();
  scene.pageShown = homeShown || remoteContext;
  scene.storageBusy = activityManager.requiresExclusiveStorageLoop();
#if CROSSPOINT_TTS
  if (!scene.storageBusy) {
    if (READ_ALOUD.isActive()) freeink::metalio::serviceHeadphoneHealth(false);
    READ_ALOUD.tick();
    if (mappedInputManager.audiobookToggleClick()) {
      if (READ_ALOUD.isActive()) READ_ALOUD.toggle();
      else if (AudiobookSession::instance().hasBook()) AudiobookSession::instance().togglePlayback();
    }
  }
#endif
  scene.wifiOn = WiFi.getMode() != WIFI_MODE_NULL;
  bool remoteActed = bleturner::tick(scene);

  if (activityManager.requiresExclusiveStorageLoop()) {
    // USB Drive handed the raw SD card to the host. Do not run screenshots,
    // sleep, shortcuts, or normal navigation while its filesystem is detached.
    activityManager.loop();
    if (gpio.wasAnyPressed() || gpio.wasAnyReleased() || gpio.wasTouchActivity() || remoteActed) {
      lastInputTime = millis();
    }
    idleDisplayWhileAwake();
    if (activityManager.preventAutoSleep()) {
      powerManager.setPowerSaving(false);
      delay(10);
    } else {
      // No host is active, so a slower loop is safe. The activity itself times
      // out the raw-storage handoff rather than entering deep sleep detached.
      powerManager.setPowerSaving(true);
      delay(50);
    }
    return;
  }

  // After the exclusive-storage return: it saves settings to the SD card.
  handleSlideSwitch();
  const bool autoRotateReader = SETTINGS.autoRotate && activityManager.isForegroundAutoOrientationReader();
  halTiltSensor.update(SETTINGS.tiltPageTurn, SETTINGS.orientation, activityManager.isForegroundReader(),
                       autoRotateReader);
  const int8_t detectedOrientation = halTiltSensor.takeAutoOrientation();
  if (autoRotateReader && detectedOrientation >= 0) {
    // Runtime orientation changes reflow the reader; the Auto preference is saved separately.
    SETTINGS.orientation = static_cast<uint8_t>(detectedOrientation);
  }

  // Under the render lock, so a step never overlaps the themes' gauge reads.
  static bool gaugeCapacityPending = true;
  if (gaugeCapacityPending) {
    RenderLock lock(RenderLock::Mode::Try);
    if (lock.ownsLock()) gaugeCapacityPending = BatteryMonitor::loadDesignCapacity();
  }

  renderer.setFadingFix(SETTINGS.fadingFix && CrossPointSettings::fadingFixSupported());

#if FREEINK_DEVICE_PAPERS3
  noteRunState(activityManager.isReaderActivity() ? RunState::Reading : RunState::Running);
#endif

  // The ROM console does not depend on Arduino USB CDC's connection state.
  if ((Serial || FREEINK_LOG_TRANSPORT == FREEINK_LOG_TRANSPORT_ROM_PRINTF) && millis() - lastMemPrint >= 10000) {
    const auto heap = HalMemory::getInternalHeap();
    LOG_INF("MEM", "Free: %zu bytes, Total: %zu bytes, Min Free: %zu bytes, MaxAlloc: %zu bytes", heap.freeBytes,
            heap.totalBytes, heap.minFreeBytes, heap.largestBlockBytes);
#ifdef BOARD_HAS_PSRAM
    const auto psram = HalMemory::getPsramHeap();
    LOG_INF("MEM", "PSRAM: Free: %zu bytes, Total: %zu bytes, Min Free: %zu bytes, MaxAlloc: %zu bytes",
            psram.freeBytes, psram.totalBytes, psram.minFreeBytes, psram.largestBlockBytes);
#endif
    lastMemPrint = millis();
  }

  // Handle incoming serial commands,
  // nb: we use logSerial from logging to avoid deprecation warnings
  if (logSerial.available() > 0) {
    String line = logSerial.readStringUntil('\n');
    if (line.startsWith("CMD:")) {
      String cmd = line.substring(4);
      cmd.trim();
      if (cmd == "SCREENSHOT") {
        const uint32_t bufferSize = display.getBufferSize();
        logSerial.printf("SCREENSHOT_START:%d\n", bufferSize);
        uint8_t* buf = display.getFrameBuffer();
        logSerial.write(buf, bufferSize);
        logSerial.printf("SCREENSHOT_END\n");
#ifdef CROSSPOINT_SERIAL_TEST_HOOKS
      } else if (cmd.startsWith("KEY ")) {
        // CMD:KEY CONFIRM|BACK|HOME|NEXT|PREV: one click, as from a page turner.
        String key = cmd.substring(4);
        key.trim();
        key.toUpperCase();
        const RemoteButton button = key == "CONFIRM" ? RemoteButton::Confirm
                                    : key == "BACK"  ? RemoteButton::Back
                                    : key == "HOME"  ? RemoteButton::Home
                                    : key == "NEXT"  ? RemoteButton::Next
                                    : key == "PREV"  ? RemoteButton::Previous
                                                     : RemoteButton::None;
        const bool accepted = mappedInputManager.injectRemoteClick(button);
        remoteActed |= accepted;
        logSerial.print(accepted ? "KEY_OK\n" : "KEY_ERR\n");
      } else if (cmd == "LIGHT" || cmd.startsWith("LIGHT ")) {
        // CMD:LIGHT percent: frontlight brightness, 0 = off. Not saved.
        long percent;
        if (Frontlight.present() && parseSerialNumber(cmd.c_str() + 5, cmd.c_str() + cmd.length(), percent) &&
            percent <= 100) {
          if (percent > 0) Frontlight.setBrightness(static_cast<uint8_t>(percent));
          Frontlight.setOn(percent > 0);
          logSerial.print("LIGHT_OK\n");
        } else {
          logSerial.print("LIGHT_ERR\n");
        }
      } else if (cmd == "TAP" || cmd.startsWith("TAP ")) {
        // CMD:TAP fx fy [ms]: touch at a fraction (0..1) of the screen as it is shown, from the
        // top left, held ms milliseconds (default: lifted on the next loop pass).
        float fx = -1.0f;
        float fy = -1.0f;
        long holdMs = 0;
        const char* cursor = cmd.c_str() + 3;
        const char* const end = cmd.c_str() + cmd.length();
        const std::string_view xToken = nextSerialToken(cursor, end);
        const std::string_view yToken = nextSerialToken(cursor, end);
        const std::string_view holdToken = nextSerialToken(cursor, end);
        const std::string_view extraToken = nextSerialToken(cursor, end);
        if (extraToken.empty() && parseSerialFraction(xToken, fx) && parseSerialFraction(yToken, fy) &&
            (holdToken.empty() || parseSerialNumber(holdToken.data(), holdToken.data() + holdToken.size(), holdMs))) {
          // Inverse of GfxRenderer::tapToLogical's orientation mapping.
          float nx = fx;
          float ny = fy;
          switch (renderer.getOrientation()) {
            case GfxRenderer::Portrait:
              nx = fy;
              ny = 1.0f - fx;
              break;
            case GfxRenderer::PortraitInverted:
              nx = 1.0f - fy;
              ny = fx;
              break;
            case GfxRenderer::LandscapeClockwise:
              nx = 1.0f - fx;
              ny = 1.0f - fy;
              break;
            default:
              break;
          }
          logSerial.print(gpio.injectTap(nx, ny, holdMs) ? "TAP_OK\n" : "TAP_ERR\n");
        } else {
          logSerial.print("TAP_ERR\n");
        }
      } else if (cmd.startsWith("WIFI:")) {
        const String rest = cmd.substring(5);
        const int sep = rest.indexOf(':');
        if (sep < 0) {
          LOG_ERR("DEBUGHOOK", "Usage: CMD:WIFI:<ssid>:<password>");
        } else {
          const String ssid = rest.substring(0, sep);
          const String password = rest.substring(sep + 1);
          LOG_INF("DEBUGHOOK", "Connecting to WiFi SSID '%s'", ssid.c_str());
          powerManager.setPowerSaving(false);  // avoid WiFi init during clock-scaled low-power mode
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
          AudiobookSession::instance().prepareForNetwork();
#endif
          WiFi.mode(WIFI_STA);
          WiFi.begin(ssid.c_str(), password.c_str());
          debugWifiConnecting = true;
          debugWifiStartedAt = millis();
        }
#endif
      }
#if CROSSPOINT_GRAY16_TUNING
      else {
        handleGray16Command(cmd);
      }
#endif
    }
  }

  // Debug hook: poll WiFi connection state and start the web server once
  // joined, then pump handleClient() every loop tick.
  if (debugWifiConnecting) {
    if (WiFi.status() == WL_CONNECTED) {
      debugWifiConnecting = false;
      LOG_INF("DEBUGHOOK", "WiFi connected, IP=%s", WiFi.localIP().toString().c_str());
      debugWebServer.reset(new CrossPointWebServer());
      debugWebServer->begin(renderer);
      LOG_INF("DEBUGHOOK", "Web server running: %d", debugWebServer->isRunning());
    } else if (millis() - debugWifiStartedAt > kWifiDebugConnectTimeoutMs) {
      // Invalid credentials must not hold the device awake indefinitely.
      debugWifiConnecting = false;
      WiFi.mode(WIFI_OFF);
      LOG_ERR("DEBUGHOOK", "WiFi connect timed out after %lu ms", kWifiDebugConnectTimeoutMs);
    } else {
      static unsigned long lastWifiLog = 0;
      if (millis() - lastWifiLog > 2000) {
        lastWifiLog = millis();
        LOG_DBG("DEBUGHOOK", "WiFi status: %d", WiFi.status());
      }
    }
  }
  if (debugWebServer && debugWebServer->isRunning()) {
    // Mirror CrossPointWebServerActivity::loop()'s watchdog-safe burst
    // handling so this debug hook doesn't trip the watchdog on its own.
    resetTaskWatchdogIfSubscribed();
    for (int i = 0; i < 500 && debugWebServer->isRunning(); i++) {
      debugWebServer->handleClient();
      if ((i & 0x1F) == 0x1F) resetTaskWatchdogIfSubscribed();
      if ((i & 0x3F) == 0x3F) yield();
    }
  }

  // Check for any user activity (button press or release) or active background work
  static unsigned long lastActivityTime = millis();
  const bool userInput = gpio.wasAnyPressed() || gpio.wasAnyReleased() || gpio.wasTouchActivity() ||
                         halTiltSensor.hadActivity() || remoteActed ||
                         mappedInputManager.hasRemoteClick();
  if (userInput) lastInputTime = millis();
#if CROSSPOINT_TTS
  if (READ_ALOUD.isActive() && !READ_ALOUD.isPaused() && millis() - lastInputTime >= 3UL * 60 * 60 * 1000) READ_ALOUD.pause();
#endif
  idleDisplayWhileAwake();
  if (userInput || activityManager.preventAutoSleep() || debugWifiConnecting ||
#if CROSSPOINT_TTS
      READ_ALOUD.isSynthesizingOrPlaying() ||
#endif
      (debugWebServer && debugWebServer->isRunning())) {
    lastActivityTime = millis();         // Reset inactivity timer
    powerManager.setPowerSaving(false);  // Restore normal CPU frequency on user activity
  }

  static bool screenshotButtonsReleased = true;
  static bool screenshotComboActive = false;
  if (gpio.isPressed(HalGPIO::BTN_POWER) && gpio.isPressed(HalGPIO::BTN_DOWN)) {
    mappedInputManager.resetPowerButtonInput();
    screenshotComboActive = true;
    if (screenshotButtonsReleased) {
      screenshotButtonsReleased = false;
      mappedInputManager.consumePowerGesture();
      {
        RenderLock lock;
        ScreenshotUtil::takeScreenshot(renderer);
      }
    }
    return;
  }
  if (screenshotComboActive) {
    mappedInputManager.resetPowerButtonInput();
    if (gpio.isPressed(HalGPIO::BTN_POWER)) return;
    if (gpio.wasReleased(HalGPIO::BTN_POWER)) {
      screenshotButtonsReleased = true;
      screenshotComboActive = false;
      return;
    }
    screenshotButtonsReleased = true;
    screenshotComboActive = false;
  }

  if (mappedInputManager.wasPowerReleaseConsumed()) {
    mappedInputManager.resetPowerButtonInput();
    if (!mappedInputManager.powerSleepRequested()) return;
  }

  if (loopStartTime < allowSleepAt && BoardConfig::isPaperMono()) {
    // The PMIC wake click can arrive after setup. Drop it before it can outlast the sleep guard.
    mappedInputManager.resetPowerButtonInput();
  } else if (mappedInputManager.powerSleepClick()) {
    enterDeepSleep();
    return;
  }
  const bool powerDoubleClickEnabled =
      CrossPointSettings::hasPowerDoubleClick() && SETTINGS.doublePwrBtn != CrossPointSettings::IGNORE;

#if defined(CROSSPOINT_NO_AUTO_SLEEP) && CROSSPOINT_NO_AUTO_SLEEP
  // CROSSPOINT_NO_AUTO_SLEEP=1 keeps the device awake on a test bench; the power key still sleeps it.
  const unsigned long sleepTimeoutMs = 0;
#else
  const unsigned long sleepTimeoutMs = SETTINGS.getSleepTimeoutMs();
#endif
  if (sleepTimeoutMs > 0 && millis() - lastActivityTime >= sleepTimeoutMs) {
    LOG_DBG("SLP", "Auto-sleep triggered after %lu ms of inactivity", sleepTimeoutMs);
    enterDeepSleep(true);
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  // With a double-click action and SLEEP, a press still within the click window is a
  // double-click candidate — let it be released and evaluated above instead
  // of sleeping on button-down.
  const bool awaitingClickWindow = powerDoubleClickEnabled &&
                                   SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP &&
                                   gpio.getPowerButtonHeldTime() <= PowerButtonClickInput::MAX_CLICK_HOLD_MS;

  if (!awaitingClickWindow && millis() >= allowSleepAt && mappedInputManager.powerSleepRequested()) {
    // If the screenshot combination is potentially being pressed, don't sleep
    if (gpio.isPressed(HalGPIO::BTN_DOWN)) {
      return;
    }
    LOG_DBG("MAIN", "Power button held %lums, sleeping", gpio.getPowerButtonHeldTime());
    enterDeepSleep();
    // This should never be hit as `enterDeepSleep` calls esp_deep_sleep_start
    return;
  }

  // A completed long hold stays consumed even when sleep is temporarily blocked.
  if (mappedInputManager.wasPowerReleaseConsumed()) return;

#if FREEINK_DEVICE_PAPERMONO
  // Paper Mono reports the PMIC power button as a one-tick click, so the held
  // path above cannot fire. With the default Ignore action, retain the normal
  // power-button meaning and shut down; explicit alternate bindings still win.
  if ((SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::SLEEP ||
       SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::IGNORE) &&
      loopStartTime >= allowSleepAt && mappedInputManager.wasPowerSingleClick()) {
    enterDeepSleep();
    return;
  }
#endif

  // Refresh screen when power button is short-pressed with FORCE_REFRESH setting.
  if (mappedInputManager.homeButtonAction() == HomeButtonAction::ToggleFrontlight) {
    toggleFrontlight();
  }
  if (mappedInputManager.homeButtonAction() == HomeButtonAction::Refresh ||
      (SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::FORCE_REFRESH &&
       mappedInputManager.wasPowerSingleClick())) {
    LOG_DBG("MAIN", "Manual screen refresh triggered");
    if (!activityManager.handleForcedRefresh()) {
      RenderLock lock;
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    }
  }

  // Refresh the battery icon when USB is plugged or unplugged.
  // Placed after sleep guards so we never queue a render that won't be processed.
  // Not while reading: there a repaint is a full page re-render (visible
  // flash, the AA pass re-running, and a frontlight dip under the refresh
  // load); the reader's status bar picks the charging state up on the next
  // page turn instead.
  if (gpio.wasUsbStateChanged() && !activityManager.isReaderActivity()) {
    activityManager.requestUpdate();
  }

  const unsigned long activityStartTime = millis();
  activityManager.loop();
  const unsigned long activityDuration = millis() - activityStartTime;
  // Time blocked in the activity (e.g. a synchronous download) is not idle
  // time, so it is not counted toward auto-sleep.
  lastActivityTime += activityDuration;

  const unsigned long loopDuration = millis() - loopStartTime;
  if (loopDuration > maxLoopDuration) {
    maxLoopDuration = loopDuration;
    if (maxLoopDuration > 50) {
      LOG_DBG("LOOP", "New max loop duration: %lu ms (activity: %lu ms)", maxLoopDuration, activityDuration);
    }
  }

  bool skipLoopDelay = false;
  {
    RenderLock lock(RenderLock::Mode::Try);
    if (!lock.ownsLock()) {
      // Let rendering advance without treating lock contention as idle.
      delay(10);
      return;
    }
    skipLoopDelay = activityManager.skipLoopDelay();
  }

  // Add delay at the end of the loop to prevent tight spinning
  // When an activity requests skip loop delay (e.g., webserver running), use yield() for faster response
  // Otherwise, use longer delay to save power
  if (skipLoopDelay) {
    powerManager.setPowerSaving(false);  // Make sure we're at full performance when skipLoopDelay is requested
    yield();                             // Give FreeRTOS a chance to run tasks, but return immediately
  } else {
    if (millis() - lastActivityTime >= HalPowerManager::IDLE_POWER_SAVING_MS && !pageturner::holdsCpu.load()) {
      // If we've been inactive for a while, increase the delay to save power
      powerManager.setPowerSaving(true);  // Lower CPU frequency after extended inactivity
      // Sleep in short slices and wake the poll as soon as a button contact closes
      // or the touch controller reports a contact.
      // InputManager commits a press only when two consecutive polls agree, so a
      // press shorter than one 50 ms sleep could land in a single sample and be lost.
      const unsigned long idleStart = millis();
      while (millis() - idleStart < 50) {
        delay(10);
        if (gpio.rawInputActive() || gpio.consumeTouchEdge()) break;
      }
    } else {
      // Short delay to prevent tight loop while still being responsive
      delay(10);
    }
  }
}
