#pragma once

// Saved read-aloud choices (CROSSPOINT_TTS), stored as the "readAloud" object in settings.json.
// Missing or invalid values keep the defaults. Read Aloud (the voice) and the book's narration keep
// their own speed and highlight.

#include <ArduinoJson.h>
#include <PcmPipeline.h>
#include <ReadAloudSpeed.h>

#include <cstdint>

namespace readaloud {

// Preserve original stored narrator values for the six retained models.
enum class VoiceChoice : uint8_t { Emma = 1, Sofia = 5, Isabella = 10, Maya = 7, Hana = 8, Lily = 12 };
inline constexpr VoiceChoice VOICE_CHOICES[] = {VoiceChoice::Emma, VoiceChoice::Sofia, VoiceChoice::Isabella,
                                               VoiceChoice::Maya, VoiceChoice::Hana, VoiceChoice::Lily};
inline constexpr VoiceChoice normalizeVoiceChoice(uint8_t value) {
  for (const auto choice : VOICE_CHOICES)
    if (static_cast<uint8_t>(choice) == value) return choice;
  return VoiceChoice::Emma;
}

// Saved in settings.json as its number: never renumber. 0-2 shipped in 2.0.0-echo.2, where 1 was the
// only shade; new styles go at the end.
enum class HighlightStyle : uint8_t { Underline = 0, ShadeDark = 1, Off = 2, ShadeLight = 3, ShadeMedium = 4 };
inline constexpr uint8_t HIGHLIGHT_STYLE_COUNT = 5;
static_assert(static_cast<uint8_t>(HighlightStyle::ShadeMedium) + 1 == HIGHLIGHT_STYLE_COUNT, "readJson range");

// Who reads the book: the voice (Read Aloud) or the book's own narration.
enum class Feature : uint8_t { Voice, Narration };

struct ReadAloudSettings {
  VoiceChoice voiceChoice = VoiceChoice::Emma;
  uint8_t speedIndex = audiobook::DEFAULT_SPEED_INDEX;   // the voice's, into audiobook::PLAYBACK_SPEEDS
  uint8_t cores = 2;                                     // 1 or 2
  HighlightStyle highlight = HighlightStyle::Underline;  // the voice's
  uint8_t narrationSpeedIndex = audiobook::DEFAULT_SPEED_INDEX;
  HighlightStyle narrationHighlight = HighlightStyle::Underline;

  bool operator==(const ReadAloudSettings&) const = default;
};

// The feature a start that names none uses (the control center's Play): the one started last in this book
// while it can still play, else the book's narration when it plays, else the voice.
constexpr Feature defaultFeature(const bool started, const Feature lastStarted, const bool narrationPlays) {
  if (started && lastStarted == Feature::Voice) return Feature::Voice;
  return narrationPlays ? Feature::Narration : Feature::Voice;
}

inline uint8_t speedFor(const ReadAloudSettings& s, const Feature feature) {
  return feature == Feature::Narration ? s.narrationSpeedIndex : s.speedIndex;
}
inline HighlightStyle highlightFor(const ReadAloudSettings& s, const Feature feature) {
  return feature == Feature::Narration ? s.narrationHighlight : s.highlight;
}

inline void writeJson(const ReadAloudSettings& s, JsonDocument& doc) {
  JsonObject obj = doc["readAloud"].to<JsonObject>();
  obj["enabled"] = true;  // firmware from before the panels offers Read Aloud only when enabled
  obj["voice"] = static_cast<uint8_t>(s.voiceChoice);
  obj["size"] = 1;  // Medium for compatibility with older firmware; no size setting.
  const uint8_t index = s.speedIndex < audiobook::PLAYBACK_SPEED_COUNT ? s.speedIndex : audiobook::DEFAULT_SPEED_INDEX;
  obj["method"] = static_cast<uint8_t>(automaticMethod(audiobook::PLAYBACK_SPEEDS[index]));  // older firmware
  obj["speed"] = s.speedIndex;
  obj["cores"] = s.cores;
  obj["highlight"] = static_cast<uint8_t>(s.highlight);
  obj["narrationSpeed"] = s.narrationSpeedIndex;
  obj["narrationHighlight"] = static_cast<uint8_t>(s.narrationHighlight);
}

inline void readJson(ReadAloudSettings& s, JsonVariantConst doc) {
  const JsonVariantConst obj = doc["readAloud"];
  if (obj.isNull()) return;
  const uint8_t voice = obj["voice"] | static_cast<uint8_t>(s.voiceChoice);
  s.voiceChoice = normalizeVoiceChoice(voice);
  const uint8_t speed = obj["speed"] | s.speedIndex;
  if (speed < audiobook::PLAYBACK_SPEED_COUNT) s.speedIndex = speed;
  const uint8_t cores = obj["cores"] | s.cores;
  if (cores == 1 || cores == 2) s.cores = cores;
  const uint8_t highlight = obj["highlight"] | static_cast<uint8_t>(s.highlight);
  if (highlight < HIGHLIGHT_STYLE_COUNT) s.highlight = static_cast<HighlightStyle>(highlight);
  // Saved before the narration had its own: it read at the voice's speed and highlight.
  const uint8_t narrationSpeed = obj["narrationSpeed"] | s.speedIndex;
  if (narrationSpeed < audiobook::PLAYBACK_SPEED_COUNT) s.narrationSpeedIndex = narrationSpeed;
  const uint8_t narrationHighlight = obj["narrationHighlight"] | static_cast<uint8_t>(s.highlight);
  if (narrationHighlight < HIGHLIGHT_STYLE_COUNT)
    s.narrationHighlight = static_cast<HighlightStyle>(narrationHighlight);
}

}  // namespace readaloud
