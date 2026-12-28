#include "HttpDownloader.h"

#include <Arduino.h>
#include <Logging.h>
#include <ResumableFetch.h>
#include <WiFi.h>
#include <strings.h>

#include <algorithm>
#include <functional>
#include <string>
#include <string_view>

#include "WifiPowerSaveGuard.h"

extern "C" void wolfSSL_Arduino_Serial_Print(const char* const msg) { LOG_DBG("WOLFSSL", "%s", msg); }

namespace {
// Per-socket-op timeout. Some OPDS download endpoints are slow to send headers
// (>15s) and chunked catalogs stall mid-body, so 15s killed them. 60s gives
// slow servers room.
constexpr int HTTP_TIMEOUT_MS = 60000;

constexpr int MAX_REDIRECTS = 5;

// postForm response cap: token responses are small JSON; a misbehaving server
// must not balloon the heap.
constexpr size_t MAX_RESPONSE_BYTES = 4096;

void applyCommonClientSetup(freeink::SecureHttpClient& http) {
  http.setTimeout(HTTP_TIMEOUT_MS);
  http.setInsecure();
  // setUserAgent replaces SecureHttpClient's built-in UA; addHeader would
  // append a second User-Agent header, which strict servers reject (aiohttp
  // answers 400 "Duplicate 'User-Agent' header found").
  http.setUserAgent("CrossPoint-ESP32-" CROSSPOINT_VERSION);
}

// Written after every request, and read by the UI right after a failure.
int g_lastStatus = 0;
// Whether the last answer came from another origin than the request started at.
bool g_lastRedirected = false;
// Content-Disposition of the last successful GET response ("" when absent).
std::string g_lastContentDisposition;

// All HTTP(S) fetches go through wolfSSL (the firmware's only TLS stack: it
// speaks TLS 1.3 and reads large bodies reliably). Plain-http URLs still use a
// WiFiClient here, so this is safe for non-TLS targets too. A body cut short
// mid-transfer resumes with a Range request (see ResumableFetch.h).
HttpDownloader::DownloadError runGetSecure(const std::string& url, const std::string& username,
                                           const std::string& password,
                                           const std::vector<HttpDownloader::Header>& headers,
                                           const freeink::FetchSink& sink, const bool* cancelFlag = nullptr,
                                           size_t* bytesOut = nullptr, const bool downgradeRedirectsToHttp = false,
                                           freeink::SecureHttpClient** clientOut = nullptr,
                                           const std::function<bool()>& shouldAbort = nullptr) {
  if (WiFi.getMode() == WIFI_MODE_NULL || WiFi.status() != WL_CONNECTED) {
    LOG_ERR("HTTP", "Network request blocked: WiFi is not connected");
    return HttpDownloader::HTTP_ERROR;
  }
  WifiPowerSaveGuard psGuard;
  freeink::FetchOptions options;
  options.redirectToHttp = downgradeRedirectsToHttp;
  bool answeredBySameOrigin = true;
  // Instrument only GitHub extension release ZIPs. Do not expose redirect
  // query tokens and do not change the established plugin/book networking.
  const bool extensionZip = url.find(".crosspoint-theme.zip") != std::string::npos ||
                            url.find(".crosspoint-wallpaper.zip") != std::string::npos;
  const unsigned long fetchStart = millis();
  unsigned long previousAttemptStart = fetchStart;
  unsigned attempts = 0;
  const freeink::FetchResult result = freeink::fetchResumable(
      url, options,
      [&](freeink::SecureHttpClient& http, const bool sameOrigin) {
        if (clientOut) *clientOut = &http;
        answeredBySameOrigin = sameOrigin;
        if (extensionZip) {
          const unsigned long now = millis();
          LOG_INF("EXT", "HTTP request %u: preceding request/redirect=%lu ms", ++attempts, now - previousAttemptStart);
          previousAttemptStart = now;
        }
        applyCommonClientSetup(http);
        // Credentials and caller headers stay with the starting origin; a
        // redirect elsewhere (or to plain http) gets neither.
        if (sameOrigin) {
          if (!username.empty() && !password.empty()) http.setBasicAuth(username, password);
          for (const auto& h : headers) http.addHeader(h.first, h.second);
        }
        LOG_DBG("HTTP", "wolfSSL GET: %s (heap %u, max block %u)", url.c_str(), (unsigned)ESP.getFreeHeap(),
                (unsigned)ESP.getMaxAllocHeap());
      },
      sink, [&] { return (cancelFlag && *cancelFlag) || (shouldAbort && shouldAbort()); });
  if (bytesOut) *bytesOut = result.bytes;
  if (extensionZip) {
    LOG_INF("EXT", "HTTP final status=%d bytes=%u complete=%d requests=%u duration=%lu ms", result.status,
            static_cast<unsigned>(result.bytes), result.complete, attempts, millis() - fetchStart);
  }
  // FetchResult::status is -1 when no response arrived (bad URL, DNS, connect, TLS).
  g_lastStatus = result.status < 0 ? 0 : result.status;
  g_lastRedirected = !answeredBySameOrigin;

  if (result.aborted) return HttpDownloader::ABORTED;
  if (result.stopped) return HttpDownloader::FILE_ERROR;
  if (result.status == 401 || result.status == 403) {
    LOG_ERR("HTTP", "wolfSSL request unauthorized: status %d: %s", result.status, url.c_str());
    return HttpDownloader::UNAUTHORIZED;
  }
  if (result.status < 200 || result.status >= 300) {
    LOG_ERR("HTTP", "wolfSSL request failed: status %d: %s", result.status, url.c_str());
    return HttpDownloader::HTTP_ERROR;
  }
  if (!result.complete) {
    LOG_ERR("HTTP", "wolfSSL incomplete: got %zu of %zu bytes", result.bytes, result.total);
    return HttpDownloader::HTTP_ERROR;
  }
  return HttpDownloader::OK;
}

}  // namespace

