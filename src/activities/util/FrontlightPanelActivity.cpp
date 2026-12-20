#include "FrontlightPanelActivity.h"

#include <BlePageTurner.h>
#include <FreeInkUIIcon.h>
#include <GfxRenderer.h>
#include <HalFrontlight.h>
#include <HalGPIO.h>
#include <I18n.h>

#include <algorithm>
#include <cstdio>
#include <iterator>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/UIThemeTokens.h"
#include "components/icons/customListIcons.h"
#include "components/icons/listIcons.h"
#include "components/icons/readerToolbarIcons.h"
#include "util/SlideSwitch.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include "activities/settings/AudiobookSession.h"
#include <NowPlaying.h>
#include <Logging.h>
#include "components/icons/readAloudIcons.h"
#include "audio/ReadAloudService.h"
#include "components/icons/AudiobookTransportIcons.h"
#include <Memory.h>
#endif

namespace fui = freeink::ui;

namespace {
#if CROSSPOINT_TTS
enum class AudioControl { PlayPause = 1, ReadAloudPlayPause = 4 };

audiocore::NowPlayingFacts nowPlayingFacts() {
  audiocore::NowPlayingFacts facts;
  facts.readAloudSession = READ_ALOUD.isActive();
  facts.audiobookOpen = AudiobookSession::instance().isPlaying();
  facts.readerOpen = READ_ALOUD.readerOpen();
  return facts;
}
#endif
constexpr fui::ActionId ACTION_BRIGHTNESS = 1;
constexpr fui::ActionId ACTION_WARMTH = 2;
constexpr fui::ActionId ACTION_TOGGLE = 3;
constexpr fui::ActionId ACTION_BRIGHTNESS_STEP = 4;
constexpr fui::ActionId ACTION_WARMTH_STEP = 5;
constexpr fui::ActionId ACTION_TILE = 6;  // value = tile index
constexpr fui::ActionId ACTION_VOLUME = 7;
constexpr fui::ActionId ACTION_VOLUME_STEP = 8;
constexpr fui::ActionId ACTION_AUDIOBOOK = 9;

// iOS-style geometry. The panel is a card hanging from the top of the screen:
// a grabber, full-width slider pills, then a row of quick-setting icons. The chrome
// itself is fui::sheet / fui::sliderRow; these constants only
// size the bands, and computePanelBottom() mirrors them.
constexpr int16_t kPanelSideMargin = 16;
constexpr int16_t kGrabberHeight = 5;     // fui::SheetProps default, mirrored here
constexpr int16_t kSliderRowHeight = 56;  // the pill itself (finger-sized)
constexpr int16_t kQuickControlSize = kSliderRowHeight;
constexpr int16_t kQuickIconSize = 32;
// One percent per press, on the -/+ buttons and on the physical Left/Right keys
// alike (both repeat while held), so a level can be set exactly.
constexpr int BRIGHTNESS_STEP = 1;
// The dimmest setting is 1%, not 0: turning the light off is what the lamp
// button next to the slider is for, so a 0% "on" level would only be a second,
// worse way to reach the same place.
constexpr uint8_t MIN_BRIGHTNESS = 1;

uint8_t percentFromPermille(const int16_t permille) {
  int value = (static_cast<int>(permille) * 100 + 500) / 1000;
  if (value < 0) value = 0;
  if (value > 100) value = 100;
  return static_cast<uint8_t>(value);
}
}  // namespace

FrontlightPanelActivity::FrontlightPanelActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, Activity* media)
    : Activity("FrontlightPanel", renderer, mappedInput), UiAppHost(renderer), media(media) {}

