#include "MediaOverlay.h"

#include <FsHelpers.h>

namespace mediaoverlay {

namespace {

bool isDigit(const char c) { return c >= '0' && c <= '9'; }

std::string_view trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r')) {
    s.remove_suffix(1);
  }
  return s;
}

// Digits, then an optional fraction, as thousandths of a unit. False on anything else.
bool parseDecimal(std::string_view s, uint64_t& whole, uint32_t& thousandths) {
  if (s.empty()) return false;
  size_t i = 0;
  whole = 0;
  while (i < s.size() && isDigit(s[i])) {
    whole = whole * 10 + static_cast<uint64_t>(s[i] - '0');
    if (whole > UINT32_MAX) return false;
    ++i;
  }
  const bool haveWhole = i > 0;
  thousandths = 0;
  if (i < s.size() && s[i] == '.') {
    ++i;
    uint32_t scale = 100;
    const size_t fractionStart = i;
    while (i < s.size() && isDigit(s[i])) {
      thousandths += static_cast<uint32_t>(s[i] - '0') * scale;
      scale /= 10;
      ++i;
    }
    if (i == fractionStart) return false;
  } else if (!haveWhole) {
    return false;
  }
  return i == s.size();
}

bool twoDigits(std::string_view s, uint32_t& value) {
  if (s.size() != 2 || !isDigit(s[0]) || !isDigit(s[1])) return false;
  value = static_cast<uint32_t>((s[0] - '0') * 10 + (s[1] - '0'));
  return value < 60;
}

bool store(const uint64_t total, uint32_t& ms) {
  if (total >= CLIP_TO_END) return false;
  ms = static_cast<uint32_t>(total);
  return true;
}

}  // namespace

bool parseClockValue(std::string_view text, uint32_t& ms) {
  const std::string_view s = trim(text);
  if (s.empty()) return false;

  const size_t firstColon = s.find(':');
  if (firstColon != std::string_view::npos) {
    // Full clock "h:mm:ss[.f]" or partial clock "mm:ss[.f]".
    const size_t secondColon = s.find(':', firstColon + 1);
    uint64_t hours = 0;
    uint32_t minutes = 0;
    std::string_view secondsPart;
    if (secondColon != std::string_view::npos) {
      uint32_t unused = 0;
      if (!parseDecimal(s.substr(0, firstColon), hours, unused) ||
          s.substr(0, firstColon).find('.') != std::string_view::npos) {
        return false;
      }
      if (!twoDigits(s.substr(firstColon + 1, secondColon - firstColon - 1), minutes)) return false;
      secondsPart = s.substr(secondColon + 1);
    } else {
      if (!twoDigits(s.substr(0, firstColon), minutes)) return false;
      secondsPart = s.substr(firstColon + 1);
    }
    // Seconds are two digits before an optional fraction.
    const size_t dot = secondsPart.find('.');
    uint32_t seconds = 0;
    if (!twoDigits(secondsPart.substr(0, dot), seconds)) return false;
    uint32_t thousandths = 0;
    if (dot != std::string_view::npos) {
      uint64_t zero = 0;
      if (!parseDecimal(secondsPart.substr(dot), zero, thousandths)) return false;
    }
    return store(((hours * 60 + minutes) * 60 + seconds) * 1000 + thousandths, ms);
  }

  // Timecount: a number with an optional unit.
  size_t unitAt = s.size();
  while (unitAt > 0 && !isDigit(s[unitAt - 1]) && s[unitAt - 1] != '.') --unitAt;
  const std::string_view number = s.substr(0, unitAt);
  const std::string_view unit = s.substr(unitAt);
  uint64_t whole = 0;
  uint32_t thousandths = 0;
  if (!parseDecimal(number, whole, thousandths)) return false;
  uint64_t total = 0;
  if (unit.empty() || unit == "s") {
    total = whole * 1000 + thousandths;
  } else if (unit == "ms") {
    total = whole + (thousandths >= 500 ? 1 : 0);
  } else if (unit == "min") {
    total = whole * 60000 + thousandths * 60;
  } else if (unit == "h") {
    total = whole * 3600000 + static_cast<uint64_t>(thousandths) * 3600;
  } else {
    return false;
  }
  return store(total, ms);
}

std::string resolveHref(const std::string& fromPath, std::string_view href, std::string* fragment) {
  const size_t hash = href.find('#');
  if (fragment) fragment->assign(hash == std::string_view::npos ? std::string_view{} : href.substr(hash + 1));
  const std::string_view path = href.substr(0, hash);
  if (path.empty()) return fromPath;  // "#id" names the file itself
  const size_t slash = fromPath.find_last_of('/');
  std::string joined = slash == std::string::npos ? std::string{} : fromPath.substr(0, slash + 1);
  joined.append(path.data(), path.size());
  return FsHelpers::normalisePath(FsHelpers::decodeUriEscapes(joined));
}

bool followsOn(const Clip& a, const Clip& b, const bool sameChapter) {
  if (a.track != b.track || a.endMs == CLIP_TO_END || b.beginMs < a.endMs) return false;
  return sameChapter || b.beginMs - a.endMs <= MAX_CHAPTER_GAP_MS;
}

ClipStep planClip(const Clip* prev, const bool prevSameChapter, const Clip& cur, const Clip* next,
                  const bool nextSameChapter) {
  ClipStep step;
  step.seek = !prev || !followsOn(*prev, cur, prevSameChapter);
  step.playUntilMs = next && followsOn(cur, *next, nextSameChapter) ? next->beginMs : cur.endMs;
  return step;
}

uint32_t clipAtOffset(const Clip* clips, const uint32_t count, const uint32_t offset) {
  for (uint32_t i = 0; i < count; ++i) {
    if (clips[i].end > offset || clips[i].start >= offset) return i;
  }
  return count;
}

}  // namespace mediaoverlay