int HttpDownloader::lastStatus() { return g_lastStatus; }

bool HttpDownloader::lastAnswerRedirected() { return g_lastRedirected; }

const std::string& HttpDownloader::lastContentDisposition() { return g_lastContentDisposition; }

bool HttpDownloader::fetchUrl(const std::string& url, const DataCallback& onData, const std::string& username,
                              const std::string& password, const std::vector<Header>& headers,
                              const std::function<bool()>& shouldAbort) {
  LOG_DBG("HTTP", "Fetching: %s", url.c_str());
  freeink::FetchSink sink;
  sink.write = onData;
  return runGetSecure(url, username, password, headers, sink, nullptr, nullptr, false, nullptr, shouldAbort) == OK;
}

bool HttpDownloader::fetchUrl(const std::string& url, const DataCallback& onData, const FetchOptions& options) {
  // OPDS fetches need what fetchResumable withholds: the final HTTP status
  // and a 401 body (auth documents are served as 401 bodies). Direct GET with
  // a manual redirect loop; catalog feeds are small enough that Range resume
  // isn't worth carrying here (books go through downloadToFile, which has it).
  WifiPowerSaveGuard psGuard;
  std::string current = url;
  const std::string startOrigin = freeink::fetchOrigin(url);
  int status = 0;
  bool sinkStopped = false;
  if (options.wwwAuthenticateOut) options.wwwAuthenticateOut->clear();
  for (int hop = 0; hop <= MAX_REDIRECTS; ++hop) {
    freeink::SecureHttpClient http;
    if (!http.begin(current)) {
      LOG_ERR("HTTP", "bad URL: %s", current.c_str());
      status = 0;
      break;
    }
    applyCommonClientSetup(http);
    // Credentials belong to the starting origin only: a redirect to another
    // origin (a CDN) must not receive them.
    if (freeink::fetchOrigin(current) == startOrigin) {
      if (!options.bearer.empty()) {
        http.addHeader("Authorization", "Bearer " + options.bearer);
      } else if (!options.username.empty() && !options.password.empty()) {
        http.setBasicAuth(options.username, options.password);
      }
      for (const auto& h : options.headers) http.addHeader(h.first, h.second);
    }
    if (!options.accept.empty()) http.addHeader("Accept", options.accept);
    if (!options.acceptLanguage.empty()) http.addHeader("Accept-Language", options.acceptLanguage);

    LOG_DBG("HTTP", "wolfSSL GET: %s", current.c_str());
    status = http.GET([&](const uint8_t* data, size_t len) {
      const int st = http.getStatus();
      const bool wanted = (st >= 200 && st < 300) || (options.captureErrorBody && st == 401);
      if (!wanted) return true;  // redirect or error body: drain
      if (!onData(data, len)) {
        sinkStopped = true;
        return false;
      }
      return true;
    });
    if (options.wwwAuthenticateOut) *options.wwwAuthenticateOut = http.getCombinedHeader("www-authenticate");
    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      const std::string location = http.getHeader("location");
      if (location.empty() || !freeink::SecureHttpClient::resolveUrl(current, location, current)) break;
      continue;
    }
    break;
  }
  g_lastStatus = status > 0 ? status : 0;
  g_lastRedirected = freeink::fetchOrigin(current) != startOrigin;
  if (options.statusOut) *options.statusOut = g_lastStatus;
  return status >= 200 && status < 300 && !sinkStopped;
}