void FrontlightPanelActivity::onEnter() {
  Activity::onEnter();

  // A stored 0% predates the 1% floor (or came from the web settings): show it
  // as the floor rather than a level the slider can no longer produce. onExit
  // persists that, which is the intent â€” 0 is not a brightness any more.
  brightness = std::max(MIN_BRIGHTNESS, Frontlight.brightness());
  warmth = Frontlight.warmth();
  lightOn = Frontlight.isOn();
  lightOnChanged = false;
  if (media) volume=static_cast<uint8_t>(std::clamp(media->controlCenterVolume(),0,100));
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  const auto& audiobook = AudiobookSession::instance();
  readAloudShown = audiocore::nowPlayingCard(nowPlayingFacts()) == audiocore::NowPlayingCard::ReadAloud;
  audiobookVolume = mappedInput.hasTouch() && !media && (readAloudShown || (audiobook.featureEnabled() && audiobook.hasBook()));
  audiobookControls = audiobookVolume && !activityManager.hasAudiobookActivity();
  if (audiobookVolume) volume = audiobook.currentVolume();
  LOG_INF("PANEL", "Card: %s", readAloudShown ? "read aloud" : "audiobook");
#endif

  // Seed the touch tile's restore mode from the live setting, so toggling off
  // and back on within this session returns to the mode the user had.
  if (SETTINGS.touchReaderControls != CrossPointSettings::TOUCH_READER_OFF) {
    touchModeRestore = SETTINGS.touchReaderControls;
  }

  resetUi();
  app.on(ACTION_BRIGHTNESS, &FrontlightPanelActivity::onBrightnessEvent, this);
  app.on(ACTION_WARMTH, &FrontlightPanelActivity::onWarmthEvent, this);
  app.on(ACTION_TOGGLE, &FrontlightPanelActivity::onToggleEvent, this);
  app.on(ACTION_BRIGHTNESS_STEP, &FrontlightPanelActivity::onBrightnessStepEvent, this);
  app.on(ACTION_WARMTH_STEP, &FrontlightPanelActivity::onWarmthStepEvent, this);
  app.on(ACTION_TILE, &FrontlightPanelActivity::onTileEvent, this);
  // UiAppHost has six registered-handler slots. Volume events are handled
  // directly by loop() after routeTouch(), without increasing shared RAM.
  app.setScreen(&FrontlightPanelActivity::panelScreen, this);
  requestUpdate();
}

void FrontlightPanelActivity::persistLightSettings() {
  if (!Frontlight.present()) return;
  // brightness/warmth are always restored unconditionally on boot (see
  // main.cpp), so they never diverge from SETTINGS at onEnter() â€” comparing
  // against SETTINGS here only fires on a genuine user change. lightOn has
  // no such guarantee (see lightOnChanged's declaration), so it's gated on
  // the user actually having touched it this session instead.
  const bool changed = SETTINGS.frontlightBrightness != brightness || SETTINGS.frontlightWarmth != warmth ||
                       (lightOnChanged && SETTINGS.frontlightOn != (lightOn ? 1 : 0));
  if (changed) {
    SETTINGS.frontlightBrightness = brightness;
    SETTINGS.frontlightWarmth = warmth;
    if (lightOnChanged) SETTINGS.frontlightOn = lightOn ? 1 : 0;
    SETTINGS.saveToFile();
  }
}

void FrontlightPanelActivity::onExit() {
  persistLightSettings();
  if (media) media->controlCenterClosed();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (audiobookVolume) AudiobookSession::instance().checkpoint();
#endif
  Activity::onExit();
}

void FrontlightPanelActivity::onBrightnessEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  if (event.dragPermille < 0) return;
  self->brightness = std::max(MIN_BRIGHTNESS, percentFromPermille(event.dragPermille));
  Frontlight.setBrightness(self->brightness);
  if (!self->lightOn && !slideSwitchOwnsLight()) {
    self->lightOn = true;
    self->lightOnChanged = true;
    Frontlight.setOn(true);
  }
}

void FrontlightPanelActivity::onWarmthEvent(const fui::ActionEvent& event, void* user) {
  auto* self = static_cast<FrontlightPanelActivity*>(user);
  if (event.dragPermille < 0) return;
  self->warmth = percentFromPermille(event.dragPermille);
  Frontlight.setWarmth(self->warmth);
}

void FrontlightPanelActivity::onVolumeEvent(const fui::ActionEvent& event, void* user) {
  auto* self=static_cast<FrontlightPanelActivity*>(user);
  if (!self->hasVolumeControl() || event.dragPermille<0) return;
  self->applyVolume(percentFromPermille(event.dragPermille));
}

void FrontlightPanelActivity::onVolumeStepEvent(const fui::ActionEvent& event, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->adjustVolume(event.value);
}

#if CROSSPOINT_TTS
int FrontlightPanelActivity::shownPlayControl() const {
  if (readAloudShown) return static_cast<int>(AudioControl::ReadAloudPlayPause);
  return static_cast<int>(AudioControl::PlayPause);
}
#endif

