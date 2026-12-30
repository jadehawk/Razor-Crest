#pragma once

#include <BoardConfig.h>
#include <HalClock.h>
#include <HalFrontlight.h>
#include <HalMemory.h>
#include <HalTiltSensor.h>
#include <I18n.h>
#include <SdCardFontRegistry.h>
#include <VectorFontSupport.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include "CrossPointSettings.h"
#include "HomeButtonSettings.h"
#include "KOReaderCredentialStore.h"
#include "ReaderFontSizes.h"
#include "ReaderLineSpacing.h"
#include "activities/settings/SettingsActivity.h"
#include "components/UITheme.h"
#include "util/DictionaryRegistry.h"
#include "util/RecentBookLimits.h"
#include "util/ParagraphIndentMigration.h"
#include "util/SlideSwitch.h"

// Build the font family setting dynamically. When registry is non-null, SD card fonts
// are appended after the built-in fonts. Otherwise only built-in fonts are listed.
inline SettingInfo buildFontFamilySetting(const SdCardFontRegistry* registry) {
  // The render code checks enumStringValues first, then enumValues, so with SD
  // fonts present every option (built-in first) is listed as a string.
  std::vector<std::string> allStringValues;
  if (registry && registry->getFamilyCount() > 0) {
    const auto& families = registry->getFamilies();
    allStringValues.reserve(CrossPointSettings::BUILTIN_FONT_COUNT + families.size());
    allStringValues.push_back(I18N.get(StrId::STR_NOTO_SANS));
    std::transform(families.begin(), families.end(), std::back_inserter(allStringValues),
                   [](const SdCardFontFamilyInfo& f) { return f.name; });
  }

  SettingInfo s;
  s.nameId = StrId::STR_FONT_FAMILY;
  s.type = SettingType::ENUM;
  s.enumValues = {StrId::STR_NOTO_SANS};
  s.enumStringValues = std::move(allStringValues);
  s.key = "fontFamily";
  s.category = StrId::STR_CAT_READER;
  s.inTextSettings = true;  // matches the static font-family entry it replaces

  // The lambdas read the registry instead of copying the names: it is only
  // rescanned while no list built from it is in use, so the indexes match.
  s.valueGetter = [registry]() -> uint8_t {
    // If an SD card font is selected, find its index
    if (registry && SETTINGS.sdFontFamilyName[0] != '\0') {
      const auto& families = registry->getFamilies();
      for (size_t i = 0; i < families.size(); i++) {
        if (families[i].name == SETTINGS.sdFontFamilyName) {
          return static_cast<uint8_t>(CrossPointSettings::BUILTIN_FONT_COUNT + i);
        }
      }
      // SD font name not found in registry — fall through to built-in
    }
    return SETTINGS.fontFamily < CrossPointSettings::BUILTIN_FONT_COUNT ? SETTINGS.fontFamily : 0;
  };

  s.valueSetter = [registry](uint8_t v) {
    if (v < CrossPointSettings::BUILTIN_FONT_COUNT) {
      SETTINGS.fontFamily = v;
      SETTINGS.sdFontFamilyName[0] = '\0';
    } else if (registry) {
      const size_t sdIdx = v - CrossPointSettings::BUILTIN_FONT_COUNT;
      const auto& families = registry->getFamilies();
      if (sdIdx < families.size()) {
        strncpy(SETTINGS.sdFontFamilyName, families[sdIdx].name.c_str(), sizeof(SETTINGS.sdFontFamilyName) - 1);
        SETTINGS.sdFontFamilyName[sizeof(SETTINGS.sdFontFamilyName) - 1] = '\0';
      }
    }
  };

  return s;
}

