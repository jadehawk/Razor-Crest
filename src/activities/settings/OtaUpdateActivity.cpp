#include "OtaUpdateActivity.h"
#include "AudiobookSession.h"

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <WiFi.h>

#include "MappedInputManager.h"
#include "SilentRestart.h"
#include "activities/network/WifiSelectionActivity.h"
#include "components/TransferProgress.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/OtaUpdater.h"

namespace {
constexpr unsigned long kProgressRefreshMs = 2500;
constexpr unsigned long kInputPollMs = 25;

Rect cancelBounds(const GfxRenderer& renderer) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int width = renderer.getScreenWidth();
  const int height = renderer.getLineHeight(UI_10_FONT_ID) + 2 * metrics.verticalSpacing;
  return Rect{metrics.contentSidePadding, renderer.getScreenHeight() - height - 2 * metrics.verticalSpacing,
              width - 2 * metrics.contentSidePadding, height};
}
}  // namespace

void OtaUpdateActivity::onWifiSelectionComplete(const bool success) {
  if (!success) {
    LOG_ERR("OTA", "WiFi connection failed, exiting");
    finish();
    return;
  }

  LOG_DBG("OTA", "WiFi connected, checking for update");

  {
    RenderLock lock(*this);
    state = CHECKING_FOR_UPDATE;
  }
  requestUpdateAndWait();

  const auto res = updater.checkForUpdate(channel);
  // NO_UPDATE here means the release carries no firmware asset for this board
  // (expected until per-board assets are published) — not a failure.
  if (res == OtaUpdater::NO_UPDATE) {
    LOG_DBG("OTA", "No firmware asset for this board in latest release");
    {
      RenderLock lock(*this);
      state = NO_UPDATE;
    }
    return;
  }
  if (res != OtaUpdater::OK) {
    LOG_DBG("OTA", "Update check failed: %d", res);
    {
      RenderLock lock(*this);
      state = FAILED;
    }
    return;
  }

  if (!updater.isUpdateNewer()) {
    LOG_DBG("OTA", "No new update available");
    {
      RenderLock lock(*this);
      state = NO_UPDATE;
    }
    return;
  }

  {
    RenderLock lock(*this);
    state = WAITING_CONFIRMATION;
  }
  const char* options[] = {tr(STR_CANCEL), tr(STR_UPDATE)};
  // Default the selection to Update so the hardware Confirm button installs,
  // matching the pre-popup layout (Back = cancel, Confirm = update).
  const std::string newVersion = std::string(tr(STR_NEW_VERSION)) + updater.getLatestVersion();
  confirmPopup.showMessage(tr(STR_NEW_UPDATE), newVersion.c_str(), options, 2, 1, [this](const int idx) {
    if (idx == 1) {
      runUpdateInstall();
    } else {
      finish();
    }
  });
  confirmPopup.setMessageMaxLines(10);
  requestUpdate();
}

void OtaUpdateActivity::onEnter() {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  AudiobookSession::instance().release();
#endif
  Activity::onEnter();
  state = CHANNEL_SELECTION;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const char* options[] = {"Nightly", tr(STR_CANCEL)};
  confirmPopup.show(tr(STR_CHECK_UPDATES), options, 2, 0, [this](const int idx) {
    if (idx != 0) {
      finish();
      return;
    }
    channel = otaversion::Channel::Nightly;
    startWifiSelection();
  });
#else
  const char* options[] = {"Stable", "Nightly", tr(STR_CANCEL)};
  confirmPopup.show(tr(STR_CHECK_UPDATES), options, 3, 0, [this](const int idx) {
    if (idx == 2) {
      finish();
      return;
    }
    channel = idx == 1 ? otaversion::Channel::Nightly : otaversion::Channel::Stable;
    startWifiSelection();
  });
#endif
  requestUpdate();
}

void OtaUpdateActivity::startWifiSelection() {
  {
    RenderLock lock(*this);
    state = WIFI_SELECTION;
  }
  LOG_DBG("OTA", "Turning on WiFi for %s update check", channel == otaversion::Channel::Nightly ? "nightly" : "stable");
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  AudiobookSession::instance().prepareForNetwork();
#endif
  WiFi.mode(WIFI_STA);
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& result) { onWifiSelectionComplete(!result.isCancelled); });
}

void OtaUpdateActivity::onExit() {
  Activity::onExit();

  // Success path reboots via the SHUTTING_DOWN state's plain ESP.restart()
  // (loop() above) so the new firmware boots normally. Back-out paths land
  // here with wifi still active; silent-restart to free the LWIP/mbedTLS
  // fragmentation, same as the other wifi activities.
  if (WiFi.getMode() != WIFI_MODE_NULL) {
    WiFi.disconnect(false);
    delay(30);
    silentRestart();
  }
}

void OtaUpdateActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  const auto height = renderer.getLineHeight(UI_10_FONT_ID);
  const auto top = (pageHeight - height) / 2;
  const int barY = top + height + metrics.verticalSpacing;
  const bool a4 = BoardConfig::isEegoA4();
  const bool plus = BoardConfig::isMetalioEInk4Plus();
  if (plus && (state == SHUTTING_DOWN || state == CANCELLED)) {
    renderer.clearScreen();
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
    return;
  }
  const unsigned step = a4 ? 10 : 2;
  const bool hasProgress = state == UPDATE_IN_PROGRESS && lastUpdaterPercentage != UNINITIALIZED_PERCENTAGE;
  const bool progressOnly = hasProgress && !plus && !renderer.isGrayFrame();
  if (state == UPDATE_IN_PROGRESS) {
    const auto total = updater.getTotalSize();
    const auto processed = updater.getProcessedSize();
    const unsigned int percent = transferprogress::percent(processed, total);
    if (hasProgress && !plus && percent / step == lastUpdaterPercentage / step) return;
    lastUpdaterPercentage = percent;
  }

  if (progressOnly) {
    renderer.fillRect(0, barY, pageWidth, pageHeight - barY, false);
  } else {
    renderer.clearScreen();
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_UPDATE));
  }

  if (state == CHANNEL_SELECTION) {
    if (confirmPopup.processRender(renderer, mappedInput)) return;
  } else if (state == CHECKING_FOR_UPDATE) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_CHECKING_UPDATE));
  } else if (state == WAITING_CONFIRMATION) {
    // Version info sits in the upper part of the screen so the centered
    // Cancel/Update popup doesn't cover it (same layout as ConfirmationActivity).
    const int infoTop = pageHeight / 6;
    const int lineStep = height + metrics.verticalSpacing;
    const char* channelLabel = channel == otaversion::Channel::Nightly ? "Release: Nightly" : "Release: Stable";
    renderer.drawText(UI_10_FONT_ID, metrics.contentSidePadding, infoTop, channelLabel);
    renderer.drawText(UI_10_FONT_ID, metrics.contentSidePadding, infoTop + lineStep,
                      (std::string(tr(STR_CURRENT_VERSION)) + CROSSPOINT_VERSION).c_str());
    if (otaversion::isSwitchingToStable(CROSSPOINT_VERSION, channel)) {
      renderer.drawText(UI_10_FONT_ID, metrics.contentSidePadding, infoTop + 2 * lineStep,
                        "Stable may be older than Nightly.");
    }

    if (confirmPopup.processRender(renderer, mappedInput)) return;
  } else if (state == UPDATE_IN_PROGRESS) {
    if (!progressOnly) renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_DOWNLOADING));

    int y = barY;
    GUI.drawProgressBar(
        renderer,
        Rect{metrics.contentSidePadding, y, pageWidth - metrics.contentSidePadding * 2, transferprogress::kBarHeight},
        lastUpdaterPercentage, 100);

    y += transferprogress::kBarHeight + metrics.verticalSpacing;
    // Percent label is drawn by BaseTheme::drawProgressBar; this slot is left intentionally empty
    // so the bytes line below stays at the same Y it was at when the activity drew its own percent.
    y += height + metrics.verticalSpacing;
    renderer.drawCenteredText(
        UI_10_FONT_ID, y, transferprogress::formatTransfer(updater.getProcessedSize(), updater.getTotalSize()).c_str());
    if (mappedInput.hasTouch()) {
      const Rect button = cancelBounds(renderer);
      renderer.drawRoundedRect(button.x, button.y, button.width, button.height, 1, metrics.controlRadius, true);
      UITheme::drawCenteredWrappedText(renderer, button, UI_10_FONT_ID, tr(STR_CANCEL), 1, true,
                                       EpdFontFamily::REGULAR, UITheme::TextVerticalAlignment::CENTER);
    } else {
      const auto labels = mappedInput.mapLabels(tr(STR_CANCEL), "", "", "");
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    }
    if (progressOnly) {
      renderer.displayWindow(0, barY, pageWidth, pageHeight - barY);
      return;
    }
  } else if (state == FINALIZING) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_UPDATING));
  } else if (state == NO_UPDATE) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_NO_UPDATE), true, EpdFontFamily::BOLD);
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else if (state == FAILED) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_UPDATE_FAILED), true, EpdFontFamily::BOLD);
    if (failedDetail != nullptr) {
      renderer.drawCenteredText(UI_10_FONT_ID, top + height + metrics.verticalSpacing, failedDetail);
    }
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  } else if (state == FINISHED) {
    renderer.drawCenteredText(UI_10_FONT_ID, top, tr(STR_UPDATE_COMPLETE), true, EpdFontFamily::BOLD);
    const int hintY = top + height + metrics.verticalSpacing;
    const Rect hintBounds{metrics.contentSidePadding, hintY, pageWidth - metrics.contentSidePadding * 2,
                          pageHeight - hintY};
    UITheme::drawCenteredWrappedText(renderer, hintBounds, UI_10_FONT_ID, tr(STR_POWER_ON_HINT), 3, true,
                                     EpdFontFamily::REGULAR, UITheme::TextVerticalAlignment::TOP);
  }

  // Clean the previous progress image on Plus and on A4 after an advancing bar.
  const bool clean = (plus && (state == FINISHED || state == FAILED)) ||
                     (a4 && (state == FINISHED || state == FAILED) && lastUpdaterPercentage >= step &&
                      lastUpdaterPercentage <= 100);
  if (clean) lastUpdaterPercentage = UNINITIALIZED_PERCENTAGE;
  renderer.displayBuffer(clean ? HalDisplay::FULL_REFRESH : HalDisplay::FAST_REFRESH);
}