void FrontlightPanelActivity::runAudioControl(int index, bool fromKey) {
  (void)fromKey;
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (!audiobookControls) return;
  if (readAloudShown) {
    using Request = readaloud::ReadAloudSession::ReaderRequest;
    if (index == 0 && READ_ALOUD.isActive()) READ_ALOUD.request(Request::Back);
    if (index == 2 && READ_ALOUD.isActive()) READ_ALOUD.request(Request::Forward);
    if (index == 3 && READ_ALOUD.isActive()) READ_ALOUD.stop();
    if (index == 1 || index == static_cast<int>(AudioControl::ReadAloudPlayPause)) {
      if (READ_ALOUD.isActive()) READ_ALOUD.toggle();
      else if (!AudiobookSession::instance().isPlaying()) READ_ALOUD.request(Request::Start);
    }
    requestUpdate();
    return;
  }
  auto& audiobook=AudiobookSession::instance();
  switch(index){
    case 0: audiobook.previousChapter();break;
    case 1: audiobook.togglePlayback();break;
    case 2: audiobook.nextChapter();break;
    case 3: {
      activityManager.goToAudiobook();
      return;
    }
    default:return;
  }
  requestUpdate();
#else
  (void)index;
#endif
}

void FrontlightPanelActivity::applyVolume(uint8_t value) {
  if (!hasVolumeControl() || value == volume) return;
  volume = value;
  if (media) media->setControlCenterVolume(value);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  else if (audiobookVolume) AudiobookSession::instance().setVolume(value);
#endif
  requestUpdate();
}

void FrontlightPanelActivity::adjustVolume(int delta) {
  applyVolume(static_cast<uint8_t>(std::clamp(int(volume)+delta,0,100)));
}

void FrontlightPanelActivity::onToggleEvent(const fui::ActionEvent&, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->toggleLight();
}

void FrontlightPanelActivity::onBrightnessStepEvent(const fui::ActionEvent& event, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->adjustBrightness(event.value);
}

void FrontlightPanelActivity::onWarmthStepEvent(const fui::ActionEvent& event, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->adjustWarmth(event.value);
}

void FrontlightPanelActivity::onTileEvent(const fui::ActionEvent& event, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->runTile(event.value);
}

void FrontlightPanelActivity::runTile(const int idx) {
  switch (idx) {
    case 0:  // Night mode (inverted output polarity, applied to the whole UI)
      SETTINGS.screenInverted = SETTINGS.screenInverted ? 0 : 1;
      SETTINGS.saveToFile();
      // Inversion rewrites every pixel; take the clean waveform so the panel
      // does not keep a ghost of the old polarity.
      cleanRefreshPending = true;
      requestUpdate();
      break;
    case 1:  // Ghost-cleanup refresh of the whole frame
      // Refreshing with the panel still up would clean a frame the user is
      // about to dismiss anyway: drop the panel first and let the repaint of
      // the screen underneath carry the clean waveform instead.
      renderer.promoteNextRefresh(HalDisplay::FULL_REFRESH);
      close();
      break;
    case 2:  // Cycle the reading orientation
      // A manual orientation choice takes precedence over gravity auto-rotate.
      SETTINGS.autoRotate = 0;
      SETTINGS.orientation = static_cast<uint8_t>((SETTINGS.orientation + 1) % CrossPointSettings::ORIENTATION_COUNT);
      SETTINGS.saveToFile();
      // Only the setting changes: turning the renderer cropped the portrait-only
      // screens the panel opens over. The reader reflows on its next loop().
      requestUpdate();
      break;
    case 3:  // Touch reader controls (for reading with the palm on the glass)
      // Toggles the existing Settings -> Controls option, nothing lower-level:
      // that setting only governs the reader's tap/swipe handling, so the
      // panel's own gestures (including the swipe that reopens it) keep
      // working while it is off. Off remembers the mode (Tap/Swipe/Inverted
      // Tap) so toggling back does not stomp the user's choice.
      if (SETTINGS.touchReaderControls != CrossPointSettings::TOUCH_READER_OFF) {
        touchModeRestore = SETTINGS.touchReaderControls;
        SETTINGS.touchReaderControls = CrossPointSettings::TOUCH_READER_OFF;
      } else {
        SETTINGS.touchReaderControls = touchModeRestore;
      }
      SETTINGS.saveToFile();
      requestUpdate();
      break;
    case 4:  // Bluetooth page turner
      if (!bleturner::status().compiledIn) break;
      SETTINGS.ble.enabled = SETTINGS.ble.enabled ? 0 : 1;
      // The panel suspends the radio; tick() reconnects in an eligible screen.
      if (!SETTINGS.ble.enabled) bleturner::switchOff();
      SETTINGS.saveToFile();
      requestUpdate();
      break;
    default:
      break;
  }
}

