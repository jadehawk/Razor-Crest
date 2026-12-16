#include "SettingsListActivity.h"

#include <GfxRenderer.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>

#include "MappedInputManager.h"
#include "SettingsActivity.h"
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include "AudiobookActivity.h"
#endif
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"

namespace fui = freeink::ui;

namespace {
constexpr int16_t ICON_SIZE = 32;
// Row icons, indexed by SettingsSection.
constexpr const freeink::Icon* SECTION_ICONS[SETTINGS_SECTION_COUNT] = {
    &icon_settings_32, &icon_smartphone_32, &icon_book_open_32, &icon_pointer_32, &icon_library_32, &icon_wifi_32,
};
}  // namespace

SettingsListActivity::SettingsListActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           const SettingsSection openSection)
    : UiListActivity("SettingsList", renderer, mappedInput), pendingSection(openSection) {}

void SettingsListActivity::onEnter() {
  UiListActivity::onEnter();
  tabbedPresented = false;
  rebuildRows();
}

void SettingsListActivity::onExit() {
  UiListActivity::onExit();
  UITheme::getInstance().reload();  // Re-apply theme in case it was changed
}

void SettingsListActivity::loop() {
#if !FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (UITheme::getInstance().useTabbedSettings() && !tabbedPresented) {
    tabbedPresented = true;
    const auto target = pendingSection == SettingsSection::End ? SettingsSection::Display : pendingSection;
    pendingSection = SettingsSection::End;
    openSection(target);
    return;
  }
#endif
  if (pendingSection != SettingsSection::End) {
    const SettingsSection section = pendingSection;
    pendingSection = SettingsSection::End;
    openSection(section);
    return;
  }
  UiListActivity::loop();
}

// Rebuilds row labels; call when entering and after a section returns (the
// UI language may have changed).
void SettingsListActivity::rebuildRows() {
  for (size_t i = 0; i < SETTINGS_SECTION_COUNT; ++i) {
    auto& item = rowItems_[i];
    item.label = I18N.get(SETTINGS_SECTION_TITLES[i]);
    item.icon = fui::bitmapFromIcon(*SECTION_ICONS[i]);
    item.actionValue = static_cast<int16_t>(i);
  }
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  auto& toggle = rowItems_[SETTINGS_SECTION_COUNT];
  toggle.label = tr(STR_AUDIOBOOK_PLAYER);
  toggle.icon = fui::bitmapFromIcon(icon_book_headphones_32);
  toggle.actionValue = static_cast<int16_t>(SETTINGS_SECTION_COUNT);
  toggle.toggle = true;
  toggle.toggleChecked = AudiobookSession::instance().featureEnabled();
  auto& player = rowItems_.back();
  player.label = "Open Audiobook Player";
  player.value = ">";
  player.actionValue = static_cast<int16_t>(SETTINGS_SECTION_COUNT+1);
#endif
}

int SettingsListActivity::listCount() const {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  return static_cast<int>(SETTINGS_SECTION_COUNT+1+(AudiobookSession::instance().featureEnabled()?1:0));
#else
  return static_cast<int>(ROW_COUNT);
#endif
}

void SettingsListActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Content below the GUI.drawHeader band, above the button hints.
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  fui::ListProps props;
  props.items = rowItems_.data();
  props.count = static_cast<uint16_t>(listCount());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;  // physical buttons stay in loop()
  // Match Settings subpage rows on touch. Keep the original X3 row height.
  if (!mappedInput.hasTouch()) {
    const auto& theme = screen.theme();
    const int16_t textHeight = static_cast<int16_t>(screen.target().lineHeight(theme.bodyText.font) +
                                                    screen.target().lineHeight(theme.smallText.font));
    props.rowHeight = static_cast<int16_t>(std::max<int16_t>(textHeight, ICON_SIZE) + 2 * theme.listRowPaddingY);
  }
  syncListViewport(screen, props);
  screen.list(props);
}

void SettingsListActivity::activateIndex(const int index) {
  // The section screen replaces this one; a lingering flash would gray an
  // unrelated element on return.
  app.clearTapFlash();
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (index == static_cast<int>(SETTINGS_SECTION_COUNT)) {
    auto& session=AudiobookSession::instance();
    if(!session.setFeatureEnabled(!session.featureEnabled())){
      LOG_ERR("SETTINGS","Could not save audiobook feature preference");
      return;
    }
    {RenderLock lock(*this);rebuildRows();closeRouting();nav.reset();}
    requestUpdate();
    return;
  }
  if (index == static_cast<int>(SETTINGS_SECTION_COUNT+1) && AudiobookSession::instance().featureEnabled()) {
    nav.selected = index;
    auto player = makeUniqueNoThrow<AudiobookActivity>(renderer, mappedInput);
    if (!player) {
      LOG_ERR("SETTINGS", "OOM: AudiobookActivity");
      return;
    }
    startActivityForResult(std::move(player), [this](const ActivityResult&) { requestUpdate(); });
    return;
  }
#endif
  openSection(static_cast<SettingsSection>(index));
}

void SettingsListActivity::openSection(const SettingsSection section) {
  nav.selected = static_cast<int>(section);
  auto activity = makeUniqueNoThrow<SettingsActivity>(renderer, mappedInput, section);
  if (!activity) {
    LOG_ERR("SETTINGS", "OOM: SettingsActivity");
    return;
  }
  const bool openedTabbed = UITheme::getInstance().useTabbedSettings();
  startActivityForResult(std::move(activity), [this, openedTabbed](const ActivityResult&) {
#if !FREEINK_DEVICE_METALIO_EINK4_PLUS
    if (openedTabbed && UITheme::getInstance().useTabbedSettings()) {
      onGoHome();
      return;
    }
#else
    (void)openedTabbed;
#endif
    rebuildRows();
    // A theme change inside the section must restyle this screen too.
    resetUi();
    requestUpdate();
  });
}

void SettingsListActivity::onBackButton() { onGoHome(); }

void SettingsListActivity::drawChrome() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Version rides in the header's trailing label slot: the footer position
  // conflicts with button hints on non-touch devices.
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight},
                 tr(STR_SETTINGS_TITLE), CROSSPOINT_VERSION);
}
