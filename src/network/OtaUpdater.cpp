#include "OtaUpdater.h"

// clang-format off
// HttpDownloader.h pulls Arduino/SdFat, whose macros collide with lwip's
// ip4_addr.h unless seen first. Pin this order; clang-format would otherwise sort
// the local header last and break the build.
#include "HttpDownloader.h"
#include <BoardConfig.h>
#include <Logging.h>
#include <Memory.h>
#include <ReleaseJsonParser.h>
#include <esp_ota_ops.h>
// clang-format on

#include <algorithm>
#include <cstring>
#include <string>

#include "FirmwareBoardTag.h"
#include "FirmwareFlasher.h"
#include "OtaVersion.h"
#include "util/FirmwareIdentity.h"

// Upstream CrossPoint defaults; a fork overrides these in FirmwareIdentity.h.
#ifndef CROSSPOINT_OTA_REPO
#define CROSSPOINT_OTA_REPO "crosspoint-reader/crosspoint-reader"
#endif
#ifndef CROSSPOINT_OTA_ASSET_PREFIX
#define CROSSPOINT_OTA_ASSET_PREFIX "crosspoint-"
#endif
#ifndef CROSSPOINT_OTA_HYPHEN_BOARD_SUFFIXES
#define CROSSPOINT_OTA_HYPHEN_BOARD_SUFFIXES 0
#endif

namespace {
constexpr char latestReleaseUrl[] = "https://api.github.com/repos/" CROSSPOINT_OTA_REPO "/releases/latest";
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
constexpr char nightlyFeedUrl[] = "https://jadehawk.github.io/Razor-Crest/latest-nightly-shared-plus.json";
#else
constexpr char nightlyFeedUrl[] = "https://jadehawk.github.io/Razor-Crest/latest-nightly.json";
#endif

}  // namespace

OtaUpdater::OtaUpdaterError OtaUpdater::checkForUpdate(const otaversion::Channel channel) {
  selectedChannel = channel;
  updateAvailable = false;
  latestVersion.clear();
  publishedDate[0] = '\0';
  otaUrl.clear();
  otaSize = 0;
  processedSize.store(0, std::memory_order_relaxed);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  // Only Razor-Crest Nightly images use this device's expanded OTA layout.
  if (channel != otaversion::Channel::Nightly) return NO_UPDATE;
  const auto* running = esp_ota_get_running_partition();
  const auto* next = esp_ota_get_next_update_partition(nullptr);
  if (!running || !next || running->size != 0x7B0000 || next->size != 0x7B0000 ||
      !((running->address == 0x10000 && next->address == 0x7C0000) ||
        (running->address == 0x7C0000 && next->address == 0x10000))) {
    LOG_ERR("OTA", "Unexpected Plus partition layout; install using the web flasher");
    return PARTITION_LAYOUT_ERROR;
  }
#endif
  LOG_DBG("OTA", "Checking for %s update (current: %s)", channel == otaversion::Channel::Nightly ? "nightly" : "stable",
          CROSSPOINT_VERSION);

  // Stream the ~32KB release JSON straight into the parser as it arrives.
  // Buffering the whole body in a std::string would add a growing allocation
  // on top of the TLS session's heap during the fetch; with -fno-exceptions an
  // OOM there aborts. fetchUrl handles the verified-https GET, redirects, and
  // User-Agent (see HttpDownloader).
  // Heap-allocated: the parser embeds a 2 KB JSON token buffer.
  auto releaseParserPtr = makeUniqueNoThrow<ReleaseJsonParser>();
  if (!releaseParserPtr) {
    LOG_ERR("OTA", "OOM: release parser");
    return OOM_ERROR;
  }
  ReleaseJsonParser& releaseParser = *releaseParserPtr;
  releaseParser.setFirmwareAssetName("");
  // Asset names are <prefix><version><device>.bin: crosspoint- upstream and
  // razor-crest- in this fork. The combined C3 image uses x3-x4; other suffixes
  // match the firmware board tag.
  char assetSuffix[24] = {};
  if (!otaversion::buildBoardAssetSuffix(board_tag::boardName(), board_tag::boardNameLen(),
                                         CROSSPOINT_OTA_HYPHEN_BOARD_SUFFIXES != 0, assetSuffix, sizeof(assetSuffix))) {
    LOG_ERR("OTA", "Board name too long for release asset suffix");
    return INTERNAL_UPDATE_ERROR;
  }
  char assetName[ReleaseJsonParser::kNameCapacity] = {};
  bool assetNameSet = false;
  const char* const feedUrl = channel == otaversion::Channel::Nightly ? nightlyFeedUrl : latestReleaseUrl;
  const bool ok = HttpDownloader::fetchUrl(feedUrl, [&](const uint8_t* data, size_t len) {
    size_t offset = 0;
    while (!assetNameSet && offset < len) {
      releaseParser.feed(reinterpret_cast<const char*>(data + offset), 1);
      offset++;
      if (releaseParser.foundTag()) {
        if (otaversion::buildAssetName(CROSSPOINT_OTA_ASSET_PREFIX, releaseParser.getTagName(), assetSuffix, assetName,
                                       sizeof(assetName))) {
          releaseParser.setFirmwareAssetName(assetName);
        } else {
          LOG_ERR("OTA", "Release tag too long for asset name");
        }
        assetNameSet = true;
      }
    }
    if (offset < len) releaseParser.feed(reinterpret_cast<const char*>(data + offset), len - offset);
    return true;
  });
  if (!ok) {
    LOG_ERR("OTA", "Release check fetch failed");
    return HTTP_ERROR;
  }

  LOG_DBG("OTA", "Parser results: tag=%s firmware=%s", releaseParser.foundTag() ? "yes" : "no",
          releaseParser.foundFirmware() ? "yes" : "no");

  if (!releaseParser.foundTag()) {
    LOG_ERR("OTA", "No tag_name in release JSON");
    return JSON_PARSE_ERROR;
  }

  latestVersion = releaseParser.getTagName();
  memcpy(publishedDate, releaseParser.getPublishedDate(), sizeof(publishedDate));
  if (!releaseParser.foundFirmware()) {
    LOG_INF("OTA", "No %s asset in latest release", assetName);
    return NO_UPDATE;
  }

  otaUrl = releaseParser.getFirmwareUrl();
  otaSize = releaseParser.getFirmwareSize();
  totalSize = otaSize;
  updateAvailable = true;

  LOG_DBG("OTA", "Found update: tag=%s size=%zu", latestVersion.c_str(), otaSize);
  LOG_DBG("OTA", "Firmware URL: %s", otaUrl.c_str());
  return OK;
}