// Build the font size setting dynamically: the options are the point sizes the
// active family actually ships, so an SD family built at 10/12/14 offers three
// sizes and a family built at 8..18 offers six. The selected point size persists
// in SETTINGS.fontPointSize (saved/loaded manually in CrossPointSettings::
// toJson/fromJson — the generic loop skips dynamic entries), while the ENUM
// contract shared with the web UI stays index-based.
inline SettingInfo buildFontSizeSetting(const SdCardFontRegistry* registry) {
  // Captured by copy so the indexes keep matching the option labels built here,
  // even if the family changes later.
  const std::vector<uint8_t> sizes = readerFontPointSizes(registry, SETTINGS.sdFontFamilyName);

  // "pt" is deliberately not translated — see the matching note in
  // TextSettingsActivity::rebuildSizeList().
  std::vector<std::string> labels;
  labels.reserve(sizes.size());
  for (const uint8_t pt : sizes) {
    labels.push_back(std::to_string(pt) + " pt");
  }

  SettingInfo s;
  s.nameId = StrId::STR_FONT_SIZE;
  s.type = SettingType::ENUM;
  s.enumStringValues = std::move(labels);
  s.key = "fontSize";
  s.category = StrId::STR_CAT_READER;
  s.inTextSettings = true;  // matches the static font-size entry it replaces

  s.valueGetter = [sizes]() -> uint8_t {
    const uint8_t pt = snapToNearestPointSize(sizes, SETTINGS.fontPointSize);
    for (int i = 0; i < static_cast<int>(sizes.size()); i++) {
      if (sizes[i] == pt) return static_cast<uint8_t>(i);
    }
    return 0;
  };

  s.valueSetter = [sizes](uint8_t v) {
    if (v < sizes.size()) SETTINGS.fontPointSize = sizes[v];
  };

  return s;
}

inline constexpr char DICTIONARY_SETTING_KEY[] = "dictionaryName";

// Build the dictionary selection setting dynamically from the folders discovered
// under /dictionaries. "None" plus one option per dictionary; the selected folder
// name persists in SETTINGS.dictionaryName (saved/loaded manually in
// CrossPointSettings::toJson/fromJson — the generic loop skips dynamic entries).
inline SettingInfo buildDictionarySetting(const std::vector<DictionaryEntry>& dictionaries) {
  // Every listed folder name must fit the settings field whole: a name stored
  // cut short no longer names a folder, so its dictionary is never found.
  static_assert(sizeof(CrossPointSettings::dictionaryName) >= DictionaryRegistry::MAX_NAME_BYTES,
                "dictionaryName must hold any folder name DictionaryRegistry lists");
  std::vector<std::string> folderNames;
  folderNames.reserve(dictionaries.size());
  std::transform(dictionaries.begin(), dictionaries.end(), std::back_inserter(folderNames),
                 [](const DictionaryEntry& d) { return d.name; });

  SettingInfo s;
  s.nameId = StrId::STR_DICTIONARY;
  s.key = DICTIONARY_SETTING_KEY;  // web settings API; persisted by name, not by the generic loop
  s.type = SettingType::ENUM;
  s.enumStringValues.reserve(folderNames.size() + 1);
  s.enumStringValues.push_back(I18N.get(StrId::STR_NONE_OPT));
  s.enumStringValues.insert(s.enumStringValues.end(), folderNames.begin(), folderNames.end());
  s.category = StrId::STR_CAT_READER;

  s.valueGetter = [folderNames]() -> uint8_t {
    for (size_t i = 0; i < folderNames.size(); i++) {
      if (folderNames[i] == SETTINGS.dictionaryName) {
        return static_cast<uint8_t>(i + 1);
      }
    }
    return 0;  // "None", also when the stored folder no longer exists
  };

  s.valueSetter = [folderNames](uint8_t v) {
    if (v == 0 || v > folderNames.size()) {
      SETTINGS.dictionaryName[0] = '\0';
      return;
    }
    strncpy(SETTINGS.dictionaryName, folderNames[v - 1].c_str(), sizeof(SETTINGS.dictionaryName) - 1);
    SETTINGS.dictionaryName[sizeof(SETTINGS.dictionaryName) - 1] = '\0';
  };

  return s;
}

inline SettingInfo buildContinueReadingLimitSetting() {
  const bool psram = HalMemory::getPsramHeap().totalBytes > 0;
  const std::vector<uint8_t> options = psram ? std::vector<uint8_t>{0, 5, 10, 20} : std::vector<uint8_t>{0, 5, 10};
  SettingInfo setting;
  setting.nameId = StrId::STR_CONTINUE_READING_BOOK_LIMIT;
  setting.type = SettingType::ENUM;
  setting.key = "continueReadingBookLimit";
  setting.category = StrId::STR_CAT_DISPLAY;
  setting.enumStringValues.reserve(options.size());
  setting.enumStringValues.push_back("Auto (" + std::to_string(recentbooklimits::deviceMaximum(psram)) + ")");
  for (size_t i = 1; i < options.size(); ++i) setting.enumStringValues.push_back(std::to_string(options[i]));
  setting.valueGetter = [options]() -> uint8_t {
    const auto it = std::find(options.begin(), options.end(), SETTINGS.continueReadingBookLimit);
    return it == options.end() ? 0 : static_cast<uint8_t>(it - options.begin());
  };
  setting.valueSetter = [options](uint8_t index) {
    if (index < options.size()) SETTINGS.continueReadingBookLimit = options[index];
  };
  return setting;
}

