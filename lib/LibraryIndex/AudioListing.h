#pragma once
#include <string_view>

namespace library {
inline bool audioFile(std::string_view path) {
  if (path.size() < 4 || path[path.size()-4] != '.') return false;
  const auto ext = path.substr(path.size()-3);
  return (ext[0] | 32) == 'm' &&
         (((ext[1] | 32) == 'p' && (ext[2] == '3' || ext[2] == '4')) ||
          (ext[1] == '4' && ((ext[2] | 32) == 'a' || (ext[2] | 32) == 'b')));
}
inline bool (*audioPreference)() = nullptr;
inline bool listAudio() { return audioPreference && audioPreference(); }
inline bool audioVisible(bool enabled, bool listed, bool home) {
  return enabled && (home || listed);
}
}
