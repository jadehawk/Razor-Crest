#pragma once
#include <string_view>

// Virtual networking namespace. Only firmware-owned credentials may be used.
// No guest headers, request body, absolute URL, or mutating operation is accepted.
namespace dessenKosync {
inline constexpr std::string_view PREFIX = "GET kosync:";
inline constexpr std::string_view ACCOUNT = "GET kosync:account";
inline constexpr std::string_view SERVER = "GET kosync:server";

inline bool safePath(std::string_view path) {
  if (path.empty() || path.front() != '/' || path.size() > 512 ||
      path.find("..") != path.npos || path.find("//") != path.npos ||
      path.find("/./") != path.npos || path.ends_with("/.")) return false;
  for (char c : path) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '/' || c == '-' || c == '_' || c == '.')) return false;
  }
  return true;
}

inline bool readTarget(std::string_view target) {
  if (target.size() > 512) return false;
  const auto q = target.find('?');
  const auto path = target.substr(0, q);
  if (!safePath(path)) return false;
  constexpr std::string_view books = "/api/v1/stats/books/";
  if (path != "/api/v1/stats/overview" && path != "/api/v1/stats/summary" &&
      !path.starts_with(books)) return false;
  if (path.starts_with(books)) {
    const auto document = path.substr(books.size());
    if (document.empty() || document.size() > 64) return false;
    for (char c : document) if (!((c >= '0' && c <= '9') ||
        (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
  }
  if (q == target.npos) return true;
  auto query = target.substr(q + 1);
  bool tz = false, days = false;
  while (!query.empty()) {
    const auto amp = query.find('&');
    const auto field = query.substr(0, amp);
    const auto equal = field.find('=');
    if (equal == field.npos) return false;
    const auto key = field.substr(0, equal);
    auto value = field.substr(equal + 1);
    if (key == "tz" && !tz) {
      tz = true;
      if (value.starts_with("-")) value.remove_prefix(1);
    } else if (key == "days" && !days) {
      days = true;
    } else return false;
    if (value.empty() || value.size() > 4) return false;
    for (char c : value) if (c < '0' || c > '9') return false;
    if (amp == query.npos) return true;
    query.remove_prefix(amp + 1);
  }
  return false;
}

inline bool requestAllowed(std::string_view request, unsigned bodySize) {
  return bodySize == 0 && request.starts_with(PREFIX) &&
         (request == ACCOUNT || request == SERVER || readTarget(request.substr(PREFIX.size())));
}
}  // namespace dessenKosync
