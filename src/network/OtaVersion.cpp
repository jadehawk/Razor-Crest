#include "OtaVersion.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

namespace {

bool readDecimal(const char*& p, unsigned& out, const unsigned limit) {
  if (*p < '0' || *p > '9') return false;
  unsigned value = 0;
  do {
    const auto digit = static_cast<unsigned>(*p - '0');
    if (value > (limit - digit) / 10) return false;
    value = value * 10 + digit;
    ++p;
  } while (*p >= '0' && *p <= '9');
  out = value;
  return true;
}

bool readVersionTriple(const char*& p, int& major, int& minor, int& patch) {
  constexpr unsigned limit = 999999;
  unsigned parts[3] = {};
  for (unsigned i = 0; i < 3; ++i) {
    if (i != 0) {
      if (*p != '.') return false;
      ++p;
    }
    if (!readDecimal(p, parts[i], limit)) return false;
  }
  major = static_cast<int>(parts[0]);
  minor = static_cast<int>(parts[1]);
  patch = static_cast<int>(parts[2]);
  return true;
}

// Keep recognizing the original RC.-prefixed Nightlies during migration.
const char* versionStart(const char* value) {
  if (value == nullptr) return "";
  if (strncmp(value, "rn-v", 4) == 0) return value + 4;
  if (strncmp(value, "RC.", 3) == 0) return value;
  while (*value != '\0' && (*value < '0' || *value > '9')) ++value;
  return value;
}

bool parseNightlyCommit(const char* label, char (&commit)[41]) {
  const char* separator = strrchr(label, '-');
  const char* hash = separator ? separator + 1 : label;
  while (*hash == ' ') ++hash;
  const size_t length = strlen(hash);
  if (length < 7 || length >= sizeof(commit)) return false;

  for (size_t i = 0; i < length; ++i) {
    const char c = hash[i];
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
  }
  for (size_t i = 0; i < length; ++i) {
    const char c = hash[i];
    commit[i] = c >= 'A' && c <= 'F' ? c + ('a' - 'A') : c;
  }
  return true;
}

int parseRevision(const char* value) {
  for (const char* p = value; (p = strstr(p, "-r")) != nullptr; p += 2) {
    if (p[2] >= '0' && p[2] <= '9') return atoi(p + 2);
  }
  return 0;
}

}  // namespace

