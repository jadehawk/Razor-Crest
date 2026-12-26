#include "CoverToBmpConverter.h"

#include <FsHelpers.h>
#include <GifToBmpConverter.h>
#include <HalStorage.h>
#include <JpegToBmpConverter.h>
#include <Logging.h>
#include <PngToBmpConverter.h>

bool CoverToBmpConverter::coverFileToBmpFile(const std::string& imagePath, const std::string& destBmpPath,
                                             int thumbHeight, bool cropped, bool originalThresholds, GrayMode grayMode) {
  if (!Storage.exists(imagePath.c_str())) return false;

  const bool isBmp = FsHelpers::hasBmpExtension(imagePath);
  const bool isJpg = FsHelpers::hasJpgExtension(imagePath);
  const bool isPng = FsHelpers::hasPngExtension(imagePath);
  const bool isGif = FsHelpers::hasGifExtension(imagePath);
  if (!isBmp && !isJpg && !isPng && !isGif) return false;

  // Callers treat an existing destBmpPath as complete, so only a finished file may get that name.
  const std::string tempPath = destBmpPath + ".tmp";
  HalFile src, dst;
  if (!Storage.openFileForRead("CVR", imagePath, src) || !Storage.openFileForWrite("CVR", tempPath, dst)) {
    return false;
  }

  bool success = false;
  [[maybe_unused]] bool grayWritten = false;
#if defined(BOARD_HAS_PSRAM)
  const auto writeGray = [&] {
    if (!src.seek(0)) return false;
    if (isJpg) return thumbHeight > 0 ? JpegToBmpConverter::jpegFileToGray8BmpStreamWithSize(src, dst, thumbHeight * 0.6, thumbHeight) : JpegToBmpConverter::jpegFileToGray8BmpStream(src, dst, cropped);
    if (isPng) return thumbHeight > 0 ? PngToBmpConverter::pngFileToGray8BmpStreamWithSize(src, dst, thumbHeight * 0.6, thumbHeight) : PngToBmpConverter::pngFileToGray8BmpStream(src, dst, cropped);
    return false;
  };
  if (grayMode == GrayMode::Only && (isJpg || isPng)) {
    success = writeGray();
  } else
#endif
  if (isBmp) {
    uint8_t buf[128];
    int n;
    success = true;
    while ((n = src.read(buf, sizeof(buf))) > 0) {
      if (dst.write(buf, n) != static_cast<size_t>(n)) {
        success = false;
        break;
      }
    }
    if (n < 0) {
      success = false;
    }
  } else if (thumbHeight > 0) {
    // 1-bit thumbnails let Home draw without gray passes.
    const int targetWidth = thumbHeight * 0.6;
    const int targetHeight = thumbHeight;
    if (isJpg) {
      success = JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(src, dst, targetWidth, targetHeight);
    } else if (isPng) {
      success = PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(src, dst, targetWidth, targetHeight);
    } else if (isGif) {
      success = GifToBmpConverter::gifFileTo1BitBmpStreamWithSize(src, dst, targetWidth, targetHeight);
    }
  } else {
    if (isJpg) {
      success = JpegToBmpConverter::jpegFileToBmpStream(src, dst, cropped, originalThresholds);
    } else if (isPng) {
      success = PngToBmpConverter::pngFileToBmpStream(src, dst, cropped, originalThresholds);
    } else if (isGif) {
      success = GifToBmpConverter::gifFileToBmpStream(src, dst, cropped, originalThresholds);
    }
  }

#if defined(BOARD_HAS_PSRAM)
  if (success && grayMode == GrayMode::Append) grayWritten = writeGray();
#endif
  src.close();
  success = dst.close() && success;
#if CROSSPOINT_GRAY_UI || CROSSPOINT_GRAY_UI_FULL_TONE
  if (grayMode == GrayMode::Append) {
    success = success && Storage.replaceFile(tempPath.c_str(), destBmpPath.c_str());
    if (success) {
      const auto markerPath = destBmpPath + ".nogray";
      if (grayWritten) Storage.remove(markerPath.c_str());
      else {
        HalFile marker;
        if (Storage.openFileForWrite("CVR", markerPath, marker)) marker.close();
      }
    }
  } else
#endif
  success = success && Storage.rename(tempPath.c_str(), destBmpPath.c_str());

  if (!success) {
    LOG_ERR("CVR", "Failed to generate cover BMP: %s", destBmpPath.c_str());
    Storage.remove(tempPath.c_str());
  }

  return success;
}
