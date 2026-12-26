#include "HalPowerManager.h"

#include <BoardConfig.h>
#include <HalFrontlight.h>
#include <Logging.h>
#include <PowerManager.h>
#include <WiFi.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <soc/soc_caps.h>

#include <cassert>

#include "HalGPIO.h"

#if FREEINK_DEVICE_PICCO
#include <driver/gpio.h>
#endif

#if FREEINK_DEVICE_PAPERMONO
#include <M5Pm1.h>

#include "PaperMonoTimer.h"
#endif

#if FREEINK_DEVICE_PAPERS3
#include <BoardPaperS3.h>
#endif

HalPowerManager powerManager;  // Singleton instance

// GPIO13 controls the X4 battery latch and the X3 SD power rail on the C3
// Xteink boards. Other boards use it for unrelated signals, including the
// X4 Pro display chip select.
static constexpr gpio_num_t XTEINK_C3_GPIO13 = GPIO_NUM_13;

void HalPowerManager::begin() {
  if (BoardConfig::ACTIVE.batteryAdc >= 0) {
    pinMode(BoardConfig::ACTIVE.batteryAdc, INPUT);
  }
  // Board charger setup (Picco SGM41562: stock charge voltage and limits); a
  // no-op on boards without a configurable charger.
  if (BatteryMonitor::configureCharger()) LOG_INF("PWR", "Charger configured");
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  // EPDiy's two line producers keep the S31 LCD stream fed only at 320 MHz.
  // Rendering holds a Lock, so every draw runs at normalFreq.
  setCpuFrequencyMhz(320);
#endif
  normalFreq = getCpuFrequencyMhz();
  modeMutex = xSemaphoreCreateMutex();
  assert(modeMutex != nullptr);
}

void HalPowerManager::setPowerSaving(bool enabled) {
  if (normalFreq <= 0) {
    return;  // invalid state
  }

  auto wifiMode = WiFi.getMode();
  if (wifiMode != WIFI_MODE_NULL) {
    // Wifi is active, force disabling power saving
    enabled = false;
  }

  // Held across the check and the switch: a Lock taken in between would find full speed, do
  // nothing, and then run at LOW_POWER_FREQ until the next key press.
  xSemaphoreTake(modeMutex, portMAX_DELAY);
  const LockMode mode = currentLockMode;

  if (mode == None && enabled && !isLowPower) {
    LOG_DBG("PWR", "Going to low-power mode");
    if (!setCpuFrequencyMhz(LOW_POWER_FREQ)) {
      LOG_DBG("PWR", "Failed to set CPU frequency = %d MHz", LOW_POWER_FREQ);
      xSemaphoreGive(modeMutex);
      return;
    }
    isLowPower = true;

  } else if ((!enabled || mode != None) && isLowPower) {
    LOG_DBG("PWR", "Restoring normal CPU frequency");
    if (!setCpuFrequencyMhz(normalFreq)) {
      LOG_DBG("PWR", "Failed to set CPU frequency = %d MHz", normalFreq);
      xSemaphoreGive(modeMutex);
      return;
    }
    isLowPower = false;
  }

  // Otherwise, no change needed
  xSemaphoreGive(modeMutex);
}

#if FREEINK_DEVICE_METALIO_EINK4_PLUS
void HalPowerManager::sleepOnExpanderKey() const {
  // A sleep with no valid wake source could only end with a reset.
  if (esp_sleep_is_valid_wakeup_gpio(freeink::metalioplus::EXPANDER_INT_GPIO) &&
      freeink::metalioplus::prepareKeyWake()) {
    // armWakeOnPins keeps the RTC domain's pull-up on GPIO2 through the sleep
    // (the board also has an external one).
    freeink::PowerManager::armWakeOnPins(1ULL << freeink::metalioplus::EXPANDER_INT_GPIO, true);
    freeink::PowerManager::deepSleep();
  }
  setCpuFrequencyMhz(LOW_POWER_FREQ);
  freeink::metalioplus::waitForPowerKeyThenRestart();
}
#endif

