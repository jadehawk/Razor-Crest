#include "MetalioWifiDiagnostics.h"

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <Logging.h>
#include <HalMemory.h>
#include <atomic>
#include <MetalioEInk4PlusBoard.h>
#include <WiFi.h>
#include <esp_event.h>
#include <esp_wifi.h>

#include "activities/settings/AudiobookSession.h"

namespace {
// A real NO_MEM can leave the vendor driver partially initialized. Never call
// its initializer again in this boot; a full reboot is the safe recovery.
std::atomic<bool> initFault{false};
std::atomic<bool> initialized{false};
#if defined(ENABLE_SERIAL_LOG) && LOG_LEVEL >= 1
void driverEvent(void*, esp_event_base_t base, int32_t event, void* data) {
  if (base == WIFI_EVENT) {
    switch (event) {
      case WIFI_EVENT_STA_START: LOG_INF("WIFID", "IDF STA_START"); break;
      case WIFI_EVENT_STA_STOP: LOG_INF("WIFID", "IDF STA_STOP"); break;
      case WIFI_EVENT_SCAN_DONE: LOG_INF("WIFID", "IDF SCAN_DONE"); break;
      case WIFI_EVENT_STA_CONNECTED: {
        const auto* info = static_cast<const wifi_event_sta_connected_t*>(data);
        // Association and authentication have completed; DHCP may still be pending.
        if (info) LOG_INF("WIFID", "IDF STA_CONNECTED channel=%u auth=%d",
                          static_cast<unsigned>(info->channel), static_cast<int>(info->authmode));
        else LOG_INF("WIFID", "IDF STA_CONNECTED");
        break;
      }
      case WIFI_EVENT_STA_DISCONNECTED: {
        const auto* info = static_cast<const wifi_event_sta_disconnected_t*>(data);
        if (info) LOG_INF("WIFID", "IDF STA_DISCONNECTED reason=%u", static_cast<unsigned>(info->reason));
        else LOG_INF("WIFID", "IDF STA_DISCONNECTED");
        break;
      }
      default: LOG_INF("WIFID", "IDF Wi-Fi event id=%ld", static_cast<long>(event)); break;
    }
  } else if (base == IP_EVENT) {
    if (event == IP_EVENT_STA_GOT_IP) LOG_INF("WIFID", "IDF STA_GOT_IP");
    else if (event == IP_EVENT_STA_LOST_IP) LOG_INF("WIFID", "IDF STA_LOST_IP");
  }
}

void installEvents() {
  // Arduino normally creates the default event loop before starting Wi-Fi.
  // Do not create or reset the loop here. Retry registration on a later start
  // if the loop does not yet exist. Registered handlers live for this boot.
  static std::mutex mutex;
  static esp_event_handler_instance_t wifiHandler = nullptr;
  static esp_event_handler_instance_t ipHandler = nullptr;
  std::lock_guard<std::mutex> lock(mutex);
  if (!wifiHandler) {
    const auto result = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                            driverEvent, nullptr, &wifiHandler);
    LOG_INF("WIFID", "Register Wi-Fi events: %s (%d)", esp_err_to_name(result), static_cast<int>(result));
  }
  if (!ipHandler) {
    const auto result = esp_event_handler_instance_register(IP_EVENT, ESP_EVENT_ANY_ID,
                                                            driverEvent, nullptr, &ipHandler);
    LOG_INF("WIFID", "Register IP events: %s (%d)", esp_err_to_name(result), static_cast<int>(result));
  }
}
#endif

esp_err_t traceResult(const char* api, esp_err_t result) {
#if defined(ENABLE_SERIAL_LOG) && LOG_LEVEL >= 1
  LOG_INF("WIFID", "%s -> %s (%d)", api, esp_err_to_name(result), static_cast<int>(result));
#else
  (void)api;
#endif
  return result;
}

bool includesStation(wifi_mode_t mode) {
  return mode == WIFI_MODE_STA || mode == WIFI_MODE_APSTA;
}