#if CROSSPOINT_DESSEN_APPS
HttpDownloader::DownloadError HttpDownloader::downloadRestricted(const std::string& url, const std::string& destination,
                                                                 size_t* bytesOut, size_t maxBytes,
                                                                 const std::atomic<bool>* cancelFlag,
                                                                 const std::vector<Header>& headers) {
  if (bytesOut) *bytesOut = 0;
  const std::string temporary = destination + ".part";
  HalFile file;
  if (!Storage.openFileForWrite("DSN", temporary, file)) return FILE_ERROR;
  size_t written = 0;
  bool tooBig = false, writeFailed = false;
  const int status = request(
      "GET", url, headers, nullptr, 0,
      [&](const uint8_t* data, size_t size) {
        if (size > maxBytes - written) {
          tooBig = true;
          return false;
        }
        if (file.write(data, size) != size) {
          writeFailed = true;
          return false;
        }
        written += size;
        return true;
      },
      cancelFlag);
  const bool closed = file.close();
  if ((cancelFlag && cancelFlag->load(std::memory_order_relaxed)) ||
      status < 200 || status >= 300 || written == 0 || tooBig || writeFailed || !closed ||
      !Storage.replaceFile(temporary.c_str(), destination.c_str())) {
    Storage.remove(temporary.c_str());
    return cancelFlag && cancelFlag->load(std::memory_order_relaxed) ? ABORTED :
           tooBig ? TOO_BIG : writeFailed || !closed ? FILE_ERROR :
           status == 401 || status == 403 ? UNAUTHORIZED : HTTP_ERROR;
  }
  if (bytesOut) *bytesOut = written;
  return OK;
}

int HttpDownloader::request(const char* method, const std::string& url, const std::vector<Header>& headers,
                            const uint8_t* body, size_t bodySize, const DataCallback& onData,
                            const std::atomic<bool>* cancelFlag, const std::function<bool()>& shouldAbort) {
  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient http;
  if (!http.begin(url)) return 0;
  applyCommonClientSetup(http);
  bool hasContentType = false;
  for (const auto& [name, value] : headers) {
    if (strcasecmp(name.c_str(), "User-Agent") == 0) {
      http.setUserAgent(value);
    } else {
      http.addHeader(name, value);
    }
    hasContentType |= strcasecmp(name.c_str(), "Content-Type") == 0;
  }
  if (std::string_view(method) == "POST" && !hasContentType) {
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  }
  http.setFollowRedirects(0);  // destination grants never authorize a redirect
  const auto started = millis();
  http.setHeaderTimeout(15000);
  const int status = http.sendRequest(method, body, bodySize, onData, [&] {
    return (cancelFlag && cancelFlag->load(std::memory_order_relaxed)) || (shouldAbort && shouldAbort());
  });
  if (status <= 0 || !http.responseComplete()) {
    LOG_ERR("HTTP", "App request failed: method=%s body=%zu result=%d http_status=%d complete=%d "
                    "aborted=%d sink_aborted=%d content_length_known=%d content_length=%zu elapsed=%lu ms",
            method, bodySize, status, http.getStatus(), http.responseComplete(), http.aborted(),
            http.callbackAborted(), http.hasContentLength(), http.getContentLength(), millis() - started);
  }
  return status > 0 && http.responseComplete() ? status : 0;
}
#endif