namespace otaversion {

Parsed parse(const char* value) {
  Parsed out;
  if (value == nullptr) return out;

  const char* taggedVersion = versionStart(value);
  const bool taggedNightly = strncmp(value, "rn-v", 4) == 0;
  const bool legacyPrefixedNightly = strncmp(taggedVersion, "RC.", 3) == 0;
  const char* base = legacyPrefixedNightly ? taggedVersion + 3 : taggedVersion;
  const char* suffix = base;
  if (!readVersionTriple(suffix, out.major, out.minor, out.patch)) {
    const char* label = taggedNightly ? taggedVersion : value;
    out.valid = out.nightly = strchr(label, '-') && parseNightlyCommit(label, out.nightlyCommit);
    return out;
  }

  out.hasBaseVersion = true;
  out.valid = true;
  if (strncmp(suffix, "n-", 2) == 0) {
    out.valid = out.nightly = parseNightlyCommit(suffix + 1, out.nightlyCommit);
    return out;
  }
  if (legacyPrefixedNightly) {
    out.valid = false;
    return out;
  }

  out.revision = parseRevision(base);
  out.releaseCandidate =
      (suffix[0] == 'r' && suffix[1] == 'c') || (suffix[0] == '-' && suffix[1] == 'r' && suffix[2] == 'c');
  out.development = strstr(base, "-dev") != nullptr;
  if (strncmp(suffix, "-n", 2) == 0 && suffix[2] >= '0' && suffix[2] <= '9') {
    unsigned int date = 0;
    unsigned int run = 0;
    // The nightly stamp is YYYYMMDD.<run number>, with only decimal digits.
    const char* stamp = suffix + 2;
    bool validStamp = strlen(stamp) >= 10 && stamp[8] == '.';
    if (validStamp) {
      for (int i = 0; i < 8; ++i) {
        if (stamp[i] < '0' || stamp[i] > '9') validStamp = false;
      }
      for (const char* p = stamp + 9; *p; ++p) {
        if (*p < '0' || *p > '9') validStamp = false;
      }
    }
    const char* cursor = stamp;
    if (!validStamp || !readDecimal(cursor, date, 99999999) || *cursor++ != '.' ||
        !readDecimal(cursor, run, std::numeric_limits<unsigned>::max()) || *cursor != '\0' ||
        date < 20260101 || date > 20991231 ||
        (date / 100) % 100 < 1 || (date / 100) % 100 > 12 || date % 100 < 1 || date % 100 > 31 || run == 0) {
      out.valid = false;
      return out;
    }
    out.nightly = true;
    out.nightlyDate = date;
    out.nightlyRun = run;
  } else if (taggedNightly || (!out.revision && !out.releaseCandidate && !out.development)) {
    out.nightly = strchr(suffix, '-') && parseNightlyCommit(suffix, out.nightlyCommit);
    out.valid = !taggedNightly || out.nightly;
  }
  return out;
}

bool isNewer(const char* latestTag, const char* currentVersion) {
  const Parsed latest = parse(latestTag);
  const Parsed current = parse(currentVersion);
  if (!latest.valid || !current.valid) return false;

  // Upstream development versions can advance to the matching final release.
  // Retain the fork's protection for custom development builds.
  if (current.development) {
    const char* dev = strstr(versionStart(currentVersion), "-dev");
    const bool upstreamDev = dev && (strcmp(dev, "-dev") == 0 || strncmp(dev, "-dev+", 5) == 0 ||
                                     strncmp(dev, "-dev-develop-", 13) == 0);
    return upstreamDev && !latest.development && !latest.releaseCandidate && !latest.nightly &&
           latest.major == current.major && latest.minor == current.minor && latest.patch == current.patch;
  }

  if (latest.major != current.major) return latest.major > current.major;
  if (latest.minor != current.minor) return latest.minor > current.minor;
  if (latest.patch != current.patch) return latest.patch > current.patch;
  if (latest.revision != current.revision) return latest.revision > current.revision;

  // An RC build of the same base version is older than its final release.
  if (current.releaseCandidate && !latest.releaseCandidate) return true;
  return false;
}

bool isNewerForChannel(const char* latestTag, const char* currentVersion, const Channel channel) {
  const Parsed latest = parse(latestTag);
  const Parsed current = parse(currentVersion);
  if (!latest.valid || !current.valid || latest.nightly != (channel == Channel::Nightly)) return false;

  if (latest.nightlyCommit[0] && current.nightlyCommit[0]) {
    // The feed selects the current nightly. Compare Git abbreviations by their shared prefix.
    const size_t sharedLength = std::min(strlen(latest.nightlyCommit), strlen(current.nightlyCommit));
    return strncmp(latest.nightlyCommit, current.nightlyCommit, sharedLength) != 0;
  }
  if (latest.nightlyCommit[0] && (current.nightly || !latest.hasBaseVersion)) return !current.development;

  if (latest.major != current.major) {
    // Switching to Stable is an explicit opt-in even if it rolls the base back.
    return channel == Channel::Stable && current.nightly ? true : latest.major > current.major;
  }
  if (latest.minor != current.minor) {
    return channel == Channel::Stable && current.nightly ? true : latest.minor > current.minor;
  }
  if (latest.patch != current.patch) {
    return channel == Channel::Stable && current.nightly ? true : latest.patch > current.patch;
  }

  if (current.nightly && latest.nightly) {
    if (current.nightlyCommit[0] != '\0') return false;
    if (latest.nightlyDate != current.nightlyDate) return latest.nightlyDate > current.nightlyDate;
    return latest.nightlyRun > current.nightlyRun;
  }
  if (current.nightly && channel == Channel::Stable) return true;
  if (channel == Channel::Nightly) return !current.development;
  return isNewer(latestTag, currentVersion);
}

const char* displayVersion(const char* tag) { return versionStart(tag); }

CurrentStatus currentStatus(const char* latestTag, const char* currentVersion, Channel channel) {
  const Parsed latest = parse(latestTag);
  const Parsed current = parse(currentVersion);
  if (!latest.valid || !current.valid || latest.nightly != (channel == Channel::Nightly) ||
      isNewerForChannel(latestTag, currentVersion, channel))
    return CurrentStatus::NoNewer;
  if (latest.nightlyCommit[0] && current.nightlyCommit[0]) {
    const size_t shared = std::min(strlen(latest.nightlyCommit), strlen(current.nightlyCommit));
    if (strncmp(latest.nightlyCommit, current.nightlyCommit, shared) == 0) return CurrentStatus::Same;
  }
  if (strcmp(displayVersion(latestTag), displayVersion(currentVersion)) == 0) return CurrentStatus::Same;
  if (!latest.nightly && !current.nightly && !current.development && !latest.development) {
    if (isNewer(currentVersion, latestTag)) return CurrentStatus::InstalledNewer;
    if (!latest.releaseCandidate && !current.releaseCandidate && latest.major == current.major &&
        latest.minor == current.minor && latest.patch == current.patch && latest.revision == current.revision)
      return CurrentStatus::Same;
  }
  if (latest.nightlyDate && current.nightlyDate) {
    if (current.nightlyDate > latest.nightlyDate ||
        (current.nightlyDate == latest.nightlyDate && current.nightlyRun > latest.nightlyRun))
      return CurrentStatus::InstalledNewer;
    if (current.nightlyDate == latest.nightlyDate && current.nightlyRun == latest.nightlyRun)
      return CurrentStatus::Same;
  }
  return CurrentStatus::NoNewer;
}

bool isSwitchingToStable(const char* currentVersion, const Channel channel) {
  return channel == Channel::Stable && parse(currentVersion).nightly;
}

bool buildBoardAssetSuffix(const char* boardName, size_t boardNameLen, bool hyphenBoardSuffixes, char* out,
                           size_t outSize) {
  if (boardName == nullptr || boardNameLen == 0 || out == nullptr || outSize == 0) return false;

  const std::string_view board(boardName, boardNameLen);
  const char* fixedSuffix = nullptr;
  if (board == "x4") {
    fixedSuffix = "-x3-x4";
  } else if (hyphenBoardSuffixes && board == "metalio_eink4") {
    fixedSuffix = "-metalio-eink4";
  } else if (hyphenBoardSuffixes && board == "metalio_eink4_plus") {
    fixedSuffix = "-metalio-eink4-plus";
  } else if (hyphenBoardSuffixes && board == "eego_a4") {
    fixedSuffix = "-eego-a4";
  }

  // Keep the board tag length, not its trailing delimiter, in the fallback.
  if (fixedSuffix == nullptr && boardNameLen >= outSize) return false;
  const int written = fixedSuffix != nullptr
                          ? snprintf(out, outSize, "%s", fixedSuffix)
                          : snprintf(out, outSize, "-%.*s", static_cast<int>(boardNameLen), boardName);
  return written > 0 && static_cast<size_t>(written) < outSize;
}

bool buildAssetName(const char* assetPrefix, const char* releaseTag, const char* suffix, char* out, size_t outSize) {
  if (assetPrefix == nullptr || releaseTag == nullptr || suffix == nullptr || out == nullptr || outSize == 0)
    return false;

  const char* version = versionStart(releaseTag);
  if (version[0] == '\0') return false;

  const int written = snprintf(out, outSize, "%s%s%s.bin", assetPrefix, version, suffix);
  return written > 0 && static_cast<size_t>(written) < outSize;
}

}  // namespace otaversion
