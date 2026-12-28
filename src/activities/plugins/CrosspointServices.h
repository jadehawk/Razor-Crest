#pragma once
#if CROSSPOINT_DESSEN_APPS

#include <BoardConfig.h>
#include <freeink/DessenServices.h>

#include "DessenPermissions.h"
#include "components/HeaderBackTapTarget.h"

class GfxRenderer;
class MappedInputManager;

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace freeink {
namespace content {
class Crypto;
}
}  // namespace freeink

// Firmware implementation of the dessen capability services: the thin adapter
// between the sandbox's syscall ABI and CrossPoint's own C++ APIs. It reuses
// what the firmware already has — WolfsslCrypto, HalStorage, the board HALs,
// HttpDownloader, bookkey — and performs no crypto or I/O of its own.
//
// Threading: synchronous calls (crypto, storage, board, time) run inline on the
// render task where the app's step() executes — they are CPU/SD-bound and quick.
// The blocking calls (network, RSA keygen, keyboard entry) must NOT run there
// (TLS overflows the render stack; keygen trips the watchdog), so they are
// *queued*: the service returns kPending, DessenAppActivity::serviceAsyncWork()
// runs networking on its owned worker; the loop handles other operations. poll() reports completion to
// the render task. At most one async op is outstanding, matching the VM.
class CrosspointServices : public dessen::Services {
 public:
  // `appName` scopes device_id and the key store; `appDir` is the plugin folder.
  CrosspointServices(std::string appName, std::string appDir);
  ~CrosspointServices() override;
  bool loadPermissions();
  DessenPermissions& permissions() { return permissions_; }
  const uint8_t* permissionDigest() const { return permissionDigest_; }

  // ---- core ----
  uint32_t timeNow() override;
  int clock(uint8_t* out) override;
  bool randomBytes(uint8_t* out, uint32_t n) override;
  int deviceId(char* out, uint32_t cap) override;
  int locale(char* out, uint32_t cap) override;
  // ---- storage ----
  int fsRead(const char* path, uint8_t* out, uint32_t cap) override;
  int fsReadAt(const char* path, uint32_t offset, uint8_t* out, uint32_t cap) override;
  int screenshot(const char* path) override;
  int fsRename(const char* source, const char* dest) override;
  int fsWrite(const char* path, const uint8_t* data, uint32_t n) override;
  int fsList(const char* path, char* out, uint32_t cap) override;
  int fsDelete(const char* path) override;
  int fsAppDir(char* out, uint32_t cap) override;
  int keystore(const char* path, const uint8_t* key, uint32_t n, uint32_t expires) override;
  // image_convert: the home screen's own cover converter, on the render task as Home runs it.
  int imageConvert(const char* src, const char* dest, uint32_t height) override;
  // launcher / home
  int recents(char* out, uint32_t cap) override;
  int recentShelf(uint32_t first, uint32_t count, char* out, uint32_t cap) override;
  int bookProgress(const char* path) override;
  int validateBookOpen(const char* path) override;
  int readingStatsStart(const uint8_t* book, uint32_t length, uint32_t anchorDay) override;
  int readingStatsRead(uint32_t kind, uint32_t first, uint8_t* out, uint32_t cap) override;
  int bookCover(const char* path, uint32_t height, uint8_t* out, uint32_t cap) override;
  int wifiConnectStart() override;
  int wifiConnectInteractiveStart() override;

