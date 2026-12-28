#include "PluginHttp.h"

#include <Arduino.h>
#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <Logging.h>
#include <ResumableFetch.h>
#include <SecureHttpClient.h>
#include <WiFi.h>
#include <strings.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "activities/RenderLock.h"
#include "network/ProtectedPaths.h"
#include "network/WifiPowerSaveGuard.h"
#include "util/PluginLocations.h"

extern GfxRenderer renderer;

namespace {
constexpr size_t MAX_TOKEN_FILE_SIZE = 2 * 1024;
constexpr char kUnifiedStatsToken[] = "/.crosspoint/reading-statistics-token.json";

void invalidateStatsOverviewCache() {
  // A new reader token may belong to a different account. Never display
  // cached totals or web login codes from a previous account.
  for (const char* root : PluginLocations::ROOTS) {
    const std::string directory = std::string(root) + "/reading-statistics";
    for (const char* file : {"/server-overview.json", "/web-login.json"}) {
      const std::string cache = directory + file;
      Storage.remove(cache.c_str());
      Storage.remove((cache + ".bak").c_str());
      Storage.remove((cache + ".part").c_str());
    }
  }
}

bool networkReady() { return WiFi.getMode() != WIFI_MODE_NULL && WiFi.status() == WL_CONNECTED; }

void releaseFontCachesBeforeTls(const std::string& url) {
  if (url.compare(0, 8, "https://") != 0) return;
  const auto heap = HalMemory::getInternalHeap();
  const bool hasPsram = HalMemory::getPsramHeap().totalBytes > 0;
  // The no-PSRAM baseline needs more internal headroom for the whole TLS
  // handshake. On PSRAM boards, retain hot UI caches unless DRAM is tight.
  const size_t minFree = hasPsram ? 48 * 1024 : 104 * 1024;
  const size_t minBlock = hasPsram ? 24 * 1024 : 48 * 1024;
  if (heap.freeBytes >= minFree && heap.largestBlockBytes >= minBlock) return;
  // Cache pointers are shared with rendering; never free them without its lock.
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) return;
  if (auto* caches = renderer.getFontCacheManager()) {
    caches->releaseSdFontCaches();
    const auto after = HalMemory::getInternalHeap();
    if (after.freeBytes > heap.freeBytes + 4096) {
      LOG_INF("PHTP", "TLS cache reclaim: free=%u->%u max=%u->%u", (unsigned)heap.freeBytes, (unsigned)after.freeBytes,
              (unsigned)heap.largestBlockBytes, (unsigned)after.largestBlockBytes);
    }
  }
}

void releaseIdleTlsSessionIfTight(freeink::SecureHttpClient* session) {
  if (!session) return;
  const auto heap = HalMemory::getInternalHeap();
  const bool hasPsram = HalMemory::getPsramHeap().totalBytes > 0;
  // Keep the catalog's established TLS session while there is room to render.
  // Re-handshaking every page on the no-PSRAM X3 fragments the heap and can
  // make the second page unreachable even after the first page succeeded.
  const size_t minFree = hasPsram ? 48 * 1024 : 32 * 1024;
  const size_t minBlock = hasPsram ? 24 * 1024 : 12 * 1024;
  if (heap.freeBytes >= minFree && heap.largestBlockBytes >= minBlock) return;
  // A keep-alive TLS connection can retain substantial heap while a catalog
  // renders. Close only under pressure; future requests reconnect normally.
  session->end();
  const auto after = HalMemory::getInternalHeap();
  if (after.freeBytes > heap.freeBytes + 4096) {
    LOG_INF("PHTP", "TLS idle session released: free=%u->%u max=%u->%u", (unsigned)heap.freeBytes,
            (unsigned)after.freeBytes, (unsigned)heap.largestBlockBytes, (unsigned)after.largestBlockBytes);
  }
}

