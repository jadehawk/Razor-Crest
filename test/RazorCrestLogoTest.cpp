#include "images/RazorCrestLogoImage.h"

static_assert(sizeof(RAZOR_CREST_BOOT_LOGO_200) == 5000);
static_assert(sizeof(RAZOR_CREST_BOOT_LOGO_460) == 26680);
static_assert(sizeof(RAZOR_CREST_BOOT_LOGO_500) == 31500);
static_assert(sizeof(RAZOR_CREST_BOOT_LOGO_648) == 52488);

// Small panels use the same detailed master, never the old Logo120.
static_assert(selectRazorCrestLogoImage(240, 416).pixels == RAZOR_CREST_BOOT_LOGO_200);
static_assert(selectRazorCrestLogoImage(400, 600).size == 200);
static_assert(selectRazorCrestLogoImage(480, 800).pixels == RAZOR_CREST_BOOT_LOGO_460);
static_assert(selectRazorCrestLogoImage(528, 792).pixels == RAZOR_CREST_BOOT_LOGO_500);
static_assert(selectRazorCrestLogoImage(540, 960).size == 500);
static_assert(selectRazorCrestLogoImage(552, 768).size == 500);

#if defined(FREEINK_DEVICE_METALIO_EINK4_PLUS) && FREEINK_DEVICE_METALIO_EINK4_PLUS
static_assert(selectRazorCrestLogoImage(684, 1216).pixels == RAZOR_CREST_BOOT_LOGO_648);
static_assert(selectRazorCrestLogoImage(667, 1216).size == 500);
static_assert(selectRazorCrestLogoImage(684, 1049).size == 500);
#else
static_assert(selectRazorCrestLogoImage(684, 1216).size == 500);
#endif

int main() { return 0; }
