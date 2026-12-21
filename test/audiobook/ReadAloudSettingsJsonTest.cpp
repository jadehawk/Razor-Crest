// The saved read-aloud choices: each feature's speed and highlight, the carry-over from settings saved
// before the narration had its own, settings.json round trips, equality, and the feature the control
// center's Play starts.
#include <ArduinoJson.h>
#include <ReadAloudSettings.h>
#include <gtest/gtest.h>

#include <string>

namespace {

using readaloud::Feature;
using readaloud::HighlightStyle;
using readaloud::ReadAloudSettings;

ReadAloudSettings fromJson(const char* json) {
  JsonDocument doc;
  EXPECT_FALSE(deserializeJson(doc, json));
  ReadAloudSettings s;
  readaloud::readJson(s, doc.as<JsonVariantConst>());
  return s;
}

}  // namespace

TEST(ReadAloudSettingsJsonTest, EachFeatureKeepsItsSpeedAndHighlight) {
  ReadAloudSettings s;
  s.speedIndex = 2;
  s.highlight = HighlightStyle::ShadeDark;
  s.narrationSpeedIndex = 4;
  s.narrationHighlight = HighlightStyle::Off;
  EXPECT_EQ(readaloud::speedFor(s, Feature::Voice), 2);
  EXPECT_EQ(readaloud::speedFor(s, Feature::Narration), 4);
  EXPECT_EQ(readaloud::highlightFor(s, Feature::Voice), HighlightStyle::ShadeDark);
  EXPECT_EQ(readaloud::highlightFor(s, Feature::Narration), HighlightStyle::Off);
}

TEST(ReadAloudSettingsJsonTest, ARoundTripKeepsEveryChoice) {
  ReadAloudSettings saved;
  saved.voiceChoice = readaloud::VoiceChoice::Sofia;
  saved.speedIndex = 3;
  saved.cores = 1;
  saved.highlight = HighlightStyle::ShadeLight;
  saved.narrationSpeedIndex = 0;
  saved.narrationHighlight = HighlightStyle::ShadeMedium;
  JsonDocument doc;
  readaloud::writeJson(saved, doc);
  std::string json;
  serializeJson(doc, json);

  const ReadAloudSettings loaded = fromJson(json.c_str());
  EXPECT_EQ(loaded.voiceChoice, saved.voiceChoice);
  EXPECT_EQ(doc["readAloud"]["size"].as<int>(), 1);
  EXPECT_EQ(loaded.speedIndex, saved.speedIndex);
  EXPECT_EQ(loaded.cores, saved.cores);
  EXPECT_EQ(loaded.highlight, saved.highlight);
  EXPECT_EQ(loaded.narrationSpeedIndex, saved.narrationSpeedIndex);
  EXPECT_EQ(loaded.narrationHighlight, saved.narrationHighlight);
}

// Settings saved before the narration had its own: it read at the voice's speed and highlight, and still does.
TEST(ReadAloudSettingsJsonTest, TheNarrationTakesTheVoicesChoicesWhenItHasNone) {
  const ReadAloudSettings s = fromJson(R"({"readAloud":{"speed":3,"highlight":1}})");
  EXPECT_EQ(s.narrationSpeedIndex, 3);
  EXPECT_EQ(s.narrationHighlight, HighlightStyle::ShadeDark);
}

TEST(ReadAloudSettingsJsonTest, TheNarrationsOwnChoicesWin) {
  const ReadAloudSettings s =
      fromJson(R"({"readAloud":{"speed":3,"highlight":1,"narrationSpeed":0,"narrationHighlight":2}})");
  EXPECT_EQ(s.speedIndex, 3);
  EXPECT_EQ(s.narrationSpeedIndex, 0);
  EXPECT_EQ(s.narrationHighlight, HighlightStyle::Off);
}

TEST(ReadAloudSettingsJsonTest, OutOfRangeValuesKeepWhatWasThere) {
  const ReadAloudSettings defaults;
  const ReadAloudSettings s = fromJson(R"({"readAloud":{"narrationSpeed":200,"narrationHighlight":99}})");
  EXPECT_EQ(s.narrationSpeedIndex, defaults.speedIndex);
  EXPECT_EQ(s.narrationHighlight, defaults.highlight);
}

TEST(ReadAloudSettingsJsonTest, NoReadAloudObjectKeepsTheDefaults) {
  const ReadAloudSettings defaults;
  const ReadAloudSettings s = fromJson(R"({"other":1})");
  EXPECT_EQ(s.narrationSpeedIndex, defaults.narrationSpeedIndex);
  EXPECT_EQ(s.narrationHighlight, defaults.narrationHighlight);
}

// Firmware from before the panels (a revert) offers Read Aloud only when "enabled" is true.
TEST(ReadAloudSettingsJsonTest, EnabledIsAlwaysWrittenForOlderFirmware) {
  JsonDocument doc;
  readaloud::writeJson(ReadAloudSettings{}, doc);
  EXPECT_TRUE(doc["readAloud"]["enabled"].is<bool>());
  EXPECT_TRUE(doc["readAloud"]["enabled"].as<bool>());
}

// The control center's Play names no feature.
TEST(ReadAloudFeatureTest, WithNoStartTheNarrationWhenItPlaysElseTheVoice) {
  EXPECT_EQ(readaloud::defaultFeature(false, Feature::Voice, true), Feature::Narration);
  EXPECT_EQ(readaloud::defaultFeature(false, Feature::Voice, false), Feature::Voice);
}

TEST(ReadAloudFeatureTest, TheFeatureStartedLastWhileItCanPlay) {
  EXPECT_EQ(readaloud::defaultFeature(true, Feature::Voice, true), Feature::Voice);
  EXPECT_EQ(readaloud::defaultFeature(true, Feature::Narration, true), Feature::Narration);
}

// The narration's audio turned out not to play: the voice, never the same failure again.
TEST(ReadAloudFeatureTest, ANarrationThatNoLongerPlaysGivesTheVoice) {
  EXPECT_EQ(readaloud::defaultFeature(true, Feature::Narration, false), Feature::Voice);
}

// The panel saves settings.json only when a choice changed.
TEST(ReadAloudSettingsJsonTest, EqualityNoticesEachFeaturesChoices) {
  const ReadAloudSettings base;
  ReadAloudSettings changed = base;
  EXPECT_TRUE(changed == base);
  changed.narrationSpeedIndex = 4;
  EXPECT_FALSE(changed == base);
  changed = base;
  changed.highlight = HighlightStyle::Off;
  EXPECT_FALSE(changed == base);
}

TEST(ReadAloudSettingsJsonTest, LegacyNarratorValuesMigrate) {
  using readaloud::VoiceChoice;
  EXPECT_EQ(fromJson(R"({"readAloud":{"voice":0,"size":0}})").voiceChoice, VoiceChoice::Emma);
  EXPECT_EQ(fromJson(R"({"readAloud":{"voice":5,"size":0}})").voiceChoice, VoiceChoice::Sofia);
  EXPECT_EQ(fromJson(R"({"readAloud":{"voice":10}})").voiceChoice, VoiceChoice::Isabella);
  EXPECT_EQ(fromJson(R"({"readAloud":{"voice":7}})").voiceChoice, VoiceChoice::Maya);
  EXPECT_EQ(fromJson(R"({"readAloud":{"voice":8}})").voiceChoice, VoiceChoice::Hana);
  EXPECT_EQ(fromJson(R"({"readAloud":{"voice":12}})").voiceChoice, VoiceChoice::Lily);
  EXPECT_EQ(fromJson(R"({"readAloud":{"voice":4}})").voiceChoice, VoiceChoice::Emma);
}