void HalPowerManager::startDeepSleep(HalGPIO& gpio, uint64_t timerWakeUs, bool fromTimerWake) const {
  if (fromTimerWake && gpio.powerWakeRequest() != HalGPIO::PowerWakeRequest::None) return;
#if !FREEINK_DEVICE_PAPERMONO
  const auto clearTimer = [] {
    const auto disabled = esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
    if (disabled != ESP_OK && disabled != ESP_ERR_INVALID_STATE) {
      LOG_ERR("PWR", "Timer wake disable failed: %d; restarting", static_cast<int>(disabled));
      esp_restart();
    }
  };
  [[maybe_unused]] bool timerWakeArmed = false;
  if (timerWakeUs > 0) {
    const auto result = esp_sleep_enable_timer_wakeup(timerWakeUs);
    if (result == ESP_OK) {
      timerWakeArmed = true;
    } else {
      LOG_ERR("PWR", "Timer wake arming failed: %d", static_cast<int>(result));
      clearTimer();
    }
  } else {
    clearTimer();
  }
#endif
  // Turn the frontlight off before GPIO isolation and park its PWM outputs at
  // the LED's inactive level. A floating PWM pad can flash the light as sleep
  // begins and can leave a boost-gated LED biased through deep sleep.
  Frontlight.setOn(false);
  Frontlight.prepareForDeepSleep();
#if FREEINK_DEVICE_EEGO_A4 || FREEINK_DEVICE_PICCO || FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_METALIO_EINK4_PLUS
  // The frontlight driver and touch share I2C; the light is already off before
  // touch releases the bus. On Picco this also puts the TMA525C to sleep.
  gpio.prepareForDeepSleep();
#endif
#ifdef ENABLE_SERIAL_LOG
  // Tear down HWCDC so the host sees a clean disconnect and the peripheral
  // doesn't hold power domains that interfere with USB-powered GPIO wake.
  // logSerial is the raw HWCDC reference; Serial is the MySerialImpl proxy
  // (which doesn't expose end()).
  logSerial.end();
#endif

#if !SOC_PM_SUPPORT_EXT1_WAKEUP
  if (gpio.isXteinkDevice()) {
    // GPIO13 is the X4 battery latch but the X3 SD-rail switch. A successfully
    // armed timer keeps the C3 X4 powered through deep sleep. X3 is driven LOW
    // here for the normal rail-shutdown path, then reasserted after the generic
    // rail teardown below only when its timer wake was successfully armed.
    const bool keepX4PoweredForTimer = timerWakeArmed && BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX4;
    // LOW releases the X4 battery latch; on X3 it powers the SD rail down.
    // Release any surviving pad hold first: hold_en survives deep sleep via
    // the SDK's deepSleep() (esp_sleep_config_gpio_isolate +
    // gpio_deep_sleep_hold_en), and a held pad silently ignores the drive.
    gpio_hold_dis(XTEINK_C3_GPIO13);
    gpio_set_direction(XTEINK_C3_GPIO13, GPIO_MODE_OUTPUT);
    gpio_set_level(XTEINK_C3_GPIO13, keepX4PoweredForTimer ? HIGH : LOW);
    gpio_hold_en(XTEINK_C3_GPIO13);
  }
#endif

  // Hold every configured power-latch pin HIGH through deep sleep. These are
  // keep-alive enables (the X4 Pro's master peripheral rail on GPIO1, the
  // Sticky's PWR_HOLD/PWR_LOCK): deepSleep() isolates all pads
  // (esp_sleep_config_gpio_isolate), so a latch without an armed hold loses its
  // output driver and floats — on the X4 Pro the latch drops as soon as
  // external power leaves (serial/pogo adapter unplugged), and the next power-
  // button press cold-boots instead of fast-waking. holdPowerRails() asserted
  // the latches at boot but arms no sleep hold; arm it here instead. Skips
  // XTEINK_C3_GPIO13: it IS power.latch0 on the C3 Xteink boards, where the
  // block above drives it LOW on purpose (battery power-off).
  for (const int8_t pin : {BoardConfig::ACTIVE.power.latch0, BoardConfig::ACTIVE.power.latch1}) {
    if (pin < 0 || static_cast<gpio_num_t>(pin) == XTEINK_C3_GPIO13) continue;
    const auto g = static_cast<gpio_num_t>(pin);
    // Release any surviving pad hold first: a held pad silently ignores the
    // drive below (same trap as the GPIO13 block above).
    gpio_hold_dis(g);
    pinMode(pin, OUTPUT);
    digitalWrite(pin, HIGH);
    gpio_hold_en(g);
  }

  // Cut the gated peripheral rails (touch/SD/EPD on boards like the Sticky) and
  // hold the enables off through deep sleep — otherwise the GT911 and SD card
  // stay powered all through "off" and drain the battery. No-op on boards with
  // no switched rails (X4/X3). Trade-off: no touch-to-wake; wake is the power
  // button. Must run after display.deepSleep() so the panel controller gets its
  // deep-sleep command while its rail is still up (enterDeepSleep() in main.cpp
  // guarantees that ordering).
  freeink::PowerManager::powerDownRailsForSleep();

#if !SOC_PM_SUPPORT_EXT1_WAKEUP
  if (timerWakeArmed && (BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3 ||
                         BoardConfig::ACTIVE.board == BoardConfig::Board::XteinkX3Uc8279)) {
    // X3's normal sleep path turns its GPIO13 SD rail off. Real-hardware timer
    // testing shows battery-powered timer maintenance cannot complete while that
    // rail remains held LOW, so reassert it only after a timer was armed.
    gpio_hold_dis(XTEINK_C3_GPIO13);
    gpio_set_direction(XTEINK_C3_GPIO13, GPIO_MODE_OUTPUT);
    gpio_set_level(XTEINK_C3_GPIO13, HIGH);
    gpio_hold_en(XTEINK_C3_GPIO13);
  }
#endif

#if FREEINK_DEVICE_PAPERMONO
  if (!papermonotimer::arm(timerWakeUs)) {
    LOG_ERR("PWR", "RTC arming failed; requesting button-only sleep");
    if (!papermonotimer::cancel()) {
      LOG_ERR("PWR", "RTC state unknown; restarting without shutdown");
      esp_restart();
      return;
    }
  }
  if (fromTimerWake && gpio.powerWakeRequest() != HalGPIO::PowerWakeRequest::None) {
    if (!papermonotimer::cancel()) LOG_ERR("PWR", "RTC cleanup failed during Power handoff");
    return;
  }
  bool (*shouldAbort)(void*) = nullptr;
  if (fromTimerWake) {
    shouldAbort = [](void* context) {
      return static_cast<HalGPIO*>(context)->powerWakeRequest() != HalGPIO::PowerWakeRequest::None;
    };
  }
  if (freeink::m5pm1::requestShutdown(shouldAbort, &gpio)) delay(1000);
  if (!papermonotimer::cancel()) LOG_ERR("PWR", "RTC cleanup failed after returned shutdown");
  if (fromTimerWake && gpio.powerWakeRequest() != HalGPIO::PowerWakeRequest::None) return;
  // ESP-only sleep has no PaperMono Power-button wake source.
  LOG_ERR("PWR", "PMIC shutdown returned; restarting to restore the reader");
  esp_restart();
  return;
#endif
#if FREEINK_DEVICE_PAPERS3
  // Its only button feeds the PMS150G power latch rather than an ESP GPIO, so
  // deep sleep would have no wake source. Release the latch; a button click
  // then cold-boots it. On USB power the rail may stay up, so fall through.
  BoardPaperS3::powerOff();
  delay(1000);  // allow the latch time to drop power
#endif
#if FREEINK_DEVICE_LILYGO
  // The PWR button feeds the charger's /QON rather than an ESP GPIO. On battery,
  // ship mode cuts power so that button cold-boots the device. Skipped on USB:
  // the rail would stay up anyway and an open BATFET stops the charge.
  if (!gpio.isUsbConnected() && BatteryMonitor::enterShipMode()) {
    delay(500);  // allow the charger time to drop power
  }
#endif
#if FREEINK_DEVICE_METALIO_EINK4
  // Deep sleep leaves the board, 4G modem and audio module powered, so cut
  // power instead; the button cold-boots it. Returns only on USB power.
  freeink::metalio::powerOff();
#endif
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  // The power-switch chip cuts power and the power key cold-boots the board;
  // it cuts power with USB connected too. Still running means it did not
  // respond: try once more, then fall back to a key-wake deep sleep. The light
  // goes off first because that fallback can end up staying awake.
  Frontlight.setOn(false);
  freeink::metalioplus::powerOff();
  freeink::metalioplus::powerOff();
  sleepOnExpanderKey();
#endif

  if (fromTimerWake) {
    if (gpio.powerWakeRequest() != HalGPIO::PowerWakeRequest::None) return;
    // A press arriving during teardown must wake the reader, not be consumed.
    freeink::PowerManager::armPowerButtonWakeup();
    if (gpio.powerWakeRequest() != HalGPIO::PowerWakeRequest::None) return;
    freeink::PowerManager::deepSleep();
    return;
  }

  // Wait for Power release in normal sleep, avoiding immediate re-wake.
  freeink::PowerManager::deepSleepUntilPowerButton();
}