bool OtaUpdater::isUpdateNewer() const {
  if (!updateAvailable || latestVersion.empty()) return false;
  return otaversion::isNewerForChannel(latestVersion.c_str(), CROSSPOINT_VERSION, selectedChannel);
}

const std::string& OtaUpdater::getLatestVersion() const { return latestVersion; }

OtaUpdater::OtaUpdaterError OtaUpdater::installUpdate(ProgressCallback onProgress, void* ctx,
                                                    CancelCallback shouldCancel, ProgressCallback onFinalizing) {
  if (!isUpdateNewer()) {
    return UPDATE_OLDER_ERROR;
  }

  // esp_https_ota is hardwired to esp-tls/mbedTLS, whose precompiled build on this
  // package can't negotiate TLS 1.3 (see SecureClient.h). Drive the OTA partition
  // ourselves and stream the firmware through HttpDownloader, which runs over
  // wolfSSL when FREEINK_NET_WOLFSSL is set, reusing its redirect handling for the
  // GitHub -> CDN hop.
  const esp_partition_t* updatePartition = esp_ota_get_next_update_partition(nullptr);
  if (!updatePartition) {
    LOG_ERR("OTA", "No OTA partition available");
    return INTERNAL_UPDATE_ERROR;
  }

  if (otaSize > updatePartition->size) {
    LOG_ERR("OTA", "Firmware size does not fit the inactive OTA slot");
    return INTERNAL_UPDATE_ERROR;
  }
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (selectedChannel != otaversion::Channel::Nightly || otaSize == 0 || updatePartition->size != 0x7B0000) {
    return INTERNAL_UPDATE_ERROR;
  }
#endif

  bool cancelled = false;
  const auto pollCancel = [&] {
    if (!cancelled && shouldCancel) cancelled = shouldCancel(ctx);
    return cancelled;
  };
  if (pollCancel()) return CANCELLED;

  esp_ota_handle_t otaHandle = 0;
  esp_err_t esp_err = esp_ota_begin(updatePartition, OTA_SIZE_UNKNOWN, &otaHandle);
  if (esp_err != ESP_OK) {
    LOG_ERR("OTA", "esp_ota_begin failed: %s", esp_err_to_name(esp_err));
    return INTERNAL_UPDATE_ERROR;
  }

  processedSize.store(0, std::memory_order_relaxed);
  int lastReportedPct = -1;
  bool flashOk = true;
  // The image streams in chunks; only the first bytes carry the header. Buffer
  // the first 14 bytes so we can read chip_id (esp_image_header_t offset 12)
  // and reject a wrong-MCU image before it overwrites the OTA partition.
  uint8_t hdr[14];
  size_t hdrLen = 0;
  bool wrongChip = false;
  // All S3 boards share a chip_id, so also scan the stream for the embedded
  // board tag (FirmwareBoardTag.h). An untagged image passes; a tag naming a
  // different board aborts the download. The wrong image may partially land in
  // the inactive OTA slot, but esp_ota_abort() below means it never becomes
  // the boot target.
  board_tag::Scanner tagScanner;
  const bool fetchOk = HttpDownloader::fetchUrl(otaUrl, [&](const uint8_t* data, size_t len) {
    if (pollCancel()) return false;
    if (hdrLen < sizeof(hdr)) {
      const size_t take = std::min(len, sizeof(hdr) - hdrLen);
      std::memcpy(hdr + hdrLen, data, take);
      hdrLen += take;
      if (hdrLen == sizeof(hdr)) {
        uint16_t imageChip;
        std::memcpy(&imageChip, hdr + 12, sizeof(imageChip));
        const uint16_t deviceChip = firmware_flash::runningPartitionChipId();
        if (deviceChip != 0xFFFF && imageChip != deviceChip) {
          LOG_ERR("OTA", "wrong chip: image=0x%04X device=0x%04X", imageChip, deviceChip);
          wrongChip = true;
          return false;  // abort the transfer
        }
      }
    }
    tagScanner.feed(data, len);
    if (tagScanner.mismatch()) {
      LOG_ERR("OTA", "wrong board: image=%s device=%.*s", tagScanner.foundName(),
              static_cast<int>(board_tag::boardNameLen()), board_tag::boardName());
      return false;  // abort the transfer
    }
    if (esp_ota_write(otaHandle, data, len) != ESP_OK) {
      flashOk = false;
      return false;  // abort the transfer
    }
    const size_t processed = processedSize.fetch_add(len, std::memory_order_relaxed) + len;
    // Fire the callback only on whole-percent change. Per-chunk updates wake the
    // render task, whose framebuffer work contends with TLS on the internal arena,
    // and e-ink can't repaint faster than a percent tick anyway.
    if (onProgress && totalSize > 0) {
      const int pct = static_cast<int>(static_cast<uint64_t>(processed) * 100 / totalSize);
      if (pct != lastReportedPct) {
        lastReportedPct = pct;
        onProgress(ctx);
      }
    }
    return true;
  }, "", "", {}, pollCancel);

  // A cancelled stream must never reach image verification or boot selection.
  if (pollCancel()) {
    LOG_INF("OTA", "Update cancelled; leaving active firmware unchanged");
    esp_ota_abort(otaHandle);
    return CANCELLED;
  }

  if (wrongChip || tagScanner.mismatch()) {
    LOG_ERR("OTA", "Firmware install aborted: wrong device");
    esp_ota_abort(otaHandle);
    return WRONG_DEVICE_ERROR;
  }

  if (!fetchOk || !flashOk) {
    LOG_ERR("OTA", "Firmware install failed (%s)", flashOk ? "download" : "flash write");
    esp_ota_abort(otaHandle);
    return flashOk ? HTTP_ERROR : INTERNAL_UPDATE_ERROR;
  }

  if (onFinalizing) onFinalizing(ctx);
  esp_err = esp_ota_end(otaHandle);  // verifies the written image
  if (esp_err != ESP_OK) {
    LOG_ERR("OTA", "esp_ota_end failed: %s", esp_err_to_name(esp_err));
    return INTERNAL_UPDATE_ERROR;
  }

  esp_err = esp_ota_set_boot_partition(updatePartition);
  if (esp_err != ESP_OK) {
    LOG_ERR("OTA", "esp_ota_set_boot_partition failed: %s", esp_err_to_name(esp_err));
    return INTERNAL_UPDATE_ERROR;
  }

  LOG_INF("OTA", "Update completed");
  return OK;
}
