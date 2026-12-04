#pragma once

// Resolve an optional package only at install time. Keep the large catalog on
// SD; the SAX scan retains offsets, not all of the rows or variant arrays.
#include <ArduinoJson.h>
#include <StreamingJsonParser.h>

#include <algorithm>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <vector>

namespace pluginvariants {
struct Range {
  size_t offset = 0;
  size_t length = 0;
};

class Locator {
 public:
  Locator(std::string_view name, std::string_view version, std::string_view base)
      : name_(name),
        version_(version),
        base_(base),
        parser_({this, [](void* p, const char* s, size_t n) { static_cast<Locator*>(p)->key(s, n); },
                 [](void* p, const char* s, size_t n) { static_cast<Locator*>(p)->scalar({s, n}, true); },
                 [](void* p, const char*, size_t) { static_cast<Locator*>(p)->scalar({}, false); },
                 [](void* p, bool) { static_cast<Locator*>(p)->scalar({}, false); },
                 [](void* p) { static_cast<Locator*>(p)->scalar({}, false); },
                 [](void* p) { static_cast<Locator*>(p)->start(false); },
                 [](void* p) { static_cast<Locator*>(p)->end(false); },
                 [](void* p) { static_cast<Locator*>(p)->start(true); },
                 [](void* p) { static_cast<Locator*>(p)->end(true); },
                 [](void* p, const char*, size_t) { static_cast<Locator*>(p)->scalar({}, false); }}) {}

  bool feed(const char* bytes, size_t count) {
    for (size_t i = 0; i < count && !invalid_; ++i, ++position_) {
      parser_.feed(bytes + i, 1);
      if (parser_.hasError()) return false;
    }
    return !invalid_;
  }

  Range result() const { return !invalid_ && !depth_ && seenPlugins_ == 1 && matches_ == 1 ? selected_ : Range{}; }

 private:
  enum class Key { Other, Plugins, Name, Version, Base, Variants };
  void key(const char* s, size_t n) {
    const std::string_view value(s, n);
    if (depth_ == 1) rootKey_ = value == "plugins" ? Key::Plugins : Key::Other;
    if (depth_ != 3 || !row_) return;
    rowKey_ = value == "name"       ? Key::Name
              : value == "version"  ? Key::Version
              : value == "base"     ? Key::Base
              : value == "variants" ? Key::Variants
                                    : Key::Other;
  }

  void scalar(std::string_view value, bool string) {
    if (depth_ == 1 && rootKey_ == Key::Plugins) invalid_ = true;
    if (depth_ != 3 || !row_) return;
    switch (rowKey_) {
      case Key::Name:
        rowInvalid_ |= seenName_ || !string;
        seenName_ = true;
        nameMatches_ |= string && value == name_;
        break;
      case Key::Version:
        rowInvalid_ |= seenVersion_ || !string;
        seenVersion_ = true;
        versionMatches_ = string && value == version_;
        break;
      case Key::Base:
        rowInvalid_ |= seenBase_ || !string;
        seenBase_ = true;
        baseMatches_ = string && value == base_;
        break;
      case Key::Variants:
        rowInvalid_ = true;
        break;
      default:
        break;
    }
  }

  void start(bool array) {
    if (depth_ == 0 && array) invalid_ = true;
    if (depth_ == 1 && rootKey_ == Key::Plugins) {
      if (!array || ++seenPlugins_ != 1) invalid_ = true;
      plugins_ = array;
    } else if (depth_ == 2 && plugins_ && !array) {
      row_ = true;
      rowKey_ = Key::Other;
      rowInvalid_ = seenName_ = seenVersion_ = seenBase_ = seenVariants_ = false;
      nameMatches_ = versionMatches_ = baseMatches_ = false;
      rowRange_ = {};
    } else if (depth_ == 3 && row_) {
      if (rowKey_ == Key::Variants) {
        if (seenVariants_ || !array) rowInvalid_ = true;
        seenVariants_ = true;
        if (array) rowRange_.offset = position_;
      } else if (rowKey_ != Key::Other) {
        scalar({}, false);
      }
    }
    ++depth_;
  }

  void end(bool array) {
    if (!depth_) {
      invalid_ = true;
      return;
    }
    if (depth_ == 4 && row_ && rowKey_ == Key::Variants && array && seenVariants_)
      rowRange_.length = position_ + 1 - rowRange_.offset;
    if (depth_ == 3 && row_ && !array) {
      if (nameMatches_) {
        ++matches_;
        if (!rowInvalid_ && versionMatches_ && baseMatches_) selected_ = rowRange_;
      }
      row_ = false;
    }
    if (depth_ == 2 && plugins_ && array) plugins_ = false;
    --depth_;
  }