inline std::vector<StrId> buildLongPressMenuValues() {
  std::vector<StrId> values = {StrId::STR_KOSYNC, StrId::STR_DISABLED, StrId::STR_BOOKMARK_OPTION,
                               StrId::STR_DICTIONARY};
  values.reserve(CrossPointSettings::LONG_PRESS_MENU_FUNCTION_COUNT);
  if (BoardConfig::hasHomeKey()) values.push_back(StrId::STR_READER_MENU);
  values.push_back(StrId::STR_SAVE_CLIPPING);
  values.push_back(StrId::STR_FOOTNOTES);
  return values;
}

inline uint8_t longPressMenuDisplayValue() {
  const uint8_t raw = SETTINGS.longPressMenuFunction;
  if (raw <= CrossPointSettings::LP_MENU_DICTIONARY) return raw;
  if (raw == CrossPointSettings::LP_MENU_READER_MENU) {
    return BoardConfig::hasHomeKey() ? CrossPointSettings::LP_MENU_READER_MENU : CrossPointSettings::LP_MENU_DISABLED;
  }
  if (raw < CrossPointSettings::LONG_PRESS_MENU_FUNCTION_COUNT) return BoardConfig::hasHomeKey() ? raw : raw - 1;
  return CrossPointSettings::LP_MENU_DISABLED;
}

inline void setLongPressMenuFromDisplayValue(const uint8_t displayValue) {
  if (displayValue <= CrossPointSettings::LP_MENU_DICTIONARY) {
    SETTINGS.longPressMenuFunction = displayValue;
  } else {
    SETTINGS.longPressMenuFunction = BoardConfig::hasHomeKey() ? displayValue : displayValue + 1;
  }
}

inline SettingInfo buildLongPressMenuSetting() {
  return SettingInfo::DynamicEnum(StrId::STR_LONG_PRESS_MENU, buildLongPressMenuValues(), longPressMenuDisplayValue,
                                  setLongPressMenuFromDisplayValue, "longPressMenuFunction", StrId::STR_CAT_CONTROLS);
}

struct ShortPowerButtonOption {
  StrId label;
  uint8_t value;
};

// Menu order differs from the persisted enum order, so map by value.
inline std::vector<ShortPowerButtonOption> shortPowerButtonOptions() {
  std::vector<ShortPowerButtonOption> options = {{StrId::STR_IGNORE, CrossPointSettings::IGNORE},
                                                 {StrId::STR_SLEEP, CrossPointSettings::SLEEP},
                                                 {StrId::STR_PAGE_TURN, CrossPointSettings::PAGE_TURN},
                                                 {StrId::STR_FORCE_REFRESH, CrossPointSettings::FORCE_REFRESH},
                                                 {StrId::STR_FOOTNOTES, CrossPointSettings::FOOTNOTES}};
  options.reserve(CrossPointSettings::SHORT_PWRBTN_COUNT);
  if (!BoardConfig::hasTouch()) options.push_back({StrId::STR_SAVE_CLIPPING, CrossPointSettings::CREATE_CLIPPING});
  // Not offered where the power key is already Confirm (touch boards keep Confirm).
  const bool powerIsSeparate = CrossPointSettings::hasPowerDoubleClick();
  if (BoardConfig::hasTouch() || powerIsSeparate) {
    options.push_back({StrId::STR_CONFIRM, CrossPointSettings::PWR_CONFIRM});
  } else {
    options.push_back({StrId::STR_DICTIONARY, CrossPointSettings::PWR_DICTIONARY});
  }
  if (powerIsSeparate) options.push_back({StrId::STR_BACK, CrossPointSettings::PWR_BACK});
  // Touch boards without a home key have no button for these shortcuts; the
  // EEGO A4 offers them on the power button as well.
  if (BoardConfig::hasTouch() && (!BoardConfig::hasHomeKey() || BoardConfig::isEegoA4())) {
    options.push_back({StrId::STR_BOOKMARK_OPTION, CrossPointSettings::PWR_BOOKMARK});
    options.push_back({StrId::STR_KOSYNC, CrossPointSettings::PWR_SYNC});
    options.push_back({StrId::STR_READER_MENU, CrossPointSettings::PWR_READER_MENU});
  }
#if CROSSPOINT_AUDIOBOOK
  options.push_back({StrId::STR_AUDIOBOOK_PLAY_PAUSE, CrossPointSettings::PWR_AUDIOBOOK});
#endif
  return options;
}