  // ---- crypto (all wrap freeink::content::Crypto) ----
  int hash(int algo, const uint8_t* data, uint32_t n, uint8_t* out, uint32_t cap) override;
  int aesCbc(int flags, const uint8_t* keyiv, const uint8_t* data, uint32_t n, uint8_t* out, uint32_t cap) override;
  int rsaEncrypt(const uint8_t* cert, uint32_t cn, const uint8_t* data, uint32_t n, uint8_t* out,
                 uint32_t cap) override;
  int rsaDecrypt(int flags, const uint8_t* priv, uint32_t pn, const uint8_t* data, uint32_t n, uint8_t* out,
                 uint32_t cap) override;
  int rsaSign(int algo, const uint8_t* priv, uint32_t pn, const uint8_t* digest, uint32_t dn, uint8_t* out,
              uint32_t cap) override;
  int pkcs12Parse(const uint8_t* p12, uint32_t n, const char* pass, uint8_t* out, uint32_t cap) override;
  // ---- board ----
  int backlightSet(int brightness, int warm) override;
  int backlightGet() override;
  int battery() override;
  int haptic(int ms, int intensity) override;
  int accel(uint8_t* out) override;
  int qrBitmap(const char* link, uint32_t length, uint8_t* out, uint32_t cap) override;
  // ---- async: queued on the render task, run on the loop task ----
  int keygenStart(uint32_t bits, uint8_t* pub, uint32_t pubCap, uint8_t* priv, uint32_t privCap) override;
  int netStart(const char* request, uint32_t len, const uint8_t* body, uint32_t bn, uint8_t* resp, uint32_t cap) override;
  int netBatchStart(const uint8_t* plan, uint32_t planLen, const uint8_t* body, uint32_t bodyLen,
                    uint8_t* responses, uint32_t responseCap) override;
  int fetchStart(const char* request, uint32_t len, const char* dest) override;
  int textInputStart(const char* prompt, char* out, uint32_t cap) override;
  int poll() override;

  // ---- loop-task side, driven by DessenAppActivity ----
  bool wantsKeyboard() const { return pending_ == Op::TextInput && !done_; }
  bool needsNetworkHeap() const {
    return !done_ && (pending_ == Op::Net || pending_ == Op::NetBatch || pending_ == Op::Fetch || pending_ == Op::WifiStart ||
                      pending_ == Op::WifiConnecting);
  }
  // Called by the operation's sole owner. True when the parked call has completed.
  bool serviceAsyncWork(const std::function<bool()>& shouldAbort = {});
  bool readingStatsBusy() const { return readingStatsActive_.load(std::memory_order_acquire); }
  unsigned readingStatsProgress() const;
  void cancelReadingStats();
  void cancelNetwork() { networkCancelled_.store(true, std::memory_order_relaxed); }
  void failNetwork();
  bool takeWifiPickerRequest();
  // True means a detached request still needs its worker, false means completed.
  bool wifiPickerFinished(bool connected);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  // A standalone join can use the activity loop even on a detached continuation.
  // Connected HTTP can also use that stack when there is no room for a worker.
  bool standaloneWifiWork() const {
    return !done_ && (pending_ == Op::WifiStart || pending_ == Op::WifiConnecting);
  }
  bool wifiJoinPending() const;
  bool connectedHttpWork() const;
  bool prepareWifiRestart(bool retryFromPicker);
  void claimWifiPickerRadio();
#endif
#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS
  bool detachNetworkBuffers(const uint8_t* base, uint32_t size);
  void restoreNetworkBuffers(uint8_t* base);
  bool exportNetworkRequest(std::unique_ptr<uint8_t[]>& data, uint32_t& size) const;
  bool importNetworkRequest(const uint8_t* data, uint32_t size, uint32_t guestSize);
  static constexpr uint32_t MAX_NETWORK_REQUEST = 1024 + 8192 + 256 + 24;
  uint32_t networkResponseOffset() const { return outOffset_; }
  uint32_t networkResponseSize() const { return detachedResponseSize_; }
  uint8_t* networkResponse() const { return detachedResponse_.get(); }
  int networkResult() const { return result_; }
  void cancelSuspendedNetwork();
  void releaseNetworkRadio();
#endif
  // The keyboard prompt the app asked for.
  const std::string& keyboardPrompt() const { return prompt_; }
  // DessenAppActivity delivers the keyboard result (or cancellation) here.
  void deliverText(const char* text);
  void cancelText();

  // ---- button hints ----  the active theme's own, over the keys as the user
  // mapped them. Without a renderer (or on a touch board, or turned) none.
  void setHintContext(GfxRenderer* renderer, const MappedInputManager* input) {
    hintRenderer_ = renderer;
    hintInput_ = input;
  }
  int buttonHintsHeight() override;
  void drawButtonHints(freeink::ui::DrawTarget& target, const freeink::ui::Rect& band,
                       const char* const labels[4]) override;

