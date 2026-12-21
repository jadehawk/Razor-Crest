#pragma once
#if CROSSPOINT_TTS
#include <HalStorage.h>
#include <cstddef>
#include <cstdint>
#include "ReadAloudSettings.h"

namespace readaloud {
// Runtime IDs are array indexes; persisted VoiceChoice values remain stable.
enum class VoiceId : uint8_t { Emma, Sofia, Isabella, Maya, Hana, Lily };
inline constexpr uint8_t VOICE_COUNT = 6;
struct VoiceInfo {
  const char* file;
  const char* mode;
  const char* label;
  const char* aux;
  float calibration;
  float gainDb;
};
inline constexpr VoiceInfo VOICES[VOICE_COUNT] = {
    {"/.voices/Emma.vtts", "en", "Emma", nullptr, 1.47f, 11.00f},
    {"/.voices/Sofia.vtts", "es", "Sofia", nullptr, 1.00f, 0.00f},
    {"/.voices/Isabella.vtts", "pt", "Isabella", nullptr, 1.00f, 0.00f},
    {"/.voices/Maya.vtts", "id", "Maya", nullptr, 1.00f, 0.00f},
    {"/.voices/Hana.vtts", "ja", "Hana", "/.voices/data/ja_lex.bin", 1.00f, 0.00f},
    {"/.voices/Lily.vtts", "zh", "Lily", "/.voices/data/zh_lex.bin", 1.00f, 0.00f},
};
static_assert(VOICE_COUNT == sizeof(VOICE_CHOICES)/sizeof(VOICE_CHOICES[0]));
inline constexpr bool voiceEnabled(VoiceId id) {
  return static_cast<uint8_t>(id) < VOICE_COUNT;
}
inline constexpr const VoiceInfo& voiceInfo(VoiceId id) {
  return VOICES[voiceEnabled(id) ? static_cast<uint8_t>(id) : 0];
}
inline const char* voicePath(VoiceId id) { return voiceInfo(id).file; }
inline constexpr const char* englishLexPath() { return "/.voices/data/lex_en.bin"; }
inline const char* voiceAuxPath(VoiceId id) { return voiceInfo(id).aux; }
inline constexpr size_t MAX_VOICE_AUX_BYTES = 1024 * 1024;
inline constexpr VoiceId voiceForChoice(VoiceChoice choice) {
  for (uint8_t i = 0; i < VOICE_COUNT; ++i)
    if (VOICE_CHOICES[i] == choice) return static_cast<VoiceId>(i);
  return VoiceId::Emma;
}
inline bool voiceInstalled(VoiceId id) {
  const char* aux = voiceAuxPath(id);
  return voiceEnabled(id) && Storage.exists(voicePath(id)) && Storage.exists(englishLexPath()) &&
         (!aux || Storage.exists(aux));
}
// If a selected file is removed, use the first installed narrator without changing the saved preference.
inline VoiceId installedVoice(VoiceChoice choice) {
  const auto selected = voiceForChoice(choice);
  if (voiceInstalled(selected)) return selected;
  for (uint8_t i = 0; i < VOICE_COUNT; ++i)
    if (voiceInstalled(static_cast<VoiceId>(i))) return static_cast<VoiceId>(i);
  return VoiceId::Emma;  // existing missing-file error path
}
inline const char* choiceLabel(VoiceChoice choice) { return voiceInfo(voiceForChoice(choice)).label; }
}
#endif