// Resolves the caller's reused TLS session (or `tmp`) into a configured,
// connected client, or nullptr if begin() or the connection failed.
freeink::SecureHttpClient* openClient(freeink::SecureHttpClient* session, freeink::SecureHttpClient& tmp,
                                      const std::string& url, const pluginhttp::Headers& headers,
                                      const std::function<bool()>& shouldAbort = nullptr,
                                      const uint32_t timeoutMs = 30000) {
  freeink::SecureHttpClient& http = session ? *session : tmp;
  http.setUserAgent("CrossPoint");
  // Same trust posture as every other SecureNet consumer: no CA bundle ships
  // with the transport, so verification is skipped; traffic stays encrypted.
  http.setInsecure();
  http.setTimeout(timeoutMs);
  if (!http.begin(pluginhttp::escapeUrl(url))) return nullptr;
  // Handshake first: the client's copy of a large header (a session cookie can
  // be several KB) would otherwise take heap the handshake needs.
  if (!http.connect(shouldAbort)) return nullptr;
  for (const auto& h : headers) http.addHeader(h.first, h.second);
  return &http;
}

// A chunked body's Content-Length, if any, is not its size.
bool hasKnownLength(const freeink::SecureHttpClient& http) {
  return http.hasContentLength() && http.getHeader("transfer-encoding").empty();
}
}  // namespace

namespace pluginhttp {

// True when a dotted-path segment addresses an array index.
static bool segIsIndex(const std::string& seg) { return !seg.empty() && isdigit(static_cast<unsigned char>(seg[0])); }

void splitPath(const std::string& dotted, std::vector<std::string>& out) {
  out.clear();
  out.reserve(static_cast<size_t>(std::count(dotted.begin(), dotted.end(), '.')) + 1);
  size_t start = 0;
  while (start <= dotted.size()) {
    const size_t dot = dotted.find('.', start);
    if (dot == std::string::npos) {
      if (start < dotted.size()) out.push_back(dotted.substr(start));
      break;
    }
    if (dot > start) out.push_back(dotted.substr(start, dot - start));
    start = dot + 1;
  }
}

JsonVariantConst resolvePath(JsonVariantConst node, const std::string& dotted) {
  if (dotted.empty()) return node;
  std::vector<std::string> segs;
  splitPath(dotted, segs);
  for (const auto& seg : segs) {
    if (node.isNull()) break;
    if (segIsIndex(seg)) {
      node = node[atoi(seg.c_str())];
    } else {
      node = node[seg.c_str()];
    }
  }
  return node;
}

std::string variantToString(JsonVariantConst v) {
  if (v.isNull()) return "";
  if (v.is<const char*>()) return v.as<const char*>();
  if (v.is<bool>()) return v.as<bool>() ? "true" : "false";
  char buf[24];
  if (v.is<long long>() || v.is<int>()) {
    snprintf(buf, sizeof(buf), "%lld", v.as<long long>());
    return buf;
  }
  return "";
}

void substituteAll(std::string& s, const char* key, const std::string& value) {
  const size_t keyLen = strlen(key);
  size_t pos = 0;
  while ((pos = s.find(key, pos)) != std::string::npos) {
    s.replace(pos, keyLen, value);
    pos += value.size();
  }
}

void readRequest(JsonVariantConst node, const char* defaultMethod, RequestSpec& out) {
  out.url = node["url"] | "";
  out.method = node["method"] | defaultMethod;
  out.body = node["body"] | "";
  readHeaders(node["headers"], out.headers);
}

void readHeaders(JsonVariantConst node, Headers& out) {
  out.clear();
  const JsonObjectConst headers = node.as<JsonObjectConst>();
  out.reserve(headers.size());
  for (JsonPairConst kv : headers) {
    out.emplace_back(kv.key().c_str(), kv.value().as<const char*>() ? kv.value().as<const char*>() : "");
  }
}

std::string urlEncodeQuery(const std::string& s) {
  std::string out;
  out.reserve(s.size() * 3);
  for (const unsigned char c : s) {
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out += static_cast<char>(c);
    } else {
      char buf[4];
      snprintf(buf, sizeof(buf), "%%%02X", c);
      out += buf;
    }
  }
  return out;
}