void FrontlightPanelActivity::adjustBrightness(const int delta) {
  int next = static_cast<int>(brightness) + delta;
  if (next < MIN_BRIGHTNESS) next = MIN_BRIGHTNESS;
  if (next > 100) next = 100;
  if (next == brightness) return;
  brightness = static_cast<uint8_t>(next);
  Frontlight.setBrightness(brightness);
  if (!lightOn && !slideSwitchOwnsLight()) {
    lightOn = true;
    lightOnChanged = true;
    Frontlight.setOn(true);
  }
  requestUpdate();
}

void FrontlightPanelActivity::adjustWarmth(const int delta) {
  int next = static_cast<int>(warmth) + delta;
  if (next < 0) next = 0;
  if (next > 100) next = 100;
  if (next == warmth) return;
  warmth = static_cast<uint8_t>(next);
  Frontlight.setWarmth(warmth);
  requestUpdate();
}

void FrontlightPanelActivity::toggleLight() {
  lightOn = !lightOn;
  lightOnChanged = true;
  Frontlight.setOn(lightOn);
  requestUpdate();
}

void FrontlightPanelActivity::close() { finish(); }

bool FrontlightPanelActivity::handleHomeGesture() {
  close();
  return true;
}

void FrontlightPanelActivity::loop() {
  if (media) media->controlCenterTick();
#if CROSSPOINT_TTS
  if (readAloudShown && shownRevision != READ_ALOUD.revision()) {
    shownRevision = READ_ALOUD.revision();
    requestUpdate();
  }
#endif
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  // Returning from the full player may have changed volume with its side keys.
  if (audiobookVolume && !draggingSlider && volume != AudiobookSession::instance().currentVolume()) {
    volume = AudiobookSession::instance().currentVolume();
    requestUpdate();
  }
#endif
  const auto touch = routeTouch(mappedInput, false, /*routeHeld=*/true);
  if (touch.routed) {
    if (app.invalidated()) requestUpdate();
    if (touch) {
      if (touch.event.action == ACTION_VOLUME) onVolumeEvent(touch.event, this);
      else if (touch.event.action == ACTION_VOLUME_STEP) onVolumeStepEvent(touch.event, this);
      else if (touch.event.action == ACTION_AUDIOBOOK && touch.snap.touchReleased) runAudioControl(touch.event.value, false);
      if (touch.event.dragPermille >= 0) draggingSlider = true;
      return;
    }
    // Swipe up dismisses the sheet, the way it was pulled down from the top
    // edge. draggingSlider keeps a fast slider flick from closing it.
    if (!draggingSlider && mappedInput.wasSwipe() == MappedInputManager::SwipeDir::Up) {
      close();
      return;
    }
    // panelBottom > 0 guards the frame the sheet opens in: the release that
    // opened it (a status-bar tap) is still in the input snapshot when the panel
    // runs its first loop(), and panelBottom is only known once render() has
    // measured the layout â€” so at 0 that release read as "tapped below the
    // sheet" and closed it again before it was ever drawn.
    if (touch.snap.touchReleased && !draggingSlider && panelBottom > 0 && touch.snap.touchY >= panelBottom) {
      close();
      return;
    }
  }
  if (draggingSlider) {
    if (!touch.snap.touchHeld) {
      draggingSlider = false;
      cleanRefreshPending = true;
      requestUpdate();
    }
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    close();
    return;
  }
  if (!Frontlight.present() && !media) return;
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
#if CROSSPOINT_TTS
    if (audiobookControls) {
      const int control = shownPlayControl();
      runAudioControl(control, true);
      return;
    }
#endif
    if (Frontlight.present() && !slideSwitchOwnsLight()) toggleLight();
    return;
  }

  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Left},
                                       [this] { if (media) adjustVolume(-BRIGHTNESS_STEP); else adjustBrightness(-BRIGHTNESS_STEP); });
  buttonNavigator.onPressAndContinuous({MappedInputManager::Button::Right},
                                       [this] { if (media) adjustVolume(BRIGHTNESS_STEP); else adjustBrightness(BRIGHTNESS_STEP); });
}

