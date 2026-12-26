#!/usr/bin/env python3
"""Guard Razor-Crest settings through upstream's visitor-based list refactor."""
from pathlib import Path
import re

root = Path(__file__).resolve().parents[1]
settings = (root / "src/SettingsList.cpp").read_text(encoding="utf-8")
storage = (root / "src/CrossPointSettings.cpp").read_text(encoding="utf-8")
settings_screen = (root / "src/activities/settings/SettingsActivity.cpp").read_text(encoding="utf-8")
header = (root / "src/SettingsList.h").read_text(encoding="utf-8")

# The entries must be part of the shared visitor, not only a temporary UI list.
visitor = settings.split("constexpr SettingDef SETTINGS_TABLE[] = {", 1)[1].split("};", 1)[0]
sleep_screen = visitor.index('StrId::STR_SLEEP_SCREEN, &S::sleepScreen')
timer = visitor.index('StrId::STR_TIMED_SLEEP_SCREEN_REFRESH, &S::timedSleepScreenRefresh')
sleep_cover = visitor.index('StrId::STR_SLEEP_COVER_MODE, &S::sleepScreenCoverMode')
assert sleep_screen < timer < sleep_cover, "Timed refresh missing from Display menu ordering"
assert '#if !FREEINK_DEVICE_METALIO_EINK4' in visitor[sleep_screen:timer]
assert '"timedSleepScreenRefresh", StrId::STR_CAT_DISPLAY' in visitor[timer:sleep_cover]
expected_labels = (
    'STR_STATE_OFF', 'STR_1_MINUTE', 'STR_15_MINUTES', 'STR_30_MINUTES',
    'STR_1_HOUR', 'STR_3_HOURS', 'STR_6_HOURS', 'STR_12_HOURS', 'STR_24_HOURS'
)
timer_entry = visitor[timer:sleep_cover]
labels_only = timer_entry.split("LABELS<", 1)[1].split(">", 1)[0]
assert tuple(re.findall(r"StrId::(STR_[A-Z0-9_]+)", labels_only)) == expected_labels
assert visitor.count('"timedSleepScreenRefresh"') == 1

for label, field, key in (
    ("STR_PLUGIN_SYSTEM", "pluginsEnabled", "pluginsEnabled"),
    ("STR_PLUGIN_HUB", "pluginHubPromptHidden", "pluginHubPromptHidden"),
):
    expected = f'StrId::{label}, &S::{field}, "{key}"'
    assert expected in visitor, f"Missing saved descriptor: {expected}"
    assert visitor.count(f'"{key}"') == 1, f"Duplicate saved key: {key}"
assert 'WEB_HIDDEN' in visitor[visitor.index('"pluginsEnabled"'):visitor.index('"pluginHubPromptHidden"')]
assert 'SettingsSection::Network, StrId::STR_PLUGINS, SettingAction::Plugins' in settings_screen
assert 'SETTINGS.pluginsEnabled' in settings_screen and 'SETTINGS.saveToFile()' in settings_screen
assert 'pluginevents::refreshSubscriptions()' in settings_screen
assert 'SettingAction::Advanced' not in settings_screen

# Both the serializer and deserializer must use the same visitor.
assert storage.count("forEachBaseSetting(visit);") == 2
assert "forEachBaseSetting(SettingVisitor visit, void* context)" in header
assert "for (const SettingDef& d : SETTINGS_TABLE)" in settings.split("void forEachBaseSetting(", 1)[1]
assert "std::count_if(std::begin(SETTINGS_TABLE), std::end(SETTINGS_TABLE), isOnBoard)" in settings
assert "forEachSetting(" in header
assert "s = buildOrientationSetting()" in header
assert 'isCarousel && wants("continueReadingBookLimit")' in header
# Reserve space for the carousel limit plus all dynamic reader-bar descriptors.
reader_fields = header.split("// The nested reader status-bar configuration", 1)[1].split("// UI callers own", 1)[0]
placement_count = len(re.findall(r'\{Item::\w+, StrId::\w+, "readerBar\w+"\}', reader_fields))
direct_count = len(re.findall(r'\badd\(\s*StrId::STR_SB_', reader_fields))
individual_count = len(re.findall(r'if \(wants\("readerBar\w+"\)\)', reader_fields))
paired_count = 2 * len(re.findall(r'for \(const bool \w+ : \{true, false\}\)', reader_fields))
reserve = re.search(r"v\.reserve\(countBaseSettings\(\) \+ (\d+) \+", header)
assert reserve and int(reserve.group(1)) >= 1 + placement_count + direct_count + individual_count + paired_count
assert placement_count == 12
assert '"readerBarTopTextOffset"' in reader_fields and '"readerBarBottomTextOffset"' in reader_fields
assert "static const std::vector<SettingInfo> baseList" not in settings
vocab_entry = visitor.index("StrId::STR_SAVE_VOCABULARY_LOOKUPS")
assert vocab_entry < visitor.index("// --- Controls ---")
assert re.search(r'"vocabularyHistoryEnabled",\s*StrId::STR_CAT_READER', visitor[vocab_entry:])
assert "s.valuePtr == &CrossPointSettings::vocabularyHistoryEnabled" in header
assert "if (!dictionaryPending) return;" in header
assert "visitDictionary();" in header[header.index("if (!dictionaryPending) return;"):]
assert "uint8_t vocabularyHistoryEnabled = 1;" in (root / "src/CrossPointSettings.h").read_text(encoding="utf-8")
assert "SETTINGS.vocabularyHistoryEnabled &&" in (
    root / "src/activities/reader/DictionaryWordSelectActivity.cpp"
).read_text(encoding="utf-8")
print("Razor-Crest settings visitor: timed refresh, plugin keys, vocabulary toggle, persistence PASS")