#if FREEINK_DEVICE_PICCO
// ponytail: 30 s poll; the SGM41562 status is I2C-only, so USB unplug and
// charge progress are only seen when the timer fires.
static constexpr uint64_t USB_HOLD_POLL_US = 30ULL * 1000 * 1000;

bool HalPowerManager::holdWhileUsbPowered(HalGPIO& gpio, void (*onStatus)(bool charging, uint16_t percent)) const {
  if (!gpio.isUsbConnected()) return false;
  LOG_DBG("PWR", "USB power present, holding in light sleep");
  const auto powerPin = static_cast<gpio_num_t>(BoardConfig::ACTIVE.input.power);
  // The press that requested sleep may still be down; it must not end the hold.
  while (digitalRead(powerPin) == LOW) delay(10);  // Picco power button is active-low
  const BatteryMonitor battery;
  int lastCharging = -1;
  int lastPercent = -1;
  while (gpio.isUsbConnected()) {
    const bool charging = battery.isCharging();
    const uint16_t percent = getBatteryPercentage();
    if (static_cast<int>(charging) != lastCharging || percent != lastPercent) {
      lastCharging = charging;
      lastPercent = percent;
      onStatus(charging, percent);
    }
    esp_sleep_enable_timer_wakeup(USB_HOLD_POLL_US);
    gpio_wakeup_enable(powerPin, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    esp_light_sleep_start();
    gpio_wakeup_disable(powerPin);
    // gpio_wakeup_disable() keeps the LOW_LEVEL type, and a later pinMode() would
    // enable it as an interrupt that storms while the button is held.
    gpio_set_intr_type(powerPin, GPIO_INTR_DISABLE);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    if (digitalRead(powerPin) == LOW) return true;
  }
  return false;
}
#endif

bool HalPowerManager::readBatteryPercentage(uint16_t& percent) const {
  static const BatteryMonitor battery;
  return battery.readPercentageChecked(percent);
}

uint16_t HalPowerManager::getBatteryPercentage() const {
  static const BatteryMonitor battery;
  if (BoardConfig::ACTIVE.batteryGauge.gaugeAddr != 0) {
    const unsigned long now = millis();
    if (_batteryLastPollMs != 0 && (now - _batteryLastPollMs) < BATTERY_POLL_MS) {
      return _batteryCachedPercent;
    }

    _batteryLastPollMs = now;
    uint16_t percent = 0;
    if (!battery.readPercentageChecked(percent)) {
      return _batteryCachedPercent;
    }
    _batteryCachedPercent = percent;
    return _batteryCachedPercent;
  }

  // Charge current lifts the terminal voltage, so readings taken while
  // charging and on battery must not be averaged together.
  const bool charging = battery.isCharging();
  if (charging != _batteryWasCharging) {
    _batteryWasCharging = charging;
    _batteryCachedPercent = 0;
  }

#if FREEINK_DEVICE_PAPERS3
  // Bench readings while charging sat 110 to 200 mV above the rest voltage.
  constexpr uint16_t CHARGE_LIFT_MV = 120;
  const uint16_t millivolts = battery.readMillivolts();
  const uint16_t sample = BatteryMonitor::percentageFromMillivolts(
      charging && millivolts > CHARGE_LIFT_MV ? millivolts - CHARGE_LIFT_MV : millivolts);
#else
  const uint16_t sample = battery.readPercentage();
#endif

  // smooth the battery %.
  if (_batteryCachedPercent == 0) {
    _batteryCachedPercent = 10 * sample;
  } else {
    _batteryCachedPercent = (_batteryCachedPercent * 9 + sample * 10) / 10;
  }
  return _batteryCachedPercent / 10;
}

HalPowerManager::Lock::Lock() {
  xSemaphoreTake(powerManager.modeMutex, portMAX_DELAY);
  // Current limitation: only one lock at a time
  if (powerManager.currentLockMode != None) {
    LOG_ERR("PWR", "Lock already held, ignore");
    valid = false;
  } else {
    powerManager.currentLockMode = NormalSpeed;
    valid = true;
  }
  xSemaphoreGive(powerManager.modeMutex);
  if (valid) {
    // Immediately restore normal CPU frequency if currently in low-power mode
    powerManager.setPowerSaving(false);
  }
}

HalPowerManager::Lock::~Lock() {
  xSemaphoreTake(powerManager.modeMutex, portMAX_DELAY);
  if (valid) {
    powerManager.currentLockMode = None;
  }
  xSemaphoreGive(powerManager.modeMutex);
}
