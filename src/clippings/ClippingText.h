#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace clippingText {
inline bool hasVisibleText(const char* text) {
  if (!text) return false;
  for (const auto* p = reinterpret_cast<const uint8_t*>(text); *p != 0; ++p) {
    if (*p > ' ') return true;
  }
  return false;
}

inline bool hasEmSpacePrefix(const char* text) {
  return text && static_cast<uint8_t>(text[0]) == 0xE2 && static_cast<uint8_t>(text[1]) == 0x80 &&
         static_cast<uint8_t>(text[2]) == 0x83;
}

inline const char* cleanWordStart(const char* text) {
  if (!text) return "";
  if (hasEmSpacePrefix(text)) text += 3;
  while (*text != '\0' && (*text == ' ' || *text == '\r' || *text == '\n' || *text == '\t' ||
                           (static_cast<uint8_t>(text[0]) == 0xC2 && static_cast<uint8_t>(text[1]) == 0xA0))) {
    text += static_cast<uint8_t>(text[0]) == 0xC2 ? 2 : 1;
  }
  return text;
}

// Separator to place before a word: '\n' at a paragraph start, ' ' at a word gap, else '\0'.
// Known source offsets decide the gap; otherwise the caller's visual test does.
inline char separatorBefore(const uint32_t previousEnd, const uint32_t currentStart, const bool paragraphStart,
                            const bool visuallySeparated) {
  if (paragraphStart) return '\n';
  const bool sourceKnown = previousEnd != UINT32_MAX && currentStart != UINT32_MAX;
  const bool separated = sourceKnown ? currentStart > previousEnd : visuallySeparated;
  return separated ? ' ' : '\0';
}

// Rendered discretionary hyphens have no source codepoint; literal hyphens do.
inline bool append(std::string& text, std::string_view word, const char separator, const size_t limit,
                   const bool discretionaryHyphen = false) {
  if (discretionaryHyphen && !word.empty() && word.back() == '-') {
    word.remove_suffix(1);
  }
  const bool addSeparator = !text.empty() && separator != '\0';
  if (text.size() + word.size() + addSeparator > limit) return false;
  if (addSeparator) text.push_back(separator);
  text.append(word);
  return true;
}
}  // namespace clippingText