inline std::vector<StrId> buildShortPowerButtonValues() {
  std::vector<StrId> values;
  for (const auto& option : shortPowerButtonOptions()) values.push_back(option.label);
  return values;
}

inline uint8_t shortPowerButtonDisplayValue() {
  const auto options = shortPowerButtonOptions();
  for (size_t i = 0; i < options.size(); i++) {
    if (options[i].value == SETTINGS.shortPwrBtn) return static_cast<uint8_t>(i);
  }
  return CrossPointSettings::IGNORE;
}

inline void setShortPowerButtonFromDisplayValue(const uint8_t displayValue) {
  const auto options = shortPowerButtonOptions();
  SETTINGS.shortPwrBtn = displayValue < options.size() ? options[displayValue].value : CrossPointSettings::IGNORE;
}

inline SettingInfo buildShortPowerButtonSetting() {
  return SettingInfo::DynamicEnum(StrId::STR_SHORT_PWR_BTN, buildShortPowerButtonValues(), shortPowerButtonDisplayValue,
                                  setShortPowerButtonFromDisplayValue, "shortPwrBtn", StrId::STR_CAT_CONTROLS);
}

inline std::vector<ShortPowerButtonOption> doublePowerButtonOptions() {
  auto options = shortPowerButtonOptions();
  if (Frontlight.present()) options.push_back({StrId::STR_FRONTLIGHT, CrossPointSettings::PWR_FRONTLIGHT});
  return options;
}

inline SettingInfo buildDoublePowerButtonSetting() {
  std::vector<StrId> labels;
  labels.reserve(CrossPointSettings::SHORT_PWRBTN_COUNT);
  for (const auto& option : doublePowerButtonOptions()) labels.push_back(option.label);
  return SettingInfo::DynamicEnum(
      StrId::STR_POWER_DOUBLE_CLICK, std::move(labels),
      []() -> uint8_t {
        const auto options = doublePowerButtonOptions();
        for (size_t i = 0; i < options.size(); ++i) {
          if (options[i].value == SETTINGS.doublePwrBtn) return static_cast<uint8_t>(i);
        }
        return 0;
      },
      [](uint8_t value) {
        const auto options = doublePowerButtonOptions();
        SETTINGS.doublePwrBtn = value < options.size() ? options[value].value : CrossPointSettings::IGNORE;
      },
      "doublePwrBtn", StrId::STR_CAT_CONTROLS);
}

inline std::vector<StrId> homeThemeValues() {
  static constexpr StrId VALUES[] = {StrId::STR_THEME_CLASSIC, StrId::STR_THEME_LYRA, StrId::STR_THEME_LYRA_EXTENDED,
                                     StrId::STR_THEME_ROUNDEDRAFF, StrId::STR_THEME_COVER_GRID};
  const size_t count = UITheme::supportsCoverGrid() ? std::size(VALUES) : std::size(VALUES) - 1;
  return {VALUES, VALUES + count};
}

using SettingVisitor = void (*)(void* context, SettingInfo& info);

// Visits synchronously in list order. Borrowed references are valid only during
// the callback; move from the descriptor to retain ownership. Its board conditions
// must be fixed before settings load, or load and save would see different keys.
void forEachBaseSetting(SettingVisitor visit, void* context);

template <typename Fn>
void forEachBaseSetting(Fn& fn) {
  forEachBaseSetting([](void* context, SettingInfo& info) { (*static_cast<Fn*>(context))(info); }, &fn);
}

// Number of entries forEachBaseSetting() visits.
size_t countBaseSettings();