// The pre-release S31 driver can stop/start the station when its protocol
// changes. Do this in the caller's mode/start sequence, before a join, and
// never from an asynchronous event or when the bitmap is already correct.
void configureStationProtocol(wifi_mode_t mode) {
  if (!includesStation(mode)) return;
  constexpr uint8_t protocol = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N;
  uint8_t current = 0;
  const auto result = esp_wifi_get_protocol(WIFI_IF_STA, &current);
  if (result != ESP_OK || current != protocol) {
    traceResult("S31 pre-start esp_wifi_set_protocol", esp_wifi_set_protocol(WIFI_IF_STA, protocol));
  }
}

// The 15 dBm cap and disabled modem sleep are retained from the upstream
// reason-34 workaround. These calls run only after the driver has started;
// read back current settings to avoid redundant writes.
void configureStartedRadio(wifi_mode_t mode) {
  const auto cap = static_cast<int8_t>(BoardConfig::ACTIVE.wifiMaxTxPower);
  int8_t currentPower = 0;
  if (cap != 0 && (esp_wifi_get_max_tx_power(&currentPower) != ESP_OK || currentPower != cap)) {
    traceResult("S31 esp_wifi_set_max_tx_power", esp_wifi_set_max_tx_power(cap));
  }
  if (includesStation(mode)) {
    wifi_ps_type_t currentPs = WIFI_PS_NONE;
    if (esp_wifi_get_ps(&currentPs) != ESP_OK || currentPs != WIFI_PS_NONE) {
      traceResult("S31 esp_wifi_set_ps", esp_wifi_set_ps(WIFI_PS_NONE));
    }
  }
}
}  // namespace

bool MetalioWifiDiagnostics::canInitialize(unsigned reserve) {
  const auto heap = HalMemory::getInternalHeap();
  return !initFault.load() && heap.freeBytes >= MIN_INIT_FREE + reserve &&
         heap.largestBlockBytes >= MIN_INIT_BLOCK;
}

bool MetalioWifiDiagnostics::initializationNeedsRestart() { return initFault.load(); }
bool MetalioWifiDiagnostics::initializedThisBoot() { return initialized.load(); }

const char* MetalioWifiDiagnostics::initializationFailureMessage() {
  if (initializationNeedsRestart()) return "Restart device to recover Wi-Fi.";
  auto& audio = AudiobookSession::instance();
  if (audio.isPlaying() || audio.isRecovering() || audio.hasPendingResume())
    return "Pause audiobook playback to connect to Wi-Fi.";
  return "Not enough memory to start Wi-Fi.";
}

void MetalioWifiDiagnostics::snapshot(const char* stage) {
#if defined(ENABLE_SERIAL_LOG) && LOG_LEVEL >= 1
  wifi_mode_t mode = WIFI_MODE_NULL;
  uint8_t protocol = 0;
  wifi_ps_type_t ps = WIFI_PS_NONE;
  int8_t txPower = 0;
  wifi_ap_record_t ap{};
  const auto modeResult = esp_wifi_get_mode(&mode);
  const auto protocolResult = esp_wifi_get_protocol(WIFI_IF_STA, &protocol);
  const auto psResult = esp_wifi_get_ps(&ps);
  const auto txResult = esp_wifi_get_max_tx_power(&txPower);
  const auto apResult = esp_wifi_sta_get_ap_info(&ap);
  LOG_INF("WIFID", "%s status=%d mode=%d/%d protocol=0x%x/%d ps=%d/%d tx_qdbm=%d/%d ap_info_err=%d rssi=%d",
          stage, static_cast<int>(WiFi.status()), static_cast<int>(mode), static_cast<int>(modeResult),
          static_cast<unsigned>(protocol), static_cast<int>(protocolResult), static_cast<int>(ps),
          static_cast<int>(psResult), static_cast<int>(txPower), static_cast<int>(txResult),
          static_cast<int>(apResult), static_cast<int>(ap.rssi));
  auto& audio = AudiobookSession::instance();
  LOG_INF("WIFID", "Audio feature=%d book=%d playing=%d recovery=%d",
          audio.featureEnabled(), audio.hasBook(), audio.isPlaying(), audio.isRecovering());
  // Read only the SDK's protected cached latch, not the I2C bus. A busy panel
  // must not be delayed and no rail is changed by these diagnostics.
  namespace board = freeink::metalioplus;
  unsigned rail = 0, amp = 0, uncertain = 0;
  bool available = false;
  {
    std::unique_lock<std::mutex> lock(board::outputMutex(), std::try_to_lock);
    if (lock.owns_lock()) {
      const auto latch = board::outputLatch();
      rail = (latch & board::AUDIO_RAIL) != 0;
      amp = (latch & (1u << board::PIN_AMP_ENABLE)) != 0;
      uncertain = board::audioRailUncertain();
      available = true;
    }
  }
  if (available) LOG_INF("WIFID", "Cached audio rail=%u amp=%u uncertain=%u", rail, amp, uncertain);
  else LOG_INF("WIFID", "Cached audio rail: busy");
#else
  (void)stage;
#endif
}