bool HttpDownloader::postForm(const std::string& url, const std::string& formBody, std::string& outResponse,
                              int* statusOut) {
  WifiPowerSaveGuard psGuard;
  outResponse.clear();
  freeink::SecureHttpClient http;
  if (!http.begin(url)) {
    LOG_ERR("HTTP", "bad URL: %s", url.c_str());
    if (statusOut) *statusOut = 0;
    return false;
  }
  applyCommonClientSetup(http);
  http.addHeader("Content-Type", "application/x-www-form-urlencoded");
  LOG_DBG("HTTP", "wolfSSL POST: %s", url.c_str());
  const int status = http.sendRequest("POST", reinterpret_cast<const uint8_t*>(formBody.data()), formBody.size(),
                                      [&outResponse](const uint8_t* data, size_t len) {
                                        const size_t room =
                                            MAX_RESPONSE_BYTES - std::min(outResponse.size(), MAX_RESPONSE_BYTES);
                                        outResponse.append(reinterpret_cast<const char*>(data), std::min(len, room));
                                        return true;
                                      });
  if (statusOut) *statusOut = status > 0 ? status : 0;
  return status >= 200 && status < 300;
}

HttpDownloader::DownloadError HttpDownloader::postToFile(const std::string& url, const std::string& body,
                                                         const std::string& contentType, const std::string& destPath,
                                                         ProgressCallback progress, const bool* cancelFlag) {
  LOG_DBG("HTTP", "POST download: %s -> %s", url.c_str(), destPath.c_str());
  WifiPowerSaveGuard psGuard;

  const std::string partPath = destPath + ".part";
  Storage.remove(partPath.c_str());
  HalFile file;
  if (!Storage.openFileForWrite("HTTP", partPath.c_str(), file)) {
    LOG_ERR("HTTP", "Failed to open file for writing");
    return FILE_ERROR;
  }

  freeink::SecureHttpClient http;
  if (!http.begin(url)) {
    LOG_ERR("HTTP", "bad URL: %s", url.c_str());
    return HTTP_ERROR;
  }
  applyCommonClientSetup(http);
  http.addHeader("Content-Type", contentType);

  size_t downloaded = 0;
  bool writeFailed = false;
  const int status = http.sendRequest(
      "POST", reinterpret_cast<const uint8_t*>(body.data()), body.size(),
      [&](const uint8_t* data, size_t len) {
        const int st = http.getStatus();
        if (st < 200 || st >= 300) return true;  // drain the error body
        if (file.write(data, len) != len) {
          writeFailed = true;
          return false;
        }
        downloaded += len;
        if (progress && http.hasContentLength()) progress(downloaded, http.getContentLength());
        return true;
      },
      [cancelFlag] { return cancelFlag && *cancelFlag; });
  // Close before any remove() on the same path; DESTRUCTOR_CLOSES_FILE would
  // otherwise close only after the remove.
  if (file.isOpen()) file.close();

  DownloadError result = OK;
  if (http.aborted()) {
    result = ABORTED;
  } else if (writeFailed) {
    result = FILE_ERROR;
  } else if (status < 200 || status >= 300) {
    LOG_ERR("HTTP", "POST failed: status %d: %s", status, url.c_str());
    result = HTTP_ERROR;
  } else if (downloaded == 0) {
    LOG_ERR("HTTP", "no data received");
    result = HTTP_ERROR;
  } else if (http.hasContentLength() && downloaded != http.getContentLength()) {
    LOG_ERR("HTTP", "POST response incomplete: %zu of %zu bytes", downloaded, (size_t)http.getContentLength());
    result = HTTP_ERROR;
  }
  if (result != OK) {
    Storage.remove(partPath.c_str());
    return result;
  }
  if (!Storage.replaceFile(partPath.c_str(), destPath.c_str())) {
    LOG_ERR("HTTP", "Failed to move download into place: %s", destPath.c_str());
    Storage.remove(partPath.c_str());
    return FILE_ERROR;
  }
  LOG_DBG("HTTP", "Downloaded %zu bytes", downloaded);
  return OK;
}