std::string escapeUrl(const std::string& url) {
  const auto kept = [](const unsigned char c) { return c > 0x20 && c < 0x7F; };
  const size_t escaped =
      std::count_if(url.begin(), url.end(), [&](const char c) { return !kept(static_cast<unsigned char>(c)); });
  std::string out;
  out.reserve(url.size() + 2 * escaped);
  for (const unsigned char c : url) {
    if (kept(c)) {
      out += static_cast<char>(c);
    } else {
      char buf[4];
      snprintf(buf, sizeof(buf), "%%%02X", c);
      out += buf;
    }
  }
  return out;
}

std::string inPluginDir(const std::string& pluginDir, const char* path) {
  if (!path || !path[0] || path[0] == '/') return path ? path : "";
  return pluginDir + "/" + path;
}

// A manifest may not point the firmware at a credential store.
static bool allowedFile(const std::string& file) {
  // Only the validated Reading Statistics plugin manifest may select this
  // reserved location. Generic file-manager/plugin paths remain protected.
  if (file == "/.crosspoint/reading-statistics-token.json") return true;
  if (protectedpaths::isPluginPath(file)) return true;
  LOG_ERR("PHTP", "Manifest file not allowed: %s", file.c_str());
  return false;
}

void notifyFileChanged(const std::string& file) {
  if (strcasecmp(file.c_str(), kUnifiedStatsToken) == 0) invalidateStatsOverviewCache();
}

bool loadTokenFromFile(const std::string& file, const std::string& path, std::string& out) {
  out.clear();
  if (file.empty()) return true;  // token-less plugin
  if (!allowedFile(file)) return false;
  std::string raw;
  if (!Storage.readFileToString("PHTP", file, MAX_TOKEN_FILE_SIZE, raw)) return false;
  JsonDocument doc;
  if (deserializeJson(doc, raw) != DeserializationError::Ok) return false;
  out = variantToString(resolvePath(doc.as<JsonVariantConst>(), path));
  return !out.empty();
}

bool saveTokenToFile(const std::string& file, const std::string& path, const std::string& value) {
  if (file.empty()) return false;
  if (!allowedFile(file)) return false;
  std::string previous;
  if (file == kUnifiedStatsToken) loadTokenFromFile(file, path, previous);
  JsonDocument doc;
  // Build the nesting the read path expects (numeric segments unsupported).
  std::vector<std::string> segs;
  splitPath(path, segs);
  if (segs.empty()) return false;
  JsonVariant node = doc.to<JsonObject>();
  for (size_t i = 0; i + 1 < segs.size(); i++) node = node[segs[i]].to<JsonObject>();
  node[segs.back()] = value;
  String out;
  serializeJson(doc, out);
  if (doc.overflowed() || out.length() > MAX_TOKEN_FILE_SIZE || out.length() != measureJson(doc)) {
    LOG_ERR("PHTP", "Invalid or oversized token JSON");
    return false;
  }
  if (!Storage.writeFile(file.c_str(), out)) {
    LOG_ERR("PHTP", "Failed to save token file");
    return false;
  }
  if (file == kUnifiedStatsToken && previous != value) invalidateStatsOverviewCache();
  return true;
}

bool removeTokenFile(const std::string& file) {
  if (file.empty()) return true;
  if (!allowedFile(file)) return false;
  if (!Storage.exists(file.c_str())) {
    if (file == kUnifiedStatsToken) invalidateStatsOverviewCache();
    return true;
  }
  if (Storage.remove(file.c_str())) {
    if (file == kUnifiedStatsToken) invalidateStatsOverviewCache();
    return true;
  }
  LOG_ERR("PHTP", "Failed to remove token file: %s", file.c_str());
  return false;
}

void loadConfigFile(const std::string& file, Headers& out) {
  out.clear();
  if (file.empty()) return;
  if (!allowedFile(file)) return;
  // Plugin config is optional and created lazily on the first settings change.
  // A missing file means "use manifest defaults", not an SD read error.
  if (!Storage.exists(file.c_str())) return;
  std::string raw;
  if (!Storage.readFileToString("PHTP", file, MAX_TOKEN_FILE_SIZE, raw)) return;
  JsonDocument doc;
  if (deserializeJson(doc, raw) != DeserializationError::Ok) return;
  const JsonObjectConst fields = doc.as<JsonObjectConst>();
  out.reserve(fields.size());
  for (JsonPairConst kv : fields) {
    out.emplace_back(kv.key().c_str(), variantToString(kv.value()));
  }
}