// GNU ld wrappers preserve the Arduino/ESP-IDF call results and apply the
// S31 radio policy in sequence. They never issue an extra connection request.
extern "C" {
esp_err_t __real_esp_wifi_init(const wifi_init_config_t* config);
esp_err_t __real_esp_wifi_set_mode(wifi_mode_t mode);
esp_err_t __real_esp_wifi_start();
esp_err_t __real_esp_wifi_set_config(wifi_interface_t interface, wifi_config_t* config);
esp_err_t __real_esp_wifi_connect();

esp_err_t __wrap_esp_wifi_init(const wifi_init_config_t* config) {
  if (!MetalioWifiDiagnostics::canInitialize()) {
    const auto heap = HalMemory::getInternalHeap();
    LOG_ERR("WIFID", "S31 Wi-Fi init blocked: internal free=%u largest=%u previous_fault=%d",
            static_cast<unsigned>(heap.freeBytes), static_cast<unsigned>(heap.largestBlockBytes), initFault.load());
    (void)heap;
    return ESP_ERR_NO_MEM;
  }
  const auto result = traceResult("esp_wifi_init", __real_esp_wifi_init(config));
  if (result == ESP_ERR_NO_MEM) initFault.store(true);
  if (result == ESP_OK) initialized.store(true);
  return result;
}
esp_err_t __wrap_esp_wifi_set_mode(wifi_mode_t mode) {
  const auto result = traceResult("esp_wifi_set_mode", __real_esp_wifi_set_mode(mode));
  if (result == ESP_OK) configureStationProtocol(mode);
  return result;
}
esp_err_t __wrap_esp_wifi_start() {
#if defined(ENABLE_SERIAL_LOG) && LOG_LEVEL >= 1
  installEvents();
#endif
  wifi_mode_t mode = WIFI_MODE_NULL;
  // Recheck before start in case the core restored a different protocol while
  // configuring the radio. In normal operation the set-mode hook already set it.
  if (esp_wifi_get_mode(&mode) == ESP_OK) configureStationProtocol(mode);
  const auto result = traceResult("esp_wifi_start", __real_esp_wifi_start());
  if (result == ESP_OK && esp_wifi_get_mode(&mode) == ESP_OK) configureStartedRadio(mode);
  return result;
}
esp_err_t __wrap_esp_wifi_set_config(wifi_interface_t interface, wifi_config_t* config) {
  return traceResult("esp_wifi_set_config", __real_esp_wifi_set_config(interface, config));
}
esp_err_t __wrap_esp_wifi_connect() {
  // No protocol mutation here. If pre-start configuration was rejected,
  // report the mismatch rather than restarting the station during a join.
  wifi_mode_t mode = WIFI_MODE_NULL;
  if (esp_wifi_get_mode(&mode) == ESP_OK && includesStation(mode)) {
    uint8_t protocol = 0;
    const auto result = esp_wifi_get_protocol(WIFI_IF_STA, &protocol);
    if (result != ESP_OK || protocol != (WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N)) {
      LOG_ERR("WIFID", "S31 protocol not 11b/g/n before join: bitmap=0x%x err=%d",
              static_cast<unsigned>(protocol), static_cast<int>(result));
    }
    configureStartedRadio(mode);
  }
  return traceResult("esp_wifi_connect", __real_esp_wifi_connect());
}
}
#endif