int FrontlightPanelActivity::computePanelBottom() const {
  const auto tokens = uiThemeTokens(uiTarget);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int16_t lineHeight = uiTarget.lineHeight(tokens.smallText.font);
  // Slim battery band + the air around it (mirrors buildPanelScreen).
  int statusBand = std::max<int>(metrics.batteryHeight, lineHeight);
  if (const auto* scene = UITheme::getInstance().activeExternalScene();
      scene && scene->hasRegion(ThemeScene::Region::Header)) {
    statusBand = std::max<int>(statusBand, metrics.homeTopPadding - metrics.topPadding - tokens.spaceMd);
  }
  int y = tokens.spaceMd + statusBand + tokens.spaceMd;
  if (Frontlight.present()) {
    // Screen::sliderRow reserves caption + spaceMd + control band, then a
    // spaceMd gap; addSliderRow() adds one more spaceMd of air after each row.
    y += lineHeight + tokens.spaceMd + kSliderRowHeight + 2 * tokens.spaceMd;  // brightness
    if (Frontlight.hasColorTemperature()) {
      y += lineHeight + tokens.spaceMd + kSliderRowHeight + 2 * tokens.spaceMd;  // warmth
    }
    y += tokens.spaceSm;
  }
  if (hasVolumeControl()) y += lineHeight + tokens.spaceMd + kSliderRowHeight + 2 * tokens.spaceMd;
  if (audiobookControls) y += kQuickControlSize + tokens.spaceMd;
  // Icons are touch targets, so a buttons-only board gets no row and the
  // sheet is exactly the frontlight controls.
  if (mappedInput.hasTouch()) y += kQuickControlSize;
  // The sheet's grabber band: content margin + grabber + air to the edge.
  // buildPanelScreen() feeds the same theme spacings into SheetProps.
  y += 2 * (tokens.spaceLg + tokens.spaceMd) + kGrabberHeight;
  return y;
}

void FrontlightPanelActivity::panelScreen(UiScreen& screen, void* user) {
  static_cast<FrontlightPanelActivity*>(user)->buildPanelScreen(screen);
}

void FrontlightPanelActivity::addSliderRow(UiScreen& screen, const char* label, const uint8_t value,
                                           const fui::ActionId sliderAction, const fui::ActionId stepAction,
                                           const bool showToggle) {
  // Live percentage readout. The row draws before this call returns
  // (immediate mode), so borrowing a stack buffer is safe.
  char pct[8];
  snprintf(pct, sizeof(pct), "%u%%", static_cast<unsigned>(value));

  // rowProps is a member (fui::SliderRowProps embeds a 324-byte StyleSet, well
  // past the 256-byte budget a local gets â€” AGENTS.md). Every field that
  // varies between the two rows is reassigned here; the rest keep their
  // constructed defaults, which already match the panel's card language.
  rowProps.label = label;
  rowProps.value = pct;
  rowProps.sliderValue = value;
  rowProps.sliderAction = sliderAction;
  rowProps.decrement = stepAction;
  rowProps.increment = stepAction;
  rowProps.decrementValue = -BRIGHTNESS_STEP;
  rowProps.incrementValue = BRIGHTNESS_STEP;
  if (showToggle) {
    // Lamp on/off after the +: the sliders set the level, this kills the light
    // outright. Filled glyph = on, outline = off.
    rowProps.toggleAction = ACTION_TOGGLE;
    rowProps.toggleIcon = fui::bitmapFromIcon(lightOn ? icon_sun_filled_32 : icon_sun_32);
  } else {
    rowProps.toggleAction = fui::NO_ACTION;
    rowProps.toggleIcon = fui::BitmapRef{};
  }
  screen.sliderRow(rowProps, kSliderRowHeight);
  // The wrapper's own trailing gap is one spaceMd; double it so the rows
  // breathe â€” a control band this tall reads cramped at the list cadence.
  screen.spacer(screen.theme().spaceMd);
}

