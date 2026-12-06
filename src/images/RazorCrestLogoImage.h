#pragma once

#include <cstdint>

#include "images/RazorCrestBootLogo.h"

struct RazorCrestLogoImage {
  const uint8_t* pixels;
  int size;
};

// Select pre-dithered artwork by physical portrait dimensions, not UI units.
inline constexpr RazorCrestLogoImage selectRazorCrestLogoImage(int width, int height) {
#if defined(FREEINK_DEVICE_METALIO_EINK4_PLUS) && FREEINK_DEVICE_METALIO_EINK4_PLUS
  if (width >= 668 && height >= 1050) return {RAZOR_CREST_BOOT_LOGO_648, 648};
#endif
  if (width >= 500 && height >= 720) return {RAZOR_CREST_BOOT_LOGO_500, 500};
  if (width >= 460 && height >= 700) return {RAZOR_CREST_BOOT_LOGO_460, 460};
  return {RAZOR_CREST_BOOT_LOGO_200, 200};
}