bool saveConfigValue(const std::string& file, const std::string& key, const std::string& value,
                     const bool booleanValue) {
  if (file.empty() || key.empty() || !allowedFile(file)) return false;
  JsonDocument doc;
  if (Storage.exists(file.c_str())) {
    std::string raw;
    if (!Storage.readFileToString("PHTP", file, MAX_TOKEN_FILE_SIZE, raw) ||
        deserializeJson(doc, raw) != DeserializationError::Ok || !doc.is<JsonObject>()) {
      return false;
    }
  } else {
    doc.to<JsonObject>();
  }
  if (booleanValue)
    doc[key] = value == "true" || value == "1";
  else
    doc[key] = value;
  std::string out;
  serializeJson(doc, out);
  if (out.size() > MAX_TOKEN_FILE_SIZE) return false;
  HalFile f;
  if (!Storage.openFileForWrite("PHTP", file, f)) return false;
  const size_t written = f.write(out.data(), out.size());
  f.flush();
  if (f.isOpen()) f.close();
  if (written != out.size()) {
    LOG_ERR("PHTP", "short config write (%u of %u)", static_cast<unsigned>(written), static_cast<unsigned>(out.size()));
    Storage.remove(file.c_str());
    return false;
  }
  return true;
}

int request(freeink::SecureHttpClient* session, const std::string& url, const std::string& method,
            const std::string& body, const Headers& headers, String& out, const size_t maxResponse,
            Headers* responseHeaders, const std::function<bool()>& shouldAbort, const size_t heapReserve,
            const uint32_t timeoutMs) {
  if (shouldAbort && shouldAbort()) return -1;
  if (!networkReady()) {
    LOG_ERR("PHTP", "Network request blocked: WiFi is not connected");
    return -1;
  }
  releaseFontCachesBeforeTls(url);

  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient tmp;
  freeink::SecureHttpClient* httpPtr = openClient(session, tmp, url, headers, shouldAbort, timeoutMs);
  if (!httpPtr) return -1;
  if (shouldAbort && shouldAbort()) {
    httpPtr->end();
    return -1;
  }
  freeink::SecureHttpClient& http = *httpPtr;

  out.remove(0);
  size_t reserved = 0;
  bool overflow = false;
  const int status = http.sendRequest(
      method.c_str(), reinterpret_cast<const uint8_t*>(body.data()), body.size(),
      [&](const uint8_t* data, size_t len) {
        if (len > maxResponse - out.length()) {
          overflow = true;
          return false;
        }
        const size_t needed = out.length() + len;
        if (needed > reserved) {
          // Reserve the whole body once when its length is known; otherwise grow
          // geometrically instead of reallocating for every network chunk.
          const bool knownLength = hasKnownLength(http);
          size_t want = knownLength ? std::max(needed, http.getContentLength())
                                    : std::min(maxResponse, std::max(needed, reserved * 2));
          if (want > maxResponse) {
            LOG_ERR("PHTP", "Response of %u bytes is over the %u byte cap", (unsigned)want, (unsigned)maxResponse);
            overflow = true;
            return false;
          }
          // Preserve Razor-Crest's no-PSRAM heap reserve while accepting the
          // upstream streaming transport. realloc may hold both buffers.
          const auto fits = [&](size_t size) {
            if (heapReserve == 0) return true;
            const HalMemory::HeapStats heap = HalMemory::getDefaultHeap();
            return heap.freeBytes >= size + heapReserve && heap.largestBlockBytes >= size + 16;
          };
          if (!knownLength && !fits(want)) want = needed;
          if (!fits(want)) {
            const HalMemory::HeapStats heap = HalMemory::getDefaultHeap();
            LOG_ERR("PHTP", "Response needs %u bytes, only %u free (largest block %u)", (unsigned)want,
                    (unsigned)heap.freeBytes, (unsigned)heap.largestBlockBytes);
            overflow = true;
            return false;
          }
          reserved = want;
        }
        if (!out.reserve(reserved) || !out.concat(reinterpret_cast<const char*>(data), len)) {
          overflow = true;
          return false;
        }
        return true;
      },
      shouldAbort);
  if (responseHeaders) *responseHeaders = http.getHeaders();
  releaseIdleTlsSessionIfTight(session);
  // Error statuses still return their body: OAuth device-code polling carries
  // its state ("authorization_pending") in 4xx response bodies.
  if (overflow || status < 0 || !http.responseComplete()) {
    LOG_ERR("PHTP", "API request failed: status=%d overflow=%d complete=%d free=%u max=%u %s", status, overflow,
            http.responseComplete(), (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap(), url.c_str());
    return -1;
  }
  return status;
}

int requestStream(freeink::SecureHttpClient* session, const std::string& url, const std::string& method,
                  const std::string& body, const Headers& headers, const StreamStart& onStart, const StreamData& onData,
                  bool& complete, const std::function<bool()>& shouldAbort) {
  if (!networkReady()) {
    complete = false;
    LOG_ERR("PHTP", "Network stream blocked: WiFi is not connected");
    return -1;
  }
  releaseFontCachesBeforeTls(url);
  complete = false;
  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient tmp;
  freeink::SecureHttpClient* httpPtr = openClient(session, tmp, url, headers, shouldAbort);
  if (!httpPtr) return -1;
  freeink::SecureHttpClient& http = *httpPtr;

  bool started = false;
  bool stopped = false;
  const auto start = [&] {
    const long length =
        hasKnownLength(http) ? static_cast<long>(std::min<size_t>(http.getContentLength(), LONG_MAX)) : -1;
    started = onStart(http.getStatus(), http.getHeaders(), length);
    return started;
  };
  const int status = http.sendRequest(
      method.c_str(), reinterpret_cast<const uint8_t*>(body.data()), body.size(),
      [&](const uint8_t* data, size_t len) {
        if ((!started && !start()) || !onData(data, len)) {
          stopped = true;
          return false;
        }
        return true;
      },
      shouldAbort);
  complete = status >= 0 && !stopped && http.responseComplete();
  // An empty body never calls onData, so start here.
  if (complete && !started && !start()) complete = false;
  if (!complete) {
    LOG_ERR("PHTP", "Streamed request failed: status=%d started=%d stopped=%d %s", status, started, stopped,
            url.c_str());
  }
  return started ? status : -1;
}

int requestToFile(freeink::SecureHttpClient* session, const std::string& url, const std::string& method,
                  const std::string& body, const Headers& headers, const char* destPath, const size_t maxResponse,
                  const std::function<void(size_t, size_t)>& progress, const std::function<bool()>& shouldAbort,
                  const bool followAnonymousRedirects, const uint32_t timeoutMs) {
  const auto started = millis();
  if (shouldAbort && shouldAbort()) return -1;
  if (!networkReady()) {
    LOG_ERR("PHTP", "Network request blocked: WiFi is not connected");
    return -1;
  }
  releaseFontCachesBeforeTls(url);
  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient tmp;
  freeink::SecureHttpClient* httpPtr = openClient(session, tmp, url, headers, shouldAbort, timeoutMs);
  if (!httpPtr) return -1;
  if (shouldAbort && shouldAbort()) return -1;
  freeink::SecureHttpClient& http = *httpPtr;
  if (followAnonymousRedirects && method == "GET" && body.empty() && headers.empty()) http.setFollowRedirects(5);
  if (progress) {
    http.setProgressCallback([&](size_t downloaded, size_t total) {
      progress(downloaded, total);
      return !shouldAbort || !shouldAbort();
    });
  }

  int status = -1;
  bool writeOk = true;
  size_t written = 0;
  {
    HalFile file;
    if (!Storage.openFileForWrite("PHTP", destPath, file)) return -1;
    status = http.sendRequest(
        method.c_str(), reinterpret_cast<const uint8_t*>(body.data()), body.size(),
        [&](const uint8_t* data, size_t len) {
          if (written + len > maxResponse) {
            writeOk = false;
            return false;
          }
          if (file.write(data, len) != len) {
            writeOk = false;
            return false;
          }
          written += len;
          return true;
        },
        shouldAbort);
    file.flush();
    // file closed at scope exit, before any Storage.remove of destPath
  }
  if (!writeOk || status < 0 || !http.responseComplete()) {
    // Capture the status and byte count before any session cleanup or Range retry.
    LOG_ERR("PHTP", "File transport incomplete: result=%d http=%d bytes=%u expected=%u known=%d elapsed=%lu ms timeout=%u",
            status, http.getStatus(), (unsigned)written, (unsigned)http.getContentLength(), http.hasContentLength(),
            (unsigned long)(millis() - started), (unsigned)timeoutMs);
  }
  releaseIdleTlsSessionIfTight(session);
  // Only anonymous wallpaper GETs opt into redirect following. When wolfSSL
  // runs out of contiguous record-buffer heap after receiving part of a 200
  // response, resume with the SDK's checked Range / Content-Range transport.
  // Normal successful requests and all authenticated plugin APIs are unchanged.
  if (followAnonymousRedirects && session == nullptr && method == "GET" && body.empty() && headers.empty() &&
      status >= 200 && status < 300 && !http.responseComplete() && writeOk && written > 0 &&
      (!shouldAbort || !shouldAbort())) {
    const size_t resumeOffset = written;
    http.end();  // Free the failed TLS session before another handshake.
    HalFile file = Storage.open(destPath, O_RDWR | O_AT_END);
    if (file.isOpen() && file.size() == resumeOffset) {
      LOG_INF("PHTP", "Retrying interrupted image with HTTP Range from byte %u", (unsigned)resumeOffset);
      freeink::FetchSink sink;
      sink.write = [&](const uint8_t* data, size_t len) {
        if (written > maxResponse || len > maxResponse - written || file.write(data, len) != len) return false;
        written += len;
        return true;
      };
      sink.rewind = [&] {
        // The server ignored Range and sent a fresh 200: discard the partial
        // bytes before accepting any replacement body.
        file.close();
        written = 0;
        return Storage.openFileForWrite("PHTP", destPath, file);
      };
      sink.progress = progress;
      freeink::FetchOptions opts;
      opts.startOffset = resumeOffset;
      const auto resumed = freeink::fetchResumable(
          escapeUrl(url), opts,
          [](freeink::SecureHttpClient& client, bool) {
            client.setUserAgent("CrossPoint");
            client.setInsecure();
            client.setTimeout(30000);
          },
          sink, shouldAbort);
      if (file.isOpen()) {
        file.flush();
        file.close();
      }
      if (resumed.complete && !resumed.stopped && !resumed.aborted && resumed.bytes > 0 &&
          resumed.bytes <= maxResponse) {
        LOG_INF("PHTP", "Recovered partial image download: start=%u total=%u status=%d", (unsigned)resumeOffset,
                (unsigned)resumed.bytes, resumed.status);
        return resumed.status;
      }
      LOG_ERR("PHTP", "Partial image recovery failed: start=%u got=%u total=%u status=%d stopped=%d aborted=%d",
              (unsigned)resumeOffset, (unsigned)resumed.bytes, (unsigned)resumed.total, resumed.status, resumed.stopped,
              resumed.aborted);
    }
  }
  if (!writeOk || status < 0 || !http.responseComplete()) {
    LOG_ERR("PHTP", "API request (to file) failed: status=%d writeOk=%d complete=%d free=%u max=%u %s", status, writeOk,
            http.responseComplete(), (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap(), url.c_str());
    Storage.remove(destPath);
    return -1;
  }
  return status;
}

bool mintPasswordToken(freeink::SecureHttpClient* session, const std::string& url, const std::string& method,
                       const std::string& body, const Headers& headers, const std::string& tokenPath,
                       std::string& outToken, const std::function<bool()>& shouldAbort) {
  String response;
  constexpr size_t MAX_AUTH_RESPONSE = 8 * 1024;
  const int status = request(session, url, method, body, headers, response, MAX_AUTH_RESPONSE, nullptr, shouldAbort);
  if (status < 200 || status >= 300) return false;
  JsonDocument doc;
  if (deserializeJson(doc, response) != DeserializationError::Ok) return false;
  outToken = variantToString(resolvePath(doc.as<JsonVariantConst>(), tokenPath));
  return !outToken.empty();
}

}  // namespace pluginhttp
