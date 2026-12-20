#pragma once
#include <string>
#include <cstdint>

namespace audiobookcache {
// FAT filenames are case-insensitive. Probe only these names in the same directory.
template<class Visit>
void externalCovers(const std::string& path, Visit visit) {
  const auto directory = path.substr(0, path.find_last_of('/') + 1);
  const auto stem = path.substr(0, path.find_last_of('.'));
  for (const auto& base : {stem, directory + "cover", directory + "folder"}) {
    for (const char* ext : {".jpg", ".jpeg", ".png"}) {
      if (visit(base + ext)) return;
    }
  }
}

inline uint64_t fingerprint(const std::string& path, uint64_t size, uint32_t time) {
  uint64_t hash = 14695981039346656037ULL;
  for (unsigned char c : path) hash = (hash ^ c) * 1099511628211ULL;
  return ((hash ^ size) * 1099511628211ULL) ^ time;
}
}