// True if this board hides the setting at runtime. UI-only: the probes have not
// run at load time, so the base list keeps these keys persisted.
inline bool isHiddenOnDevice(const SettingInfo& s) {
  switch (s.nameId) {
    // Frontlit and lightless variants of a board share one binary (EEGO A4);
    // presence is the I2C probe result from Frontlight.begin(). The slide
    // switch's position owns its bound function (the light at boot too).
#if FREEINK_CAP_FRONTLIGHT
    case StrId::STR_RESTORE_LIGHT_ON_WAKE:
      return !Frontlight.present() || slideSwitchOwnsLight();
#endif
    case StrId::STR_BRIGHTNESS:
    case StrId::STR_FRONTLIGHT:
    case StrId::STR_EDGE_LIGHT_SWIPES:
      return !Frontlight.present();
    case StrId::STR_WARMTH:
      return !Frontlight.present() || !Frontlight.hasColorTemperature();
    // Persisted on every button board, but only the X3/X4 renderer uses it.
    case StrId::STR_SUNLIGHT_FADING_FIX:
      return !CrossPointSettings::fadingFixSupported();
    case StrId::STR_NIGHT_MODE:
      return slideSwitchOwns(CrossPointSettings::SLIDE_SWITCH_NIGHT_MODE);
#if FREEINK_CAP_TOUCH
    case StrId::STR_TOUCH_READER_CONTROLS:
      return slideSwitchOwns(CrossPointSettings::SLIDE_SWITCH_TOUCH_CONTROLS);
#endif
    // Tilt page turn needs an IMU with a gyroscope. A failed probe on one boot
    // must not drop the saved value.
    case StrId::STR_TILT_PAGE_TURN:
      return !halTiltSensor.isAvailable();
    // Clock settings need the RTC, as on the device (ClockSettingsActivity).
    case StrId::STR_CLOCK:
    case StrId::STR_CLOCK_FORMAT:
    case StrId::STR_TIMEZONE:
    case StrId::STR_CLOCK_DST:
    case StrId::STR_CLOCK_IN_HEADER:
    case StrId::STR_CLOCK_SYNCED:
      return !halClock.isAvailable();
    // Hidden on touch boards: the Home button actions (X4 Pro) or the short
    // power click (other touch boards) cover these shortcuts.
    case StrId::STR_LONG_PRESS_MENU:
      return BoardConfig::hasTouch();
    default:
      return false;
  }
}

// Replaces dynamic reader entries with options built on demand; other entries are left unchanged.
inline std::vector<std::string> paragraphIndentOptionLabels() {
  std::vector<std::string> options;
  options.reserve(7);
  options.push_back(I18N.get(StrId::STR_BOOK_S_STYLE));
  for (uint8_t spaces = 0; spaces <= 5; ++spaces) {
    options.push_back(std::to_string(spaces));
  }
  return options;
}

inline SettingInfo buildParagraphIndentSetting() {
  SettingInfo s;
  s.nameId = StrId::STR_PARAGRAPH_INDENTATION;
  s.type = SettingType::ENUM;
  s.enumStringValues = paragraphIndentOptionLabels();
  s.key = "paragraphIndentSpaces";
  s.category = StrId::STR_CAT_READER;
  s.inTextSettings = true;
  s.valueGetter = []() -> uint8_t { return paragraphIndentToMenuIndex(SETTINGS.paragraphIndentSpaces); };
  s.valueSetter = [](uint8_t idx) { SETTINGS.paragraphIndentSpaces = paragraphIndentFromMenuIndex(idx); };
  return s;
}

inline void buildFontOptions(SettingInfo& s, const SdCardFontRegistry* registry) {
  if (s.nameId == StrId::STR_FONT_FAMILY && registry && registry->getFamilyCount() > 0) {
    s = buildFontFamilySetting(registry);
  } else if (s.nameId == StrId::STR_FONT_SIZE) {
    // Unconditional: even with no SD fonts installed the sizes come from the
    // built-in family rather than a fixed Small/Medium/Large/XL enum.
    s = buildFontSizeSetting(registry);
  } else if (s.nameId == StrId::STR_PARAGRAPH_INDENTATION) {
    s = buildParagraphIndentSetting();
  }
}

// Runtime orientation options preserve automatic rotation on IMU devices.
inline SettingInfo buildOrientationSetting() {
  const bool hasImu = halTiltSensor.isAvailable();
  std::vector<StrId> values = {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW, StrId::STR_ORIENTATION_INVERTED,
                               StrId::STR_LANDSCAPE_CCW};
  if (hasImu) values.push_back(StrId::STR_AUTO_ROTATION);
  return SettingInfo::DynamicEnum(
      StrId::STR_ORIENTATION, std::move(values),
      [hasImu]() -> uint8_t {
        return hasImu && SETTINGS.autoRotate ? CrossPointSettings::ORIENTATION_COUNT : SETTINGS.orientation;
      },
      [hasImu](uint8_t selection) {
        if (hasImu && selection == CrossPointSettings::ORIENTATION_COUNT) {
          SETTINGS.autoRotate = 1;
        } else if (selection < CrossPointSettings::ORIENTATION_COUNT) {
          SETTINGS.autoRotate = 0;
          SETTINGS.orientation = selection;
        }
      },
      "orientation", StrId::STR_CAT_READER);
}

