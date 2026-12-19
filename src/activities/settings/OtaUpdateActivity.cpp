#include "OtaUpdateActivity.h"

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <WiFi.h>

#include <algorithm>
#include <cstring>

#include "AudiobookSession.h"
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
      state = NO_COMPATIBLE;
    }
    return;
  }
  if (res != OtaUpdater::OK) {
    LOG_DBG("OTA", "Update check failed: %d", res);
    {
      RenderLock lock(*this);
      state = res == OtaUpdater::PARTITION_LAYOUT_ERROR ? USB_REQUIRED : CHECK_FAILED;
      if (res == OtaUpdater::HTTP_ERROR) failedDetail = tr(STR_OTA_NETWORK_HINT);
      if (res == OtaUpdater::JSON_PARSE_ERROR) failedDetail = tr(STR_OTA_RESPONSE_HINT);
      if (res == OtaUpdater::OOM_ERROR) failedDetail = tr(STR_OTA_MEMORY_HINT);
    }
    return;
  }

  if (!updater.isUpdateNewer()) {
    LOG_DBG("OTA", "No new update available");
    {
      RenderLock lock(*this);
      switch (otaversion::currentStatus(updater.getLatestVersion().c_str(), CROSSPOINT_VERSION, channel)) {
        case otaversion::CurrentStatus::Same:
          state = UP_TO_DATE;
          break;
        case otaversion::CurrentStatus::InstalledNewer:
          state = INSTALLED_NEWER;
          break;
        default:
          state = NO_UPDATE;
          break;
      }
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
  const char* versionLabel = tr(STR_NEW_VERSION);
  const char* version = otaversion::displayVersion(updater.getLatestVersion().c_str());
  const char* date = updater.getPublishedDate();
  const char* dateLabel = tr(STR_OTA_RELEASE_DATE);
  std::string newVersion;
  newVersion.reserve(strlen(versionLabel) + strlen(version) + (date[0] ? strlen(dateLabel) + strlen(date) + 2 : 0));
  newVersion += versionLabel;
  newVersion += version;
  if (date[0]) {
    newVersion += '\n';
    newVersion += dateLabel;
    newVersion += '\n';
    newVersion += date;
  }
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
  failedDetail = nullptr;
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

bool OtaUpdateActivity::isCheckResult() const {
  return state == NO_UPDATE || state == UP_TO_DATE || state == INSTALLED_NEWER || state == NO_COMPATIBLE ||
         state == CHECK_FAILED || state == USB_REQUIRED;
}

void OtaUpdateActivity::renderCheckResult() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int width = renderer.getScreenWidth() - 2 * metrics.contentSidePadding;
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);
  if (lineHeight <= 0 || width <= 0) return;
  const char* heading = tr(STR_NO_UPDATE);
  const char* detail = nullptr;
  switch (state) {
    case UP_TO_DATE:
      heading = tr(STR_OTA_UP_TO_DATE);
      break;
    case INSTALLED_NEWER:
      heading = tr(STR_OTA_INSTALLED_NEWER);
      break;
    case NO_COMPATIBLE:
      heading = tr(STR_OTA_NO_COMPATIBLE);
      detail = tr(STR_OTA_NO_COMPATIBLE_HINT);
      break;
    case CHECK_FAILED:
      heading = tr(STR_OTA_CHECK_FAILED);
      detail = failedDetail;
      break;
    case USB_REQUIRED:
      heading = tr(STR_OTA_USB_REQUIRED);
      detail = tr(STR_OTA_USB_HINT);
      break;
    default:
      break;
  }

  // Small, borrowed text pointers only. Wrap just the lines that need it;
  // avoid a second framebuffer, retained layout tree or formatted strings.
  struct Line {
    const char* text;
    bool bold;
    bool gapBefore;
  };
  const bool haveRelease = !updater.getLatestVersion().empty();
  const Line lines[] = {
      {heading, true, false},
      {channel == otaversion::Channel::Nightly ? tr(STR_OTA_CHANNEL_NIGHTLY) : tr(STR_OTA_CHANNEL_STABLE), false,
       false},
      {tr(STR_OTA_INSTALLED_VERSION), false, true},
      {CROSSPOINT_VERSION, true, false},
      {haveRelease ? tr(STR_OTA_LATEST_VERSION) : nullptr, false, true},
      {haveRelease ? otaversion::displayVersion(updater.getLatestVersion().c_str()) : nullptr, true, false},
      {haveRelease && updater.getPublishedDate()[0] ? tr(STR_OTA_RELEASE_DATE) : nullptr, false, true},
      {updater.getPublishedDate(), false, false},
      {detail, false, true},
  };
  const auto styleFor = [](bool bold) { return bold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR; };
  const auto rowsFor = [&](const Line& line) {
    if (!line.text || !line.text[0]) return 0;
    return renderer.getTextWidth(UI_10_FONT_ID, line.text, styleFor(line.bold)) > width ? 2 : 1;
  };
  int rows = 0;
  int gaps = 0;
  for (const auto& line : lines) {
    const int count = rowsFor(line);
    if (count) {
      rows += count;
      if (line.gapBefore) ++gaps;
    }
  }
  const int start = metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  const bool touch = mappedInput.hasTouch();
  const Rect backButton = cancelBounds(renderer);
  const int end = (touch ? backButton.y : renderer.getScreenHeight() - metrics.buttonHintsHeight) -
                  metrics.verticalSpacing;
  const int available = std::max(0, end - start);
  const int gap =
      gaps ? std::clamp((available - rows * lineHeight) / gaps, 0, static_cast<int>(metrics.verticalSpacing)) : 0;
  int y = start + std::max(0, (available - rows * lineHeight - gaps * gap) / 2);
  for (const auto& line : lines) {
    const int count = rowsFor(line);
    if (!count) continue;
    if (line.gapBefore) {
      if (gap >= 6) renderer.drawLine(metrics.contentSidePadding, y + gap / 2,
                                      metrics.contentSidePadding + width - 1, y + gap / 2);
      y += gap;
    }
    const int height = std::min(count * lineHeight, end - y);
    if (height < lineHeight) break;
    UITheme::drawCenteredWrappedText(renderer, Rect{metrics.contentSidePadding, y, width, height}, UI_10_FONT_ID,
                                     line.text, count, true, styleFor(line.bold));
    y += height;
  }
  if (touch) {
    renderer.drawRoundedRect(backButton.x, backButton.y, backButton.width, backButton.height, 1, metrics.controlRadius,
                             true);
    UITheme::drawCenteredWrappedText(renderer, backButton, UI_10_FONT_ID, tr(STR_BACK), 1);
  } else {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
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
  } else if (isCheckResult()) {
    renderCheckResult();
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

  if (isCheckResult()) {
    if (mappedInput.wasPressed(MappedInputManager::Button::Back) || mappedInput.wasHomeGesture()) {
      finish();
      return;
    }
    int x = 0;
    int y = 0;
    if (mappedInput.wasScreenTapped(x, y)) {
      const Rect button = cancelBounds(renderer);
      if (x >= button.x && x < button.x + button.width && y >= button.y && y < button.y + button.height) finish();
    }
    return;
  }

  if (state == SHUTTING_DOWN) {
    ESP.restart();
  }
}