void FrontlightPanelActivity::buildPanelScreen(UiScreen& screen) {
  const auto& theme = screen.theme();

  // Sheet chrome first: the card body, the 2px rule along its bottom edge, and
  // the grabber on the edge the sheet is dragged from. Screen::sheet() also
  // clamps the content area to the sheet, so every band below lays out inside
  // it. (No header: the panel is a floating card, and its own grabber says
  // what it is.)
  fui::SheetProps sheetProps;
  // Keep equal padding above and below the grabber.
  sheetProps.grabberMargin = static_cast<int16_t>(theme.spaceLg + theme.spaceMd);
  sheetProps.grabberInset = sheetProps.grabberMargin;
  screen.sheet(sheetProps, static_cast<int16_t>(panelBottom));
  screen.insetContent(fui::Insets{0, kPanelSideMargin, 0, kPanelSideMargin});

  // Reuse the exact battery renderer and header rectangle used by Home. Call
  // the base implementation directly because RoundedRaff suppresses its
  // untitled Home header.
  {
    const auto& metrics = UITheme::getInstance().getMetrics();
    screen.spacer(theme.spaceMd);
    int16_t bandH = std::max<int16_t>(static_cast<int16_t>(metrics.batteryHeight),
                                      screen.target().lineHeight(theme.smallText.font));
    if (const auto* scene = UITheme::getInstance().activeExternalScene();
        scene && scene->hasRegion(ThemeScene::Region::Header)) {
      bandH =
          std::max<int16_t>(bandH, static_cast<int16_t>(metrics.homeTopPadding - metrics.topPadding - theme.spaceMd));
    }
    screen.takeTop(bandH, theme.spaceMd);
    UITheme::getInstance().getTheme().BaseTheme::drawHeader(
        renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.homeTopPadding - metrics.topPadding},
        nullptr, nullptr, false);
  }

  if (Frontlight.present()) {
    addSliderRow(screen, tr(STR_BRIGHTNESS), brightness, ACTION_BRIGHTNESS, ACTION_BRIGHTNESS_STEP,
                 /*showToggle=*/!slideSwitchOwnsLight());
    if (Frontlight.hasColorTemperature()) {
      addSliderRow(screen, tr(STR_WARMTH), warmth, ACTION_WARMTH, ACTION_WARMTH_STEP, /*showToggle=*/false);
    }
    screen.spacer(theme.spaceSm);
  }

  if (hasVolumeControl()) addSliderRow(screen, "Volume", volume, ACTION_VOLUME, ACTION_VOLUME_STEP, false);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (audiobookControls) {
    const auto& audiobook = AudiobookSession::instance();
    const bool playing = readAloudShown ? READ_ALOUD.isActive() && !READ_ALOUD.isPaused() : (audiobook.isPlaying() || audiobook.hasPendingResume());
    const fui::Rect row = screen.takeTop(kQuickControlSize, theme.spaceMd);
    const fui::BitmapRef icons[] = {
        {audiobook_icons::PREV_ICON, 24, 24, fui::BitmapFormat::BW1, true},
        {playing ? audiobook_icons::PAUSE_ICON : audiobook_icons::PLAY_ICON, 24, 24, fui::BitmapFormat::BW1, true},
        {audiobook_icons::NEXT_ICON, 24, 24, fui::BitmapFormat::BW1, true},
        fui::bitmapFromIcon(readAloudShown ? icon_close_24 : icon_book_headphones_24)};
    const bool active = READ_ALOUD.isActive();
    const bool enabled[] = {readAloudShown ? active : audiobook.currentChapter() > 1,
                            readAloudShown || audiobook.canPlay() || playing,
                            readAloudShown ? active : audiobook.currentChapter() < audiobook.chapterCount(),
                            !readAloudShown || active};
    for (int i = 0; i < 4; ++i) {
      const int left = row.width * i / 4, right = row.width * (i + 1) / 4;
      const fui::Rect rect{static_cast<int16_t>(row.x + left + 3), row.y,
                           static_cast<int16_t>(right - left - 6), row.height};
      const auto ink = fui::Paint::solid(enabled[i] ? fui::Color::Black : fui::Color::LightGray);
      screen.target().stroke(rect, ink, 2, theme.controlRadius);
      const fui::Rect iconRect{static_cast<int16_t>(rect.x + (rect.width - 24) / 2),
                               static_cast<int16_t>(rect.y + (rect.height - 24) / 2), 24, 24};
      screen.target().bitmap(iconRect, icons[i], fui::BitmapMode::Center, ink, fui::Rotation::None);
      if (enabled[i]) screen.frame().hit(rect, ACTION_AUDIOBOOK, static_cast<int16_t>(i), fui::InputTouch);
    }
  }
