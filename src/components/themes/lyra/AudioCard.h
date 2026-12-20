#pragma once
#include <algorithm>
#include <string>

namespace lyraCard {
constexpr int audioSide(int height, int available) {
  return std::min(height * 2 / 3, available * 2 / 5);
}

inline std::string cleanTitle(const std::string& title, const std::string& author) {
  if (author.empty()) return title;
  const auto prefix = author + " - ";
  if (title.size() > prefix.size() && title.compare(0,prefix.size(),prefix)==0)
    return title.substr(prefix.size());
  return title;
}

constexpr bool chapterFits(int height, int used, int lineHeight) {
  return used + lineHeight + 12 <= height;
}
}