void OtaUpdateActivity::runUpdateInstall() {
  LOG_DBG("OTA", "New update available, starting download...");
  {
    RenderLock lock(*this);
    lastUpdaterPercentage = UNINITIALIZED_PERCENTAGE;
    state = UPDATE_IN_PROGRESS;
  }
  mappedInput.discardBufferedTouch();
  lastInputPollMs = millis() - kInputPollMs;
  requestUpdateAndWait();
  lastProgressRefreshMs = millis();
  const auto res = updater.installUpdate(
      [](void* ctx) { static_cast<OtaUpdateActivity*>(ctx)->updateProgress(); }, this,
      [](void* ctx) { return static_cast<OtaUpdateActivity*>(ctx)->pollCancel(); },
      [](void* ctx) { static_cast<OtaUpdateActivity*>(ctx)->beginFinalizing(); });

  if (res == OtaUpdater::CANCELLED) {
    if (BoardConfig::isMetalioEInk4Plus()) {
      {
        RenderLock lock(*this);
        state = CANCELLED;
      }
      requestUpdateAndWait();
    }
    finish();
    return;
  }
  if (res != OtaUpdater::OK) {
    LOG_DBG("OTA", "Update failed: %d", res);
    {
      RenderLock lock(*this);
      failedDetail = res == OtaUpdater::WRONG_DEVICE_ERROR ? tr(STR_FIRMWARE_WRONG_DEVICE) : nullptr;
      state = FAILED;
    }
    requestUpdate();
    return;
  }

  {
    RenderLock lock(*this);
    state = FINISHED;
  }
  requestUpdateAndWait();
  // Hold the completion screen briefly so the user sees it, then restart.
  delay(3000);
  {
    RenderLock lock(*this);
    state = SHUTTING_DOWN;
  }
  // Leave a clean panel before reboot rather than retaining the update page.
  if (BoardConfig::isMetalioEInk4Plus()) requestUpdateAndWait();
}

bool OtaUpdateActivity::pollCancel() {
  const auto now = millis();
  if (now - lastInputPollMs < kInputPollMs) return false;
  lastInputPollMs = now;
  mappedInput.update(true);
  if (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
      mappedInput.isPressed(MappedInputManager::Button::Back) || mappedInput.wasHomeGesture()) {
    return true;
  }

  int x = 0;
  int y = 0;
  if (!mappedInput.wasScreenTapped(x, y)) return false;
  const Rect button = cancelBounds(renderer);
  return x >= button.x && x < button.x + button.width && y >= button.y && y < button.y + button.height;
}

void OtaUpdateActivity::updateProgress() {
  if (BoardConfig::isMetalioEInk4Plus()) {
    // Flash writes stall the display stream on S31. Wait for the actual render
    // to finish on the other core before the next OTA chunk can be written.
    if (millis() - lastProgressRefreshMs < kProgressRefreshMs) return;
    requestUpdateAndWait();
    lastProgressRefreshMs = millis();
  } else {
    // The normal deferred render path will not run while installUpdate blocks.
    requestUpdate(true);
  }
}

void OtaUpdateActivity::beginFinalizing() {
  {
    RenderLock lock(*this);
    state = FINALIZING;
  }
  // Remove Cancel before verification/activation starts; no input is processed
  // once the inactive image starts final verification.
  requestUpdateAndWait();
}

void OtaUpdateActivity::loop() {
  if (state == CHANNEL_SELECTION || state == WAITING_CONFIRMATION) {
    if (confirmPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return;
    // Popup dismissed without a selection (Back button or tap outside): cancel.
    finish();
    return;
  }

  if (state == FAILED) {
    int x = 0;
    int y = 0;
    if (mappedInput.wasPressed(MappedInputManager::Button::Back) || mappedInput.wasScreenTapped(x, y)) {
      finish();
    }
    return;
  }

  if (state == NO_UPDATE) {
    int x = 0;
    int y = 0;
    if (mappedInput.wasPressed(MappedInputManager::Button::Back) || mappedInput.wasScreenTapped(x, y)) {
      finish();
    }
    return;
  }

  if (state == SHUTTING_DOWN) {
    ESP.restart();
  }
}