HttpDownloader::DownloadError HttpDownloader::downloadToFile(
    const std::string& url, const std::string& destPath, ProgressCallback progress, const bool* cancelFlag,
    const std::string& username, const std::string& password, const std::vector<Header>& headers,
    bool downgradeRedirectsToHttp, size_t* bytesOut, size_t maxBytes, const std::function<bool()>& shouldAbort) {
  if (bytesOut) *bytesOut = 0;
  LOG_DBG("HTTP", "Downloading: %s -> %s", url.c_str(), destPath.c_str());

  // Stage in <dest>.part: a failed or cancelled download never replaces an
  // existing copy, and a partial file never sits under the real name.
  const std::string partPath = destPath + ".part";
  Storage.remove(partPath.c_str());
  HalFile file;
  if (!Storage.openFileForWrite("HTTP", partPath.c_str(), file)) {
    LOG_ERR("HTTP", "Failed to open file for writing");
    return FILE_ERROR;
  }

  size_t written = 0;
  bool tooBig = false;
  // fetchResumable hides response headers, but the client it configures is
  // alive while its body reaches the sink, so read Content-Disposition there.
  g_lastContentDisposition.clear();
  freeink::SecureHttpClient* client = nullptr;
  freeink::FetchSink sink;
  sink.write = [&](const uint8_t* data, size_t len) {
    if (client) {
      std::string value = client->getCombinedHeader("content-disposition");
      if (!value.empty() || client->getStatus() != 206) g_lastContentDisposition = std::move(value);
      client = nullptr;
    }
    if (len > maxBytes - written) {
      tooBig = true;
      return false;
    }
    if (file.write(data, len) != len) return false;
    written += len;
    return true;
  };
  // Reopening for write truncates: the server restarted the body from byte 0.
  sink.rewind = [&] {
    written = 0;
    file.close();
    return Storage.openFileForWrite("HTTP", partPath.c_str(), file);
  };
  sink.progress = progress;

  size_t downloaded = 0;
  const DownloadError result = runGetSecure(url, username, password, headers, sink, cancelFlag, &downloaded,
                                            downgradeRedirectsToHttp, &client, shouldAbort);
  // Close before any remove() on the same path; DESTRUCTOR_CLOSES_FILE would
  // otherwise close only after the remove. A failed rewind leaves no open handle.
  if (file.isOpen()) file.close();

  if (tooBig || result != OK) {
    Storage.remove(partPath.c_str());
    return tooBig ? TOO_BIG : result;
  }
  if (downloaded == 0) {
    LOG_ERR("HTTP", "no data received");
    Storage.remove(partPath.c_str());
    return HTTP_ERROR;
  }
  if (!Storage.replaceFile(partPath.c_str(), destPath.c_str())) {
    LOG_ERR("HTTP", "Failed to move download into place: %s", destPath.c_str());
    Storage.remove(partPath.c_str());
    return FILE_ERROR;
  }
  LOG_DBG("HTTP", "Downloaded %zu bytes", downloaded);
  if (bytesOut) *bytesOut = downloaded;
  return OK;
}