  int backButton(const freeink::ui::Rect& rect) override;
  void showBackButton() const { HeaderBackTapTarget::set(back_[0], back_[1], back_[2], back_[3]); }
  bool fetchPending() const { return pending_ == Op::Fetch && !done_; }

 private:
  int netStartText(const char* head, const uint8_t* body, uint32_t bn, uint8_t* resp, uint32_t cap);
  int fetchStartText(const std::string& request, const char* dest);
  int16_t back_[4]{};
  static constexpr size_t MAX_SHARED_CREDENTIAL_SIZE = 4096;
  void cleanupDownload();
  int kosyncAccount(uint8_t* out, uint32_t cap);
  enum class Op : uint8_t { None, Net, NetBatch, Fetch, Keygen, TextInput, WifiStart, WifiConnecting, ReadingStats };
  int executeNet(std::string_view request, const uint8_t* body, uint32_t bodySize, uint8_t* out,
                 uint32_t cap, bool detachResponse, bool validateOnly = false,
                 const std::function<bool()>& shouldAbort = {});
  int executeNetBatch(const std::function<bool()>& shouldAbort);

  static int resolve(const char* path, uint32_t maxLen = 255);  // validates an app path (already the SD path)

  DessenPermissions permissions_;
  uint8_t permissionDigest_[32]{};
  std::string appName_, appDir_;
  GfxRenderer* hintRenderer_ = nullptr;
  const MappedInputManager* hintInput_ = nullptr;
  std::unique_ptr<freeink::content::Crypto> crypto_;
  struct ShelfOverlap;
  std::unique_ptr<ShelfOverlap> shelfOverlap_;
  struct ReadingStatsRequest;
  std::unique_ptr<ReadingStatsRequest> readingStats_;
  std::atomic<bool> readingStatsActive_{false};
  bool serviceReadingStats();

  // Single outstanding async op. Buffers point into guest memory (valid while
  // the VM is parked). Request strings from the syscall stack are copied.
  std::atomic<bool> networkCancelled_{false};
  std::atomic<Op> pending_{Op::None};
  std::atomic<bool> done_{false};
  int result_ = 0;
  std::string head_, url_, dest_, prompt_;
  uint8_t kosyncScope_[8]{};
  const uint8_t* body_ = nullptr;
  uint32_t bodySize_ = 0;
  uint8_t* out_ = nullptr;  // net resp / keygen pub / text buffer
  uint32_t outCap_ = 0;
  uint8_t* priv_ = nullptr;  // keygen private buffer
  uint32_t privCap_ = 0;
  uint32_t bits_ = 0;
  enum class WifiPhase : uint8_t { Idle, Connecting, Scanning };
  WifiPhase wifiPhase_ = WifiPhase::Idle;
  unsigned long wifiStart_ = 0;
  unsigned long wifiOverallStart_ = 0;
  bool wifiScanned_ = false;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  bool wifiRetried_ = false;
#endif
  bool interactiveWifi_ = false;
  bool wifiPickerRequested_ = false;
  bool requestWifiPicker();
  bool wifiAutoReconnect_ = true;
  std::string wifiAttempted_;
  std::vector<std::string> wifiCandidates_;
  int startSavedWifi();
  int pollSavedWifi();
  bool beginSavedWifi(const std::string& ssid);
  void finishSavedWifi(bool connected);
#if !defined(BOARD_HAS_PSRAM) || FREEINK_DEVICE_METALIO_EINK4_PLUS
  bool networkDetached_ = false;
  bool radioOwned_ = false;
  void completeSuspendedNetwork();
  uint32_t outOffset_ = 0;
  std::unique_ptr<uint8_t[]> detachedBody_, detachedResponse_;
  uint32_t detachedResponseSize_ = 0;
#endif
};

#endif  // CROSSPOINT_DESSEN_APPS
