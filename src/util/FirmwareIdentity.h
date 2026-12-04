#pragma once

#ifndef CROSSPOINT_FIRMWARE_FAMILY
#define CROSSPOINT_FIRMWARE_FAMILY "crosspoint"
#endif

#ifndef CROSSPOINT_FIRMWARE_ID
#define CROSSPOINT_FIRMWARE_ID "Razor-Crest"
#endif

// OTA feed for this firmware. Upstream CrossPoint falls back to its own
// repository and asset prefix in OtaUpdater.cpp; Razor-Crest publishes its own
// release tags (razor-crest-v<base>-rN) and hyphenated asset labels.
#ifndef CROSSPOINT_OTA_REPO
#define CROSSPOINT_OTA_REPO "jadehawk/Razor-Crest"
#endif

#ifndef CROSSPOINT_OTA_ASSET_PREFIX
#define CROSSPOINT_OTA_ASSET_PREFIX "razor-crest-"
#endif

#ifndef CROSSPOINT_OTA_HYPHEN_BOARD_SUFFIXES
#define CROSSPOINT_OTA_HYPHEN_BOARD_SUFFIXES 1
#endif

#ifndef CROSSPOINT_PLUGIN_API_VERSION
#define CROSSPOINT_PLUGIN_API_VERSION 1
#endif

#if defined(CROSSPOINT_LOCALSEND) && CROSSPOINT_LOCALSEND
#define CROSSPOINT_LOCALSEND_CAPABILITY ",transfer.localsend.v1"
#else
#define CROSSPOINT_LOCALSEND_CAPABILITY ""
#endif

#ifndef CROSSPOINT_PLUGIN_CAPABILITIES
#define CROSSPOINT_PLUGIN_CAPABILITIES                                                                             \
  "catalog.lists,catalog.notices,catalog.bundle_install,catalog.version_tracking,catalog.compatibility,catalog."   \
  "images,"                                                                                                        \
  "catalog.cache,catalog.refresh,catalog.item_details,catalog.encoded_item_fields,catalog.list_index_mapping,"     \
  "catalog.list_requirements,catalog.server_paths,"                                                                \
  "catalog.hardware_filter.v1,catalog.package_variants.v1,stats."                                                   \
  "native.v1,ui.dashboard.v1,ui.dashboard.v2,"                                                                     \
  "theme.sd.v1,theme.metrics.v1,theme.images.v1,theme.composition.v1,theme.fonts.v1,"                              \
  "theme.font-family.v1,theme.settings-navigation.v1,theme.book-cover.v1,theme.menu-decoration.v1,"                \
  "theme.screen-decoration.v1,theme.screen-background.v1,theme.header-back.v1,theme.sleep-gallery.v1,theme.sleep-" \
  "grayscale.v1,"                                                                                                  \
  "theme.usb-scene.v1,theme.usb-grayscale.v1,ui.carousel.v1,home.book-carousel.v1,home.shortcuts."                 \
  "v1,wallpaper.packs.v1,ui.local-notes.v1" CROSSPOINT_LOCALSEND_CAPABILITY
#endif

namespace firmwareidentity {
inline constexpr const char* FAMILY = CROSSPOINT_FIRMWARE_FAMILY;
inline constexpr const char* ID = CROSSPOINT_FIRMWARE_ID;
inline constexpr int PLUGIN_API_VERSION = CROSSPOINT_PLUGIN_API_VERSION;
inline constexpr const char* PLUGIN_CAPABILITIES = CROSSPOINT_PLUGIN_CAPABILITIES;
}  // namespace firmwareidentity
