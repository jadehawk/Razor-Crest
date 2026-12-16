#pragma once

#include <HalStorage.h>

class Print;
class ZipFile;

class JpegToBmpConverter {
  static bool jpegFileToBmpStreamInternal(HalFile& jpegFile, Print& bmpOut, int targetWidth, int targetHeight,
                                          bool oneBit, bool crop = true, bool originalThresholds = false,
                                          bool lowMemory = false, bool gray8 = false);

 public:
  static bool jpegFileToBmpStream(HalFile& jpegFile, Print& bmpOut, bool crop = true, bool originalThresholds = false);
  // Reduced JPEGDEC MCU buffer for low-memory full-screen wallpaper conversions.
  static bool jpegFileToBmpStreamLowMemory(HalFile& jpegFile, Print& bmpOut, bool crop = true);
  // Convert to 1-bit BMP (black and white only, no grays) for fast home screen rendering
  static bool jpegFileTo1BitBmpStreamWithSize(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight,
                                              bool crop = true);
  static bool jpegFileToGray8BmpStreamLowMemory(HalFile& jpegFile, Print& bmpOut, int width, int height);
  static bool jpegFileTo1BitBmpStreamLowMemory(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth, int targetMaxHeight, bool crop = false);
  // Convert to an 8-bit grayscale BMP with the 1-bit thumbnail's size and crop
  static bool jpegFileToGray8BmpStreamWithSize(HalFile& jpegFile, Print& bmpOut, int targetMaxWidth,
                                               int targetMaxHeight);
  static bool jpegFileToGray8BmpStream(HalFile& jpegFile, Print& bmpOut, bool crop = true);
};