#endif

  // Match the reader toolbar's equal icon slots; the full slot is the touch target.
  if (mappedInput.hasTouch()) {
    const int tileCount = bleturner::status().compiledIn ? kTileCount : kTileCount - 1;
    const fui::BitmapRef icons[kTileCount] = {
        fui::bitmapFromIcon(icon_moon_32), fui::bitmapFromIcon(icon_refresh_cw_32),
        fui::bitmapFromIcon(icon_reader_text_24), fui::bitmapFromIcon(icon_pointer_32),
        fui::bitmapFromIcon(SETTINGS.ble.enabled ? icon_bluetooth_32 : icon_bluetooth_off_32)};
    const bool enabled[kTileCount] = {SETTINGS.screenInverted != 0, false, false,
                                      SETTINGS.touchReaderControls != CrossPointSettings::TOUCH_READER_OFF,
                                      SETTINGS.ble.enabled != 0};
    static constexpr fui::Rotation rotations[] = {fui::Rotation::None, fui::Rotation::CCW90, fui::Rotation::R180,
                                                  fui::Rotation::CW90};
    // The underline rotates around the same 32px square as the toolbar's T.
    static constexpr fui::Rect underlines[] = {{4, 29, 24, 3}, {29, 4, 3, 24}, {4, 0, 24, 3}, {0, 4, 3, 24}};
    // The panel inherits the current screen rotation until the reader resumes.
    constexpr int orientationCount = CrossPointSettings::ORIENTATION_COUNT;
    const int preview = (SETTINGS.orientation + orientationCount - renderer.getOrientation()) % orientationCount;
    const fui::Rect row = screen.takeTop(kQuickControlSize);
    const fui::Paint ink = fui::Paint::solid(fui::Color::Black);
    for (int id = 0; id < tileCount; ++id) {
      const int16_t left = static_cast<int16_t>(row.x + row.width * id / tileCount);
      const int16_t right = static_cast<int16_t>(row.x + row.width * (id + 1) / tileCount);
      const fui::Rect slot{left, row.y, static_cast<int16_t>(right - left), row.height};
      const fui::Rect control{static_cast<int16_t>(slot.x + (slot.width - kQuickControlSize) / 2), row.y,
                              kQuickControlSize, kQuickControlSize};
      if (enabled[id]) {
        screen.target().fill(control, ink, theme.controlRadius);
      } else {
        screen.target().stroke(control, ink, 2, theme.controlRadius);
      }
      const fui::Rect iconRect{static_cast<int16_t>(control.x + (control.width - kQuickIconSize) / 2),
                               static_cast<int16_t>(control.y + (control.height - kQuickIconSize) / 2), kQuickIconSize,
                               kQuickIconSize};
      const fui::Paint foreground = fui::Paint::solid(enabled[id] ? fui::Color::White : fui::Color::Black);
      screen.target().bitmap(iconRect, icons[id], fui::BitmapMode::Center, foreground,
                             id == 2 ? rotations[preview] : fui::Rotation::None);
      if (id == 2) {
        const auto& line = underlines[preview];
        screen.target().fill(fui::Rect{static_cast<int16_t>(iconRect.x + line.x),
                                       static_cast<int16_t>(iconRect.y + line.y), line.width, line.height},
                             ink);
      }
      // A tile whose function the slide switch owns shows its state but takes no tap.
      const bool switchOwned = (id == 0 && slideSwitchOwns(CrossPointSettings::SLIDE_SWITCH_NIGHT_MODE)) ||
                               (id == 3 && slideSwitchOwns(CrossPointSettings::SLIDE_SWITCH_TOUCH_CONTROLS));
      if (!switchOwned) screen.frame().hit(slot, ACTION_TILE, static_cast<int16_t>(id), fui::InputTouch);
    }
  }
}

void FrontlightPanelActivity::render(RenderLock&&) {
  panelBottom = computePanelBottom();

  // fui::sheet draws the card body, its bottom rule, and the grabber during
  // renderUi(); the battery band at the card's top is part of the screen build.
  renderUi();

  // A tile that rewrote the whole frame (night mode) re-drives every pixel
  // once; ordinary repaints stay on the fast path. HALF: strong enough to
  // flip the whole frame's polarity without the FULL waveform's blackout
  // flash. Any faint residue clears with the panel's dedicated refresh tile
  // or the next scheduled clean refresh.
  renderer.displayBuffer(cleanRefreshPending ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  cleanRefreshPending = false;
}