  std::string_view name_, version_, base_;
  size_t position_ = 0, depth_ = 0, seenPlugins_ = 0, matches_ = 0;
  Key rootKey_ = Key::Other, rowKey_ = Key::Other;
  bool invalid_ = false, plugins_ = false, row_ = false, rowInvalid_ = false;
  bool seenName_ = false, seenVersion_ = false, seenBase_ = false, seenVariants_ = false;
  bool nameMatches_ = false, versionMatches_ = false, baseMatches_ = false;
  Range rowRange_, selected_;
  StreamingJsonParser parser_;
};

inline std::string_view text(JsonVariantConst v) {
  if (!v.is<const char*>()) return {};
  const auto s = v.as<JsonString>();
  return {s.c_str(), s.size()};
}

inline bool lower(char c) { return c >= 'a' && c <= 'z'; }
inline bool digit(char c) { return c >= '0' && c <= '9'; }

inline bool token(std::string_view s, size_t max, bool underscore, bool dot) {
  return !s.empty() && s.size() <= max && lower(s.front()) && std::all_of(s.begin(), s.end(), [&](char c) {
    return lower(c) || digit(c) || c == '-' || (underscore && c == '_') || (dot && c == '.');
  });
}

inline bool sha256(std::string_view s) {
  return s.size() == 64 && std::all_of(s.begin(), s.end(), [](char c) { return digit(c) || (c >= 'a' && c <= 'f'); });
}

inline bool advertised(std::string_view caps, std::string_view required) {
  while (!caps.empty()) {
    const auto comma = caps.find(',');
    auto part = caps.substr(0, comma);
    while (!part.empty() && part.front() == ' ') part.remove_prefix(1);
    while (!part.empty() && part.back() == ' ') part.remove_suffix(1);
    if (part == required) return true;
    if (comma == std::string_view::npos) break;
    caps.remove_prefix(comma + 1);
  }
  return false;
}

inline bool validateTokens(JsonVariantConst value, bool capability, std::string_view hardware, std::string_view caps,
                           bool& eligible) {
  const auto list = value.as<JsonArrayConst>();
  if (list.isNull() || list.size() == 0 || list.size() > 20) return false;
  bool modelMatches = false;
  size_t i = 0;
  for (JsonVariantConst item : list) {
    const auto t = text(item);
    if (!token(t, capability ? 64 : 32, true, capability)) return false;
    for (size_t j = 0; j < i; ++j)
      if (text(list[j]) == t) return false;
    ++i;
    if (capability && !advertised(caps, t)) eligible = false;
    if (!capability && t == hardware) modelMatches = true;
  }
  if (!capability && !modelMatches) eligible = false;
  return true;
}

inline bool sameFiles(JsonVariantConst value, const std::vector<std::string>& fallback) {
  const auto list = value.as<JsonArrayConst>();
  if (list.isNull() || list.size() != fallback.size() || fallback.empty() || fallback.size() > 64) return false;
  for (const auto& path : fallback) {
    size_t count = 0;
    for (JsonVariantConst v : list)
      if (text(v) == path && !path.empty()) ++count;
    if (count != 1 || std::count(fallback.begin(), fallback.end(), path) != 1) return false;
  }
  return true;
}

// The alternative must be the exact sibling of the tagged fallback. This
// prevents an arbitrary alternate base from redirecting the bundle.
inline std::string prefixFor(std::string_view base, std::string_view name, std::string_view version) {
  constexpr std::string_view host = "https://raw.githubusercontent.com/";
  if (name.empty() || name.size() > 64 || !(lower(name.front()) || digit(name.front())) ||
      !std::all_of(name.begin(), name.end(), [](char c) { return lower(c) || digit(c) || c == '-'; }) ||
      base.substr(0, host.size()) != host)
    return {};
  const std::string root = std::string(name) + ".crosspoint-plugin/";
  if (base.size() <= host.size() + root.size() || base.substr(base.size() - root.size()) != root) return {};
  const auto prefix = base.substr(0, base.size() - root.size());
  auto path = prefix.substr(host.size(), prefix.size() - host.size() - 1);
  const auto first = path.find('/');
  if (first == std::string_view::npos) return {};
  const auto owner = path.substr(0, first);
  path.remove_prefix(first + 1);
  const auto second = path.find('/');
  if (second == std::string_view::npos) return {};
  const auto repo = path.substr(0, second);
  const auto tag = path.substr(second + 1);
  auto safe = [](std::string_view s) {
    return !s.empty() && s != "." && s != ".." && std::all_of(s.begin(), s.end(), [](char c) {
      return lower(c) || digit(c) || (c >= 'A' && c <= 'Z') || c == '_' || c == '-' || c == '.';
    });
  };
  if (!safe(owner) || !safe(repo) || version.empty()) return {};
  int dots = 0;
  bool needDigit = true;
  for (char c : version) {
    if (digit(c))
      needDigit = false;
    else if (c == '.' && !needDigit) {
      ++dots;
      needDigit = true;
    } else
      return {};
  }
  if (dots != 2 || needDigit) return {};
  if (tag != version &&
      !(tag.size() == version.size() + 1 && (tag.front() == 'v' || tag.front() == 'V') && tag.substr(1) == version))
    return {};
  return std::string(prefix);
}

struct Selection {
  std::string base;
  std::string id;
};

inline Selection select(JsonVariantConst raw, std::string_view name, std::string_view version, std::string_view base,
                        const std::vector<std::string>& files, size_t psramBytes, std::string_view model,
                        std::string_view capabilities) {
  const auto variants = raw.as<JsonArrayConst>();
  const auto prefix = prefixFor(base, name, version);
  if (variants.isNull() || variants.size() == 0 || variants.size() > 4 || prefix.empty()) return {};
  bool priorities[101]{};
  std::string_view ids[4]{};
  size_t count = 0;
  unsigned best = 0;
  Selection chosen;
  for (JsonVariantConst v : variants) {
    const auto object = v.as<JsonObjectConst>();
    if (object.isNull()) return {};
    bool memory = false, devices = false, requiredCaps = false;
    for (JsonPairConst pair : object) {
      const std::string_view k(pair.key().c_str(), pair.key().size());
      memory |= k == "min_psram_mb";
      devices |= k == "devices";
      requiredCaps |= k == "requires";
      if (k != "id" && k != "asset" && k != "priority" && k != "min_psram_mb" && k != "devices" && k != "requires" &&
          k != "base" && k != "files" && k != "bytes" && k != "sha256")
        return {};
    }
    const auto id = text(v["id"]);
    if (!token(id, 32, false, false) || id == "universal") return {};
    for (size_t j = 0; j < count; ++j)
      if (ids[j] == id) return {};
    ids[count++] = id;
    if (!v["priority"].is<unsigned>() || v["priority"].is<bool>()) return {};
    const auto priority = v["priority"].as<unsigned>();
    if (priority < 1 || priority > 100 || priorities[priority]) return {};
    priorities[priority] = true;
    const std::string expected =
        prefix + "variants/" + std::string(id) + "/" + std::string(name) + ".crosspoint-plugin/";
    const std::string asset =
        std::string(name) + "-" + std::string(id) + "-" + std::string(version) + ".crosspoint-plugin.zip";
    if (text(v["base"]) != expected || text(v["asset"]) != asset || !sameFiles(v["files"], files) ||
        !v["bytes"].is<unsigned>() || v["bytes"].is<bool>() || v["bytes"].as<unsigned>() == 0 ||
        v["bytes"].as<unsigned>() > 16u * 1024 * 1024 || !sha256(text(v["sha256"])))
      return {};
    if (!memory && !devices && !requiredCaps) return {};
    bool eligible = true;
    if (memory) {
      if (!v["min_psram_mb"].is<unsigned>() || v["min_psram_mb"].is<bool>()) return {};
      const auto mb = v["min_psram_mb"].as<unsigned>();
      if (mb < 1 || mb > 64) return {};
      if (psramBytes < mb * 1024u * 1024u) eligible = false;
    }
    if (devices && !validateTokens(v["devices"], false, model, capabilities, eligible)) return {};
    if (requiredCaps && !validateTokens(v["requires"], true, model, capabilities, eligible)) return {};
    if (eligible && priority > best) {
      best = priority;
      chosen = {expected, std::string(id)};
    }
  }
  return chosen;
}

// Only optional metadata is read into memory. Oversized or malformed variants
// are ignored rather than increasing the minimum memory for existing plugins.
template <typename File>
Selection fromCatalog(File& file, std::string_view name, std::string_view version, std::string_view base,
                      const std::vector<std::string>& files, size_t psramBytes, std::string_view model,
                      std::string_view capabilities) {
  if (prefixFor(base, name, version).empty()) return {};
  auto locator = std::unique_ptr<Locator>(new (std::nothrow) Locator(name, version, base));
  if (!locator) return {};
  char chunk[512];
  size_t total = 0;
  int n;
  while ((n = file.read(chunk, sizeof(chunk))) > 0) {
    total += static_cast<size_t>(n);
    if (total > 1024u * 1024 || !locator->feed(chunk, static_cast<size_t>(n))) return {};
  }
  if (n < 0) return {};
  const auto range = locator->result();
  locator.reset();
  const size_t maxMetadata = psramBytes ? 64u * 1024 : 8u * 1024;
  if (!range.length || range.length > maxMetadata || !file.seekSet(range.offset)) return {};
  auto bytes = std::unique_ptr<char[]>(new (std::nothrow) char[range.length]);
  if (!bytes || file.read(bytes.get(), range.length) != static_cast<int>(range.length)) return {};
  JsonDocument doc;
  if (deserializeJson(doc, bytes.get(), range.length, DeserializationOption::NestingLimit(8))) return {};
  return select(doc.as<JsonVariantConst>(), name, version, base, files, psramBytes, model, capabilities);
}
}  // namespace pluginvariants