// Visits the settings shown on this device in list order, one at a time, for
// callers that need not hold the whole list in memory. Entries whose key
// wants(key) rejects are skipped before their options are built; wants gets
// nullptr for entries without a key (actions). The visited entry is valid only
// during the callback; move from it to keep it.
template <typename Wants, typename Visit>
void forEachSetting(const SdCardFontRegistry* registry, const std::vector<DictionaryEntry>* dictionaries, Wants wants,
                    Visit visit) {
  bool dictionaryPending = dictionaries && !dictionaries->empty();
  const auto visitDictionary = [&] {
    dictionaryPending = false;
    if (!wants(DICTIONARY_SETTING_KEY)) return;
    SettingInfo s = buildDictionarySetting(*dictionaries);
    visit(s);
  };
  auto each = [&](SettingInfo& s) {
    if (isHiddenOnDevice(s)) return;
    if (s.valuePtr == &CrossPointSettings::vocabularyHistoryEnabled) {
      if (!dictionaryPending) return;
      visitDictionary();
    }
    if (dictionaryPending && s.category == StrId::STR_CAT_CONTROLS) visitDictionary();
    const bool isCarousel = s.nameId == StrId::STR_CONTINUE_READING_CAROUSEL;
    if (wants(s.key)) {
      if (s.valuePtr == &CrossPointSettings::orientation) s = buildOrientationSetting();
      buildFontOptions(s, registry);
      visit(s);
    }
    // Keep this device-dependent setting immediately after the carousel and
    // make it available to ?keys=continueReadingBookLimit by itself.
    if (isCarousel && wants("continueReadingBookLimit")) {
      SettingInfo limit = buildContinueReadingLimitSetting();
      visit(limit);
    }
  };
  forEachBaseSetting(each);
  if (dictionaryPending) visitDictionary();
  // The nested reader status-bar configuration is persisted explicitly.
  // Expose its live fields through the same generic web settings API.
  {
    using namespace reader_status_bar;
    constexpr auto category = StrId::STR_CUSTOMISE_STATUS_BAR;
    auto add = [&](StrId label, const char* key, std::initializer_list<StrId> choices, auto getter, auto setter) {
      if (!wants(key)) return;
      auto setting = SettingInfo::DynamicEnum(
          label, std::vector<StrId>(choices), getter,
          [setter](uint8_t value) {
            setter(value);
            SETTINGS.readerStatusBar.preset = Preset::Custom;
          },
          key, category);
      visit(setting);
    };
    struct Placement {
      Item item;
      StrId label;
      const char* key;
    };
    static constexpr Placement fields[] = {
        {Item::Battery, StrId::STR_BATTERY, "readerBarBattery"},
        {Item::Clock, StrId::STR_CLOCK, "readerBarClock"},
        {Item::BookTitle, StrId::STR_SB_BOOK_TITLE, "readerBarBookTitle"},
        {Item::ChapterTitle, StrId::STR_SB_CHAPTER_TITLE, "readerBarChapterTitle"},
        {Item::PageNumbers, StrId::STR_SB_PAGE_NUMBERS, "readerBarPageNumbers"},
        {Item::BookPercent, StrId::STR_BOOK_PROGRESS_PERCENTAGE, "readerBarBookPercent"},
        {Item::ChapterPercent, StrId::STR_SB_CHAPTER_PERCENT, "readerBarChapterPercent"},
        {Item::ChapterNumber, StrId::STR_SB_CHAPTER_NUMBER, "readerBarChapterNumber"},
        {Item::SessionPages, StrId::STR_SB_SESSION_PAGES, "readerBarSessionPages"},
        {Item::ParagraphPages, StrId::STR_SB_PARAGRAPH_PAGES, "readerBarParagraphPages"},
        {Item::ChapterTime, StrId::STR_SB_CHAPTER_TIME, "readerBarChapterTime"},
        {Item::BookTime, StrId::STR_SB_BOOK_TIME, "readerBarBookTime"}};
    if (wants("readerBarPreset")) {
      auto setting = SettingInfo::DynamicEnum(
          StrId::STR_SB_PRESET,
          {StrId::STR_SB_CLASSIC, StrId::STR_SB_BALANCED, StrId::STR_SB_DETAILED, StrId::STR_SB_MINIMAL,
           StrId::STR_SB_IMMERSIVE, StrId::STR_SB_CUSTOM},
          [] { return static_cast<uint8_t>(SETTINGS.readerStatusBar.preset); },
          [](uint8_t value) {
            if (value < static_cast<uint8_t>(Preset::Custom)) {
              const bool enabled = SETTINGS.readerStatusBar.enabled;
              SETTINGS.readerStatusBar = presetConfig(static_cast<Preset>(value));
              SETTINGS.readerStatusBar.enabled = enabled;
            }
          },
          "readerBarPreset", category);
      visit(setting);
    }
    add(
        StrId::STR_SB_TOP_BAR, "readerBarTopText", {StrId::STR_STATE_OFF, StrId::STR_STATE_ON},
        [] { return SETTINGS.readerStatusBar.topText; }, [](uint8_t v) { SETTINGS.readerStatusBar.topText = v != 0; });
    add(
        StrId::STR_SB_BOTTOM_BAR, "readerBarBottomText", {StrId::STR_STATE_OFF, StrId::STR_STATE_ON},
        [] { return SETTINGS.readerStatusBar.bottomText; },
        [](uint8_t v) { SETTINGS.readerStatusBar.bottomText = v != 0; });
    for (const auto& field : fields) {
      if (field.item == Item::Clock && !halClock.isAvailable()) continue;
      add(
          field.label, field.key,
          {StrId::STR_STATE_OFF, StrId::STR_SB_TOP_LEFT, StrId::STR_SB_TOP_CENTER, StrId::STR_SB_TOP_RIGHT,
           StrId::STR_SB_BOTTOM_LEFT, StrId::STR_SB_BOTTOM_CENTER, StrId::STR_SB_BOTTOM_RIGHT},
          [item = field.item] { return static_cast<uint8_t>(SETTINGS.readerStatusBar.position(item)); },
          [item = field.item](uint8_t v) { SETTINGS.readerStatusBar.set(item, static_cast<Position>(v)); });
    }
    add(
        StrId::STR_SB_BOOK_PROGRESS, "readerBarBookEdge", {StrId::STR_STATE_OFF, StrId::STR_TOP, StrId::STR_BOTTOM},
        [] { return static_cast<uint8_t>(SETTINGS.readerStatusBar.bookProgress.edge); },
        [](uint8_t v) { SETTINGS.readerStatusBar.bookProgress.edge = static_cast<Edge>(v); });
    add(
        StrId::STR_SB_CHAPTER_PROGRESS, "readerBarChapterEdge",
        {StrId::STR_STATE_OFF, StrId::STR_TOP, StrId::STR_BOTTOM},
        [] { return static_cast<uint8_t>(SETTINGS.readerStatusBar.chapterProgress.edge); },
        [](uint8_t v) { SETTINGS.readerStatusBar.chapterProgress.edge = static_cast<Edge>(v); });
    add(
        StrId::STR_SB_BOOK_THICKNESS, "readerBarBookThickness",
        {StrId::STR_PROGRESS_BAR_THIN, StrId::STR_PROGRESS_BAR_MEDIUM, StrId::STR_PROGRESS_BAR_THICK},
        [] { return SETTINGS.readerStatusBar.bookProgress.thickness; },
        [](uint8_t v) { SETTINGS.readerStatusBar.bookProgress.thickness = v; });
    add(
        StrId::STR_SB_CHAPTER_THICKNESS, "readerBarChapterThickness",
        {StrId::STR_PROGRESS_BAR_THIN, StrId::STR_PROGRESS_BAR_MEDIUM, StrId::STR_PROGRESS_BAR_THICK},
        [] { return SETTINGS.readerStatusBar.chapterProgress.thickness; },
        [](uint8_t v) { SETTINGS.readerStatusBar.chapterProgress.thickness = v; });
    for (const bool book : {true, false}) {
      const char* key = book ? "readerBarBookOffset" : "readerBarChapterOffset";
      if (!wants(key)) continue;
      auto setting = SettingInfo::DynamicEnum(
          book ? StrId::STR_SB_BOOK_OFFSET : StrId::STR_SB_CHAPTER_OFFSET, {},
          [book] {
            const auto& bar = SETTINGS.readerStatusBar;
            return static_cast<uint8_t>((book ? bar.bookProgress : bar.chapterProgress).offset + maxProgressOffset);
          },
          [book](uint8_t v) {
            auto& bar = SETTINGS.readerStatusBar;
            (book ? bar.bookProgress : bar.chapterProgress).offset = static_cast<int>(v) - maxProgressOffset;
            bar.preset = Preset::Custom;
          },
          key, category);
      setting.enumStringValues.assign(std::begin(progressOffsetLabels), std::end(progressOffsetLabels));
      visit(setting);
    }
    add(
        StrId::STR_SB_CHAPTER_MARKERS, "readerBarChapterMarkers", {StrId::STR_STATE_OFF, StrId::STR_STATE_ON},
        [] { return SETTINGS.readerStatusBar.chapterMarkers; },
        [](uint8_t v) { SETTINGS.readerStatusBar.chapterMarkers = v != 0; });
    if (wants("readerBarChapterMarkerWidth")) {
      auto setting = SettingInfo::DynamicEnum(
          StrId::STR_SB_CHAPTER_MARKER_WIDTH, {},
          [] { return static_cast<uint8_t>(SETTINGS.readerStatusBar.chapterMarkerWidth - 1); },
          [](uint8_t v) {
            SETTINGS.readerStatusBar.chapterMarkerWidth = std::clamp<int>(v + 1, 1, maxChapterMarkerWidth);
            SETTINGS.readerStatusBar.preset = Preset::Custom;
          },
          "readerBarChapterMarkerWidth", category);
      setting.enumStringValues.assign(std::begin(chapterMarkerWidthLabels), std::end(chapterMarkerWidthLabels));
      visit(setting);
    }
    add(
        StrId::STR_SB_FONT_SIZE, "readerBarFont", {StrId::STR_SB_SMALL, StrId::STR_SB_MEDIUM, StrId::STR_SB_LARGE},
        [] { return SETTINGS.readerStatusBar.fontSize; }, [](uint8_t v) { SETTINGS.readerStatusBar.fontSize = v; });
    for (const bool top : {true, false}) {
      const char* key = top ? "readerBarTopTextOffset" : "readerBarBottomTextOffset";
      if (!wants(key)) continue;
      auto setting = SettingInfo::DynamicEnum(
          top ? StrId::STR_SB_TOP_TEXT_OFFSET : StrId::STR_SB_BOTTOM_TEXT_OFFSET, {},
          [top] {
            const auto& bar = SETTINGS.readerStatusBar;
            return static_cast<uint8_t>(textOffsetIndex(top ? bar.topTextOffset : bar.bottomTextOffset));
          },
          [top](uint8_t v) {
            auto& bar = SETTINGS.readerStatusBar;
            (top ? bar.topTextOffset : bar.bottomTextOffset) = textOffsetFromIndex(v);
            bar.preset = Preset::Custom;
          },
          key, category);
      setting.enumStringValues.assign(std::begin(textOffsetLabels), std::end(textOffsetLabels));
      visit(setting);
    }
    add(
        StrId::STR_SB_SEPARATOR, "readerBarSeparator", {StrId::STR_NONE_OPT, StrId::STR_SB_DOT, StrId::STR_SB_LINE},
        [] { return static_cast<uint8_t>(SETTINGS.readerStatusBar.separator); },
        [](uint8_t v) { SETTINGS.readerStatusBar.separator = static_cast<Separator>(v); });
    add(
        StrId::STR_SB_TITLE_OVERFLOW, "readerBarOverflow", {StrId::STR_SB_TRUNCATE, StrId::STR_SB_WRAP},
        [] { return static_cast<uint8_t>(SETTINGS.readerStatusBar.titleOverflow); },
        [](uint8_t v) { SETTINGS.readerStatusBar.titleOverflow = static_cast<TitleOverflow>(v); });
  }
}

// UI callers own the list for runtime filtering and font/dictionary options.
inline std::vector<SettingInfo> getSettingsList(const SdCardFontRegistry* registry = nullptr,
                                                const std::vector<DictionaryEntry>* dictionaries = nullptr) {
  std::vector<SettingInfo> v;
  // Room for every base entry and the dictionary, so the list never reallocates.
  v.reserve(countBaseSettings() + 29 + (dictionaries && !dictionaries->empty() ? 1 : 0));
  forEachSetting(
      registry, dictionaries, [](const char*) { return true; }, [&v](SettingInfo& s) { v.push_back(std::move(s)); });
  return v;
}
