#if FREEINK_DEVICE_METALIO_EINK4_PLUS
#include <AudioListing.h>
#endif
#include "ThemeScene.h"

#include <ArduinoJson.h>
#include <Bitmap.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalGPIO.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <esp_random.h>

#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <utility>

#include "CrossPointSettings.h"
#include "RecentBooksStore.h"
#include "ThemeFonts.h"
#include "components/UITheme.h"
#include "components/home/HomeLayoutPackage.h"
#include "components/icons/book.h"
#include "components/icons/headerIcons.h"
#include "fontIds.h"
#include "util/BookProgress.h"
#include "util/SleepGallerySelection.h"
#include "util/ThemeSleepDirectory.h"

namespace {
constexpr size_t MAX_SCENE_JSON = 12288;
constexpr const char* REGION_NAMES[] = {"header", "home", "boot", "sleep", "hints", "screen", "screen_background",
                                        "usb"};

// These are generic visual primitives driven by the selected theme's style values.
void drawChamfer(const GfxRenderer& renderer, int x, int y, int w, int h, int cut, bool black, bool filled) {
  if (w <= 0 || h <= 0) return;
  cut = std::max(0, std::min({cut, w / 3, h / 3}));
  if (!cut) {
    if (filled)
      renderer.fillRect(x, y, w, h, black);
    else
      renderer.drawRect(x, y, w, h, black);
    return;
  }
  const int xs[6] = {x + cut, x + w - 1, x + w - 1, x + w - 1 - cut, x, x};
  const int ys[6] = {y, y, y + h - 1 - cut, y + h - 1, y + h - 1, y + cut};
  if (filled)
    renderer.fillPolygon(xs, ys, 6, black);
  else
    for (int i = 0; i < 6; ++i) {
      const int next = (i + 1) % 6;
      renderer.drawLine(xs[i], ys[i], xs[next], ys[next], black);
    }
}

void paintIcon(const GfxRenderer& renderer, const uint8_t* bitmap, const int x, const int y, const bool black) {
  constexpr int size = 32;
  for (int row = 0; row < size; ++row) {
    for (int col = 0; col < size; ++col) {
      const uint8_t value = bitmap[row * 4 + col / 8];
      if (!(value & (0x80u >> (col & 7)))) renderer.drawPixel(x + size - 1 - row, y + col, black);
    }
  }
}

std::string upperAscii(const std::string& original) {
  std::string result = original;
  for (char& character : result) {
    if (character >= 'a' && character <= 'z') character -= ('a' - 'A');
  }
  return result;
}

bool safeResource(const char* path, const std::string& id) {
  if (!path || strlen(path) > 150 || strstr(path, "..") || strstr(path, "//") || strchr(path, '\\') ||
      strchr(path, ':'))
    return false;
  const std::string own = "themes/" + id + "/assets/";
  const bool privateAsset = strncmp(path, own.c_str(), own.size()) == 0;
  const bool shared = strncmp(path, "shared/assets/", 14) == 0;
  if (!privateAsset && !shared) return false;
  const char* suffix = strrchr(path, '.');
  if (!suffix || strcmp(suffix, ".cpb") != 0) return false;
  for (const char* p = path; *p; ++p) {
    const char c = *p;
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' ||
          c == '.' || c == '/'))
      return false;
  }
  return true;
}

bool allowed(const char* value, const char* const* possibilities, size_t count) {
  if (!value) return false;
  for (size_t i = 0; i < count; ++i)
    if (strcmp(value, possibilities[i]) == 0) return true;
  return false;
}

bool safeFontPath(const char* path, const std::string& id) {
  if (!path || strlen(path) > 150 || strstr(path, "..") || strstr(path, "//") || strchr(path, '\\') ||
      strchr(path, ':'))
    return false;
  const std::string prefix = "themes/" + id + "/fonts/";
  if (strncmp(path, prefix.c_str(), prefix.size())) return false;
  const char* ext = strrchr(path, '.');
  if (!ext || strcmp(ext, ".cpfont")) return false;
  for (const char* p = path; *p; ++p) {
    const char c = *p;
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_' ||
          c == '.' || c == '/'))
      return false;
  }
  return true;
}

bool checkFontHeader(const std::string& path) {
  HalFile file;
  if (!Storage.openFileForRead("THEME", path, file)) return false;
  if (file.fileSize64() < 64 || file.fileSize64() > 200u * 1024u) return false;
  uint8_t header[32];
  if (file.read(header, sizeof(header)) != sizeof(header)) return false;
  constexpr uint8_t magic[] = {'C', 'P', 'F', 'O', 'N', 'T', 0, 0};
  const unsigned version = static_cast<unsigned>(header[8]) | (static_cast<unsigned>(header[9]) << 8);
  return !memcmp(header, magic, sizeof(magic)) && version == 4 && header[12] >= 1 && header[12] <= 4;
}

bool validOpKeys(JsonObjectConst json, const char* kind) {
  const char* const common[] = {"op", "color", "anchor", "offset"};
  const char* const rectangle[] = {"width", "height"};
  const char* const bitmap[] = {"asset", "fit", "paint", "max_width", "max_height"};
  const char* const text[] = {"source", "value", "font", "tracking", "max_width", "plate"};
  const char* const line[] = {"thickness", "orientation"};
  const char* const book[] = {"variant", "badge_asset"};
  const char* const progress[] = {"source", "thickness"};
  const char* const* extra = nullptr;
  size_t count = 0;
  if (!strcmp(kind, "rect")) {
    extra = rectangle;
    count = 2;
  } else if (!strcmp(kind, "bitmap")) {
    extra = bitmap;
    count = 5;
  } else if (!strcmp(kind, "text")) {
    extra = text;
    count = 6;
  } else if (!strcmp(kind, "line")) {
    extra = line;
    count = 2;
  } else if (!strcmp(kind, "book-card")) {
    extra = book;
    count = 2;
  } else if (!strcmp(kind, "progress")) {
    extra = progress;
    count = 2;
  } else if (strcmp(kind, "fill"))
    return false;
  for (JsonPairConst member : json) {
    const char* key = member.key().c_str();
    if (!allowed(key, common, 4) && !allowed(key, extra, count)) return false;
  }
  return true;
}

int anchorPart(const char* anchor, bool x) {
  if (!anchor) return 0;
  if (x) {
    if (strstr(anchor, "right")) return 2;
    if (!strcmp(anchor, "center") || !strcmp(anchor, "top") || !strcmp(anchor, "bottom")) return 1;
  } else {
    if (strstr(anchor, "bottom")) return 2;
    if (!strcmp(anchor, "center") || !strcmp(anchor, "left") || !strcmp(anchor, "right")) return 1;
  }
  return 0;
}

bool checkOffset(JsonVariantConst raw, int& x, int& y) {
  if (raw.isNull()) {
    x = 0;
    y = 0;
    return true;
  }
  JsonArrayConst values = raw.as<JsonArrayConst>();
  if (values.isNull() || values.size() != 2 || !values[0].is<int>() || !values[1].is<int>()) return false;
  x = values[0].as<int>();
  y = values[1].as<int>();
  return x >= -1024 && x <= 1024 && y >= -1024 && y <= 1024;
}

int anchored(int origin, int size, int objectSize, int part, int offset) {
  if (part == 2) return origin + size - objectSize + offset;
  if (part == 1) return origin + (size - objectSize) / 2 + offset;
  return origin + offset;
}

bool isDeclared(JsonArrayConst files, const char* path) {
  if (files.isNull()) return false;
  for (JsonVariantConst member : files) {
    const char* file = member.as<const char*>();
    if (file && strcmp(file, path) == 0) return true;
  }
  return false;
}
// Counts verified theme CPBs without retaining filenames; the same directory
// is scanned again to locate the randomly selected file on sleep entry.
bool findThemeSleepImage(const std::string& fullDir, const std::string& id, const int requested, std::string& selected,
                         int& total, const bool verify) {
  auto dir = Storage.open(fullDir.c_str());
  if (!dir || !dir.isDirectory()) return false;
  total = 0;
  selected.clear();
  bool firstBmp = false;
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (file.isDirectory()) return false;  // No nested paths.
    char name[96] = {};
    file.getName(name, sizeof(name));
    const std::string relative = themesleep::folder(id) + "/" + name;
    if (!themesleep::image(relative, id)) return false;
    const bool isBmp = relative.compare(relative.size() - 4, 4, ".bmp") == 0;
    if (total == 0) firstBmp = isBmp;
    if (isBmp != firstBmp) return false;  // Never mix grayscale and CPB galleries.
    const std::string path = fullDir + "/" + name;
    if (verify) {
      if (relative.compare(relative.size() - 4, 4, ".bmp") == 0) {
        HalFile source;
        if (!Storage.openFileForRead("THEME", path, source) || source.fileSize() > 2 * 1024 * 1024) return false;
        Bitmap bmp(source);
        if (bmp.parseHeaders() != BmpReaderError::Ok || !bmp.hasGreyscale() || bmp.getWidth() > 1024 ||
            bmp.getHeight() > 1024)
          return false;
      } else if (!themebitmap::probe(path)) {
        return false;
      }
    }
    if (total == requested) selected = path;
    if (total == INT_MAX) return false;  // integer index protection, not gallery policy.
    ++total;
  }
  return total > 0;
}
}  // namespace

bool ThemeScene::load(const std::string& themeJsonPath) {
  for (auto& region : regions) region.clear();
  homeSceneNames = home_scenes::Registry{};
  for (auto& scene : namedHomeScenes) scene.clear();
  lastSleepIndex = -1;
  cornerCut = 0;
  cardCut = 0;
  rowCut = 0;
  hintCut = 0;
  carouselRailWidth = 8;
  carouselConfigured = false;
  carouselEnabled = false;
  rowSeparators = false;
  settingsNavigationTabs = false;
  menuDoubleOutline = false;
  backStyle = HeaderBackStyle::Emblem;
  menuFooterFile.clear();
  homeLayoutFile.clear();
  homeWallpaperFile.clear();
  homeBackgroundCapability = false;
  menuFooterTouchFile.clear();
  screenTouchFile.clear();
  usbGrayFile.clear();
  sleepGrayDirectory.clear();
  sleepGrayId.clear();
  fonts = {};
  const size_t index = themeJsonPath.rfind("/themes/");
  if (index == std::string::npos) return false;
  const std::string base = themeJsonPath.substr(0, index);
  const std::string rest = themeJsonPath.substr(index + 8);
  const size_t slash = rest.find('/');
  if (slash == std::string::npos || rest.substr(slash) != "/theme.json") return false;
  const std::string id = rest.substr(0, slash);

  std::string raw;
  if (!Storage.readFileToString("THEME", themeJsonPath, MAX_SCENE_JSON, raw)) return false;
  JsonDocument doc;
  if (deserializeJson(doc, raw, DeserializationOption::NestingLimit(7)) != DeserializationError::Ok) return false;
  JsonObjectConst styles = doc["styles"].as<JsonObjectConst>();
  // Metrics-only collections from Stage A have no styles object.
  if (!styles.isNull()) {
    if (styles.size() > 18) return false;
    const char* corners = styles["corners"] | "square";
    if (!strcmp(corners, "chamfer")) {
      if (!styles["chamfer_cut"].is<int>()) return false;
      cornerCut = styles["chamfer_cut"].as<int>();
      if (cornerCut < 0 || cornerCut > 32) return false;
    } else if (strcmp(corners, "square") && strcmp(corners, "rounded")) {
      return false;
    }
    // Per-element cuts are optional. Older theme packages retain their
    // original universal chamfer_cut value.
    const auto getCut = [&](const char* key, int& out) -> bool {
      if (styles[key].isNull()) {
        out = cornerCut;
        return true;
      }
      if (!styles[key].is<int>()) return false;
      out = styles[key].as<int>();
      return out >= 0 && out <= 32;
    };
    if (!getCut("chamfer_card_cut", cardCut) || !getCut("chamfer_row_cut", rowCut) ||
        !getCut("chamfer_hint_cut", hintCut))
      return false;
    if (!styles["row_separators"].isNull() && !styles["row_separators"].is<bool>()) return false;
    rowSeparators = styles["row_separators"] | false;
    if (!styles["book_carousel"].isNull()) {
      if (!styles["book_carousel"].is<bool>()) return false;
      carouselConfigured = true;
      carouselEnabled = styles["book_carousel"].as<bool>();
    }
    if (!styles["settings_navigation"].isNull() && !styles["settings_navigation"].is<const char*>()) return false;
    const char* navigation = styles["settings_navigation"] | "list";
    if (strcmp(navigation, "list") && strcmp(navigation, "tabs")) return false;
    settingsNavigationTabs = strcmp(navigation, "tabs") == 0;
    if (!styles["menu_double_outline"].isNull() && !styles["menu_double_outline"].is<bool>()) return false;
    menuDoubleOutline = styles["menu_double_outline"] | false;
    if (!styles["book_carousel_rail_px"].isNull()) {
      if (!styles["book_carousel_rail_px"].is<int>()) return false;
      carouselRailWidth = styles["book_carousel_rail_px"].as<int>();
      if (carouselRailWidth < 4 || carouselRailWidth > 12) return false;
    }
    if (!styles["header_back_style"].isNull()) {
      const char* value = styles["header_back_style"].as<const char*>();
      if (!value) return false;
      if (!strcmp(value, "arrow"))
        backStyle = HeaderBackStyle::Arrow;
      else if (!strcmp(value, "emblem"))
        backStyle = HeaderBackStyle::Emblem;
      else if (!strcmp(value, "both"))
        backStyle = HeaderBackStyle::Both;
      else
        return false;
    }
  }
  JsonObjectConst assets = doc["assets"].as<JsonObjectConst>();
  JsonObjectConst rawRegions = doc["regions"].as<JsonObjectConst>();
  if (assets.isNull() || rawRegions.isNull() || assets.size() > 16 || rawRegions.size() > 8) return false;

  std::string manifestRaw;
  if (!Storage.readFileToString("THEME", base + "/manifest.json", MAX_SCENE_JSON, manifestRaw)) return false;
  JsonDocument manifest;
  if (deserializeJson(manifest, manifestRaw, DeserializationOption::NestingLimit(6)) != DeserializationError::Ok)
    return false;
  JsonArrayConst files = manifest["files"].as<JsonArrayConst>();
  if (files.isNull() || files.size() > 64) return false;
  // Additional artwork is declared, validated and cached like every other
  // theme asset. It must be a scalar path under this package.
  const char* footerRole = styles.isNull() ? nullptr : styles["menu_footer_asset"].as<const char*>();
  if (!styles.isNull() && !styles["menu_footer_asset"].isNull() && !footerRole) return false;
  if (footerRole) {
    JsonVariantConst resource = assets[footerRole];
    const char* path = resource.as<const char*>();
    if (!path || !safeResource(path, id) || !isDeclared(files, path)) return false;
    menuFooterFile = base + "/" + path;
  }

  // A theme may request its Settings presentation only when it advertises
  // the corresponding generic firmware capability in its own manifest entry.
  const bool declaredSettingsLayout = !styles.isNull() && !styles["settings_navigation"].isNull();
  bool advertisedSettingsLayout = false;
  bool advertisedFontFamily = false;
  bool advertisedMenuDecor = false;
  bool advertisedScreenDecor = false;
  bool advertisedScreenBackground = false;
  bool advertisedHeaderBack = false;
  bool advertisedSleepGallery = false;
  bool advertisedSleepGray = false;
  bool advertisedUsbScene = false;
  bool advertisedUsbGray = false;
  bool advertisedHomeLayout = false;
  bool advertisedHomeWidgets = false;
  bool advertisedHomeBackground = false;
  JsonArrayConst themeEntries = manifest["themes"].as<JsonArrayConst>();
  if (themeEntries.isNull()) return false;
  for (JsonVariantConst entry : themeEntries) {
    const char* listedId = entry["id"] | "";
    if (strcmp(listedId, id.c_str()) != 0) continue;
    JsonArrayConst required = entry["requires"].as<JsonArrayConst>();
    for (JsonVariantConst cap : required) {
      const char* name = cap.as<const char*>();
      if (name && strcmp(name, "theme.settings-navigation.v1") == 0) advertisedSettingsLayout = true;
      if (name && strcmp(name, "theme.font-family.v1") == 0) advertisedFontFamily = true;
      if (name && strcmp(name, "theme.menu-decoration.v1") == 0) advertisedMenuDecor = true;
      if (name && strcmp(name, "theme.screen-decoration.v1") == 0) advertisedScreenDecor = true;
      if (name && strcmp(name, "theme.screen-background.v1") == 0) advertisedScreenBackground = true;
      if (name && strcmp(name, "theme.header-back.v1") == 0) advertisedHeaderBack = true;
      if (name && strcmp(name, "theme.sleep-gallery.v1") == 0) advertisedSleepGallery = true;
      if (name && strcmp(name, "theme.sleep-grayscale.v1") == 0) advertisedSleepGray = true;
      if (name && strcmp(name, "theme.usb-scene.v1") == 0) advertisedUsbScene = true;
      if (name && strcmp(name, "theme.usb-grayscale.v1") == 0) advertisedUsbGray = true;
      if (name && strcmp(name, "theme.home-layout.v1") == 0) advertisedHomeLayout = true;
      if (name && strcmp(name, "home.widgets.v1") == 0) advertisedHomeWidgets = true;
      if (name && strcmp(name, "theme.home-background.v1") == 0) advertisedHomeBackground = true;
    }
    break;
  }
  if (declaredSettingsLayout != advertisedSettingsLayout) return false;
  if (advertisedHomeWidgets != advertisedHomeLayout || (advertisedHomeBackground && !advertisedHomeLayout))
    return false;
  homeBackgroundCapability = advertisedHomeBackground;
  if ((!assets["sleep_art"].isNull()) != advertisedSleepGallery) return false;
  if ((!assets["usb_art"].isNull()) != advertisedUsbScene) return false;
  if ((!assets["usb_gray_art"].isNull()) != advertisedUsbGray || (advertisedUsbGray && !advertisedUsbScene))
    return false;
  if ((!styles.isNull() && !styles["header_back_style"].isNull()) != advertisedHeaderBack) return false;
  if ((menuDoubleOutline || !menuFooterFile.empty()) != advertisedMenuDecor) return false;
  // Larger-panel artwork is an optional variant of the same existing
  // capability, not a firmware-name requirement.
  const char* footerTouchRole = styles.isNull() ? nullptr : styles["menu_footer_touch_asset"].as<const char*>();
  if (!styles.isNull() && !styles["menu_footer_touch_asset"].isNull() && !footerTouchRole) return false;
  if (footerTouchRole) {
    if (!advertisedMenuDecor || menuFooterFile.empty()) return false;
    const char* path = assets[footerTouchRole].as<const char*>();
    if (!path || !safeResource(path, id) || !isDeclared(files, path)) return false;
    menuFooterTouchFile = base + "/" + path;
  }
  if (!assets["screen_touch_art"].isNull()) {
    if (!advertisedScreenDecor || assets["screen_art"].isNull()) return false;
    const char* path = assets["screen_touch_art"].as<const char*>();
    if (!path || !safeResource(path, id) || !isDeclared(files, path)) return false;
    screenTouchFile = base + "/" + path;
  }

  JsonObjectConst fontRoles = doc["fonts"].as<JsonObjectConst>();
  if (!doc["fonts"].isNull()) {
    if (fontRoles.isNull()) return false;
    // Optional single-file UI role: one font instance shared across the UI.
    const bool sharedUiFont = fontRoles.size() == 1 && fontRoles["ui"].is<const char*>();
    const JsonObjectConst variants = fontRoles["ui"].as<JsonObjectConst>();
    const bool familyVariants = fontRoles.size() == 1 && !variants.isNull() && variants.size() == 4;
    if (!sharedUiFont && !familyVariants && fontRoles.size() != 4) return false;
    uiFamilyVariants_ = familyVariants;
    const char* roleNames[] = {"ui_small", "ui_regular", "ui_large", "display"};
    for (int i = 0; i < (sharedUiFont ? 1 : 4); ++i) {
      const char* role = sharedUiFont ? "ui" : roleNames[i];
      const char* variantNames[] = {"small", "regular", "large", "display"};
      const char* relative =
          familyVariants ? variants[variantNames[i]].as<const char*>() : fontRoles[role].as<const char*>();
      if (!safeFontPath(relative, id) || !isDeclared(files, relative) || !checkFontHeader(base + "/" + relative)) {
        LOG_ERR("THEME", "Invalid external font role %s", role);
        return false;
      }
      fonts[i] = base + "/" + relative;
    }
  }

  // Nested size variants and the single-file 'ui' role require the newer
  // family capability; older firmware supporting only four legacy roles must
  // reject this package during discovery rather than at render time.
  const bool familyFormat = !fontRoles.isNull() && fontRoles.size() == 1 && !fontRoles["ui"].isNull();
  if (familyFormat != advertisedFontFamily) return false;

  // Sleep galleries live in a dedicated directory; they do not inflate JSON,
  // allocate a filename array or require a manifest entry per image.
  for (JsonPairConst asset : assets) {
    JsonVariantConst location = asset.value();
    if (!location.is<const char*>()) return false;
    const char* resource = location.as<const char*>();
    const bool sleep = strcmp(asset.key().c_str(), "sleep_art") == 0;
    if (!strcmp(asset.key().c_str(), "usb_gray_art")) {
      // USB-only grayscale BMP, validated while SD is mounted.
      std::string canonical = resource;
      if (canonical.size() < 5 || canonical.compare(canonical.size() - 4, 4, ".bmp") != 0) return false;
      canonical.replace(canonical.size() - 4, 4, ".cpb");
      if (!safeResource(canonical.c_str(), id) || !isDeclared(files, resource)) return false;
      const std::string full = base + "/" + resource;
      HalFile file;
      if (!Storage.openFileForRead("THEME", full, file) || file.fileSize() > 2 * 1024 * 1024) return false;
      Bitmap bitmap(file, true);
      if (bitmap.parseHeaders() != BmpReaderError::Ok || !bitmap.hasGreyscale() || bitmap.getWidth() > 1024 ||
          bitmap.getHeight() > 1024)
        return false;
      usbGrayFile = full;
    } else if (sleep) {
      if (!themesleep::directory(resource, id)) return false;
      int count = 0;
      std::string unused;
      if (!findThemeSleepImage(base + "/" + resource, id, 0, unused, count, true)) return false;
      const bool grayscale = unused.size() >= 4 && unused.compare(unused.size() - 4, 4, ".bmp") == 0;
      if (grayscale != advertisedSleepGray) return false;
      if (grayscale) {
        sleepGrayDirectory = base + "/" + resource;
        sleepGrayId = id;
      }
    } else if (!safeResource(resource, id) || !isDeclared(files, resource) ||
               !themebitmap::validate(base + "/" + resource)) {
      LOG_ERR("THEME", "Invalid theme asset in %s", themeJsonPath.c_str());
      return false;
    }
  }

  // A V1 Home layout is a theme-private, manifest-declared file. Reject any
  // absolute/traversal/foreign-theme paths and absent or oversized files
  // before allowing it to be selected. No Home renderer is enabled here.
  const JsonVariantConst layoutField = doc["home_layout"];
  const bool hasHomeLayout = !layoutField.isUnbound();
  if (hasHomeLayout != advertisedHomeLayout) return false;
  if (hasHomeLayout) {
    const char* relative = layoutField.as<const char*>();
    if (!home_grid::package::validLayoutPath(id.c_str(), relative) || !isDeclared(files, relative)) return false;
    const std::string absolute = base + "/" + relative;
    HalFile layoutFile;
    if (!Storage.openFileForRead("THEME", absolute, layoutFile) || layoutFile.fileSize64() == 0 ||
        layoutFile.fileSize64() > home_grid::package::kMaxLayoutBytes)
      return false;
    homeLayoutFile = absolute;
    const char* wallpaper = assets["home_background"].as<const char*>();
    // Asset validation above already checked path, manifest and CPB header.
    if (wallpaper) homeWallpaperFile = base + "/" + wallpaper;
  }

  const JsonArrayConst screenOps = rawRegions["screen"].as<JsonArrayConst>();
  const bool requestedScreenDecor = !screenOps.isNull() && screenOps.size() != 0;
  if (requestedScreenDecor != advertisedScreenDecor) return false;
  // Only a transparent 1-bit bitmap is permitted behind native screens.
  // No full-page fill, text, custom input or arbitrary compositing here.
  if (requestedScreenDecor) {
    if (screenOps.size() != 1) return false;
    JsonObjectConst screenOp = screenOps[0].as<JsonObjectConst>();
    if (strcmp(screenOp["op"] | "", "bitmap") != 0 || strcmp(screenOp["paint"] | "", "ink-only") != 0) return false;
    if (!screenOp["max_height"].is<int>() || screenOp["max_height"].as<int>() < 1 ||
        screenOp["max_height"].as<int>() > 128 || strcmp(screenOp["asset"] | "", "screen_art") != 0)
      return false;
  }

  const JsonArrayConst backgroundOps = rawRegions["screen_background"].as<JsonArrayConst>();
  const bool requestedBackground = !backgroundOps.isNull() && backgroundOps.size() != 0;
  if (requestedBackground != advertisedScreenBackground) return false;
  if (requestedBackground) {
    if (backgroundOps.size() != 1) return false;
    JsonObjectConst image = backgroundOps[0].as<JsonObjectConst>();
    if (strcmp(image["op"] | "", "bitmap") != 0 || strcmp(image["asset"] | "", "screen_background_art") != 0 ||
        strcmp(image["paint"] | "", "ink-only") != 0 || !image["max_height"].is<int>() ||
        image["max_height"].as<int>() < 1 || image["max_height"].as<int>() > 1024)
      return false;
  }

  // The USB Drive scene is a single opaque image, painted before SD detachment.
  const JsonArrayConst usbOps = rawRegions["usb"].as<JsonArrayConst>();
  const bool requestedUsb = !usbOps.isNull() && usbOps.size() != 0;
  if (requestedUsb != advertisedUsbScene) return false;
  if (requestedUsb) {
    if (usbOps.size() != 1) return false;
    const JsonObjectConst op = usbOps[0].as<JsonObjectConst>();
    if (strcmp(op["op"] | "", "bitmap") != 0 || strcmp(op["asset"] | "", "usb_art") != 0 ||
        strcmp(op["paint"] | "opaque", "opaque") != 0 || !op["offset"].isNull() || !op["max_width"].isNull() ||
        !op["max_height"].isNull())
      return false;
  }

  size_t total = 0;
  // Both fixed legacy regions and optional named Home scenes use the exact
  // same validated declarative ops, asset checks and global 48-op budget.
  auto parseSceneList = [&](JsonArrayConst list, size_t regionIndex, std::vector<Op>& operations,
                            bool namedHome) -> bool {
    if (list.isNull() || !home_scenes::withinOpBudget(total, list.size(), namedHome)) return false;
    operations.reserve(list.size());
    for (JsonVariantConst value : list) {
      JsonObjectConst json = value.as<JsonObjectConst>();
      const char* kind = json["op"] | "";
      if (!validOpKeys(json, kind)) return false;
      const char* color = json["color"] | "black";
      const char* anchor = json["anchor"] | "top-left";
      const char* const anchors[] = {"top-left", "top",         "top-right", "left",        "center",
                                     "right",    "bottom-left", "bottom",    "bottom-right"};
      if (!allowed(anchor, anchors, 9) || (strcmp(color, "black") && strcmp(color, "white"))) return false;
      Op op{};
      op.black = strcmp(color, "white") != 0;
      op.anchorX = anchorPart(anchor, true);
      op.anchorY = anchorPart(anchor, false);
      if (!checkOffset(json["offset"], op.offsetX, op.offsetY)) return false;
      if (!strcmp(kind, "fill")) {
        op.kind = Kind::Fill;
      } else if (!strcmp(kind, "rect")) {
        op.kind = Kind::Rect;
        if (!json["width"].is<int>() || !json["height"].is<int>()) return false;
        op.maxWidth = json["width"].as<int>();
        op.maxHeight = json["height"].as<int>();
      } else if (!strcmp(kind, "bitmap")) {
        op.kind = Kind::Bitmap;
        const char* role = json["asset"] | "";
        JsonVariantConst ref = assets[role];
        if (ref.isNull()) return false;
        const char* resource = ref.as<const char*>();
        if (!resource) return false;
        const bool sleep = regionIndex == static_cast<size_t>(Region::Sleep) && !strcmp(role, "sleep_art");
        if (sleep ? !themesleep::directory(resource, id) : !safeResource(resource, id)) return false;
        op.data = base + "/" + resource;
        op.sleepDirectory = sleep;
        op.headerEmblem = regionIndex == static_cast<size_t>(Region::Header) && !strcmp(role, "header_emblem");
        // Device-specific packages have their own base images, not twin
        // sleep galleries. Optional touch variants remain scalar bitmaps.
        const std::string alternateRole = std::string(role) + "_touch";
        JsonVariantConst alternate = assets[alternateRole.c_str()];
        if (!alternate.isNull()) {
          if (sleep || !alternate.is<const char*>()) return false;
          const char* path = alternate.as<const char*>();
          if (!safeResource(path, id) || !isDeclared(files, path)) return false;
          op.touchData = base + "/" + path;
        }
        const char* mode = json["fit"] | "contain";
        if (!strcmp(mode, "cover"))
          op.fit = themebitmap::Fit::Cover;
        else if (!strcmp(mode, "native"))
          op.fit = themebitmap::Fit::Native;
        else if (strcmp(mode, "contain"))
          return false;
        const char* paint = json["paint"] | "opaque";
        if (strcmp(paint, "opaque") && strcmp(paint, "ink-only")) return false;
        op.inkOnly = !strcmp(paint, "ink-only");
        if (json["max_width"].is<int>()) op.maxWidth = json["max_width"].as<int>();
        if (json["max_height"].is<int>()) op.maxHeight = json["max_height"].as<int>();
      } else if (!strcmp(kind, "text")) {
        op.kind = Kind::Text;
        const bool literal = json["value"].is<const char*>();
        const bool dynamic = json["source"].is<const char*>();
        if (literal == dynamic) return false;
        op.data = literal ? json["value"].as<const char*>() : "";
        op.source = dynamic ? json["source"].as<const char*>() : "";
        const char* const sources[] = {"screen_title",     "date",    "device_name",    "book_title", "book_author",
                                       "progress_percent", "tagline", "loading_percent"};
        if (dynamic && !allowed(op.source.c_str(), sources, 8)) return false;
        if (op.data.size() > 128) return false;
        op.font = json["font"] | "ui_regular";
        if (json["max_width"].is<int>()) op.maxWidth = json["max_width"].as<int>();
        op.tracking = json["tracking"] | 0;
        if (op.tracking < 0 || op.tracking > 10) return false;
        const char* plate = json["plate"] | "none";
        if (!strcmp(plate, "chamfer-black")) {
          op.plate = true;
          op.plateBlack = true;
        } else if (!strcmp(plate, "chamfer-white")) {
          op.plate = true;
          op.plateBlack = false;
        } else if (strcmp(plate, "none"))
          return false;
        const char* const fonts[] = {"ui_small", "ui_regular", "ui_bold", "display"};
        if (!allowed(op.font.c_str(), fonts, 4)) return false;
      } else if (!strcmp(kind, "line")) {
        op.kind = Kind::Line;
        const char* orientation = json["orientation"] | "horizontal";
        if (strcmp(orientation, "horizontal") && strcmp(orientation, "vertical")) return false;
        op.vertical = !strcmp(orientation, "vertical");
        op.thickness = json["thickness"] | 1;
      } else if (!strcmp(kind, "book-card") && regionIndex == 1 && !namedHome) {
        op.kind = Kind::BookCard;
        const char* variant = json["variant"] | "outlined";
        if (strcmp(variant, "outlined") && strcmp(variant, "filled") && strcmp(variant, "cover")) return false;
        if (!strcmp(variant, "cover")) op.data = "@native-cover";
        const char* badge = json["badge_asset"] | "";
        if (*badge) {
          if (op.data == "@native-cover") return false;
          JsonVariantConst asset = assets[badge];
          if (!asset.is<const char*>() || !safeResource(asset.as<const char*>(), id)) return false;
          op.data = base + "/" + asset.as<const char*>();
        }
      } else if (!strcmp(kind, "progress")) {
        op.kind = Kind::Progress;
        op.source = json["source"] | "loading_percent";
        if (op.source != "loading_percent" && op.source != "progress_percent") return false;
        op.thickness = json["thickness"] | 4;
      } else {
        return false;
      }
      if (op.maxWidth < 0 || op.maxWidth > 1024 || op.maxHeight < 0 || op.maxHeight > 1024 || op.thickness < 0 ||
          op.thickness > 1024)
        return false;
      operations.push_back(std::move(op));
    }
    total += list.size();
    return true;
  };

  for (JsonPairConst item : rawRegions) {
    size_t regionIndex = 8;
    for (size_t i = 0; i < 8; ++i)
      if (!strcmp(item.key().c_str(), REGION_NAMES[i])) regionIndex = i;
    if (regionIndex == 8 ||
        !parseSceneList(item.value().as<JsonArrayConst>(), regionIndex, regions[regionIndex], false))
      return false;
  }

  // Optional scenes are only legal in a package explicitly requiring the
  // future Home layout capability; older firmware rejects that capability.
  JsonObjectConst named = doc["home_scenes"].as<JsonObjectConst>();
  if (!doc["home_scenes"].isNull()) {
    if (!advertisedHomeLayout || named.isNull() || named.size() == 0 || named.size() > home_scenes::kMaxNamed)
      return false;
    for (JsonPairConst item : named) {
      const uint8_t handle = homeSceneNames.add(item.key().c_str());
      if (!handle) return false;
      auto& operations = namedHomeScenes[handle - home_scenes::kFirstNamedHandle];
      if (!parseSceneList(item.value().as<JsonArrayConst>(), static_cast<size_t>(Region::Home), operations, true))
        return false;
    }
  }
  return true;
}

bool ThemeScene::selectSleepGrayscalePath(std::string& path) const {
  path.clear();
  if (sleepGrayDirectory.empty()) return false;
  int count = 0;
  std::string first;
  if (!findThemeSleepImage(sleepGrayDirectory, sleepGrayId, 0, first, count, false)) return false;
  const int next = sleep_gallery::chooseIndex(lastSleepIndex, count, esp_random());
  int actual = 0;
  if (!findThemeSleepImage(sleepGrayDirectory, sleepGrayId, next, path, actual, false) || path.empty()) return false;
  lastSleepIndex = next;
  return true;
}

bool ThemeScene::hasRegion(const Region region) const { return !regions[static_cast<size_t>(region)].empty(); }

bool ThemeScene::headerBackgroundBlack() const {
  for (const auto& op : regions[static_cast<size_t>(Region::Header)])
    if (op.kind == Kind::Fill) return op.black;
  return false;
}
bool ThemeScene::hasNativeCoverCard() const {
  for (const auto& op : regions[static_cast<size_t>(Region::Home)])
    if (op.kind == Kind::BookCard && op.data == "@native-cover") return true;
  return false;
}

bool ThemeScene::supportsBookCarousel() const {
  const auto& home = regions[static_cast<size_t>(Region::Home)];
  const bool hasBookCard =
      std::any_of(home.begin(), home.end(), [](const Op& op) { return op.kind == Kind::BookCard; });
  return hasBookCard && (carouselConfigured ? carouselEnabled : hasNativeCoverCard());
}

bool ThemeScene::draw(const GfxRenderer& renderer, Region region, Rect area, const char* screenTitle,
                      const std::vector<RecentBook>* recentBooks, const int selectorIndex, const Phase phase,
                      const size_t bookIndex, const int headerTitleFontId) const {
  return drawOperations(renderer, region, regions[static_cast<size_t>(region)], area, screenTitle, recentBooks,
                        selectorIndex, phase, bookIndex, headerTitleFontId);
}

bool ThemeScene::drawHomeScene(const GfxRenderer& renderer, uint16_t handle, Rect area, const char* screenTitle,
                               const std::vector<RecentBook>* recentBooks, int selectorIndex, Phase phase,
                               size_t bookIndex) const {
  if (handle == home_scenes::kLegacyHome)
    return draw(renderer, Region::Home, area, screenTitle, recentBooks, selectorIndex, phase, bookIndex);
  const int index = homeSceneNames.index(handle);
  if (index < 0) return false;
  return drawOperations(renderer, Region::Home, namedHomeScenes[index], area, screenTitle, recentBooks, selectorIndex,
                        phase, bookIndex);
}

bool ThemeScene::drawOperations(const GfxRenderer& renderer, Region region, const std::vector<Op>& operations,
                                Rect area, const char* screenTitle, const std::vector<RecentBook>* recentBooks,
                                const int selectorIndex, const Phase phase, const size_t bookIndex,
                                const int headerTitleFontId) const {
  if (area.width <= 0 || area.height <= 0) return false;
  const auto clip = renderer.getClipRect();
  const int left = std::max(clip[0], area.x);
  const int top = std::max(clip[1], area.y);
  const int right = std::min(clip[0] + clip[2], area.x + area.width);
  const int bottom = std::min(clip[1] + clip[3], area.y + area.height);
  if (left >= right || top >= bottom) return true;
  renderer.setClipRect(left, top, right - left, bottom - top);
  bool success = true;
  // Alternate artwork is selected by touch support or by the independently
  // authored 480x800 portrait canvas, never by a firmware/model name.
  const bool alternateArt = gpio.hasTouch() || (renderer.getScreenWidth() == 480 && renderer.getScreenHeight() >= 800);
  const bool touchBack = region == Region::Header && selectorIndex != 0 && gpio.hasTouch();
  const bool showArrow = touchBack && backStyle != HeaderBackStyle::Emblem;
  const int headerShift = showArrow ? (backStyle == HeaderBackStyle::Both ? 42 : -50) : 0;
  for (const auto& op : operations) {
    if (phase == Phase::Background && op.kind == Kind::BookCard) continue;
    if (phase == Phase::Foreground && op.kind != Kind::BookCard) continue;
    if (op.kind == Kind::Fill) {
      renderer.fillRect(area.x, area.y, area.width, area.height, op.black);
    } else if (op.kind == Kind::Rect) {
      const int width = op.maxWidth == 0 ? area.width : op.maxWidth;
      const int height = op.maxHeight == 0 ? area.height : op.maxHeight;
      const int x = anchored(area.x, area.width, width, op.anchorX, op.offsetX);
      const int y = anchored(area.y, area.height, height, op.anchorY, op.offsetY);
      renderer.fillRect(x, y, width, height, op.black);
    } else if (op.kind == Kind::Bitmap) {
      if (touchBack && backStyle == HeaderBackStyle::Arrow && op.headerEmblem) continue;
      // A touch footer may fill the taller confirmed safe band even when the
      // X3 bitmap operation advertises its original 84px maximum.
      const bool touchFooter =
          region == Region::Screen && alternateArt && (!screenTouchFile.empty() || !op.touchData.empty());
      const bool touchArt = alternateArt && !op.touchData.empty();
      const bool fullTouchCanvas = touchArt && (region == Region::Boot || region == Region::Sleep);
      const int width = touchFooter || fullTouchCanvas
                            ? area.width
                            : (op.maxWidth > 0 ? std::min(area.width, op.maxWidth) : area.width);
      const int height = fullTouchCanvas ? area.height
                         : touchFooter   ? std::min(area.height, 128)
                                         : (op.maxHeight > 0 ? std::min(area.height, op.maxHeight) : area.height);
      themebitmap::Options options;
      options.x = anchored(area.x, area.width, width, op.anchorX, op.offsetX) +
                  (region == Region::Header && op.headerEmblem ? headerShift : 0);
      options.y = anchored(area.y, area.height, height, op.anchorY, op.offsetY);
      options.width = width;
      options.height = height;
      options.fit = op.fit;
      options.inkOnly = op.inkOnly;
      options.inkBlack = op.black;
      std::string selectedSleep;
      if (op.sleepDirectory) {
        const size_t marker = op.data.rfind("/themes/");
        if (marker == std::string::npos) {
          success = false;
          break;
        }
        const std::string local = op.data.substr(marker + 8);
        const size_t slash = local.find('/');
        if (slash == std::string::npos) {
          success = false;
          break;
        }
        const std::string id = local.substr(0, slash);
        int count = 0;
        std::string unused;
        if (!findThemeSleepImage(op.data, id, -1, unused, count, false)) {
          success = false;
          break;
        }
        const int next = sleep_gallery::chooseIndex(lastSleepIndex, count, esp_random());
        int actual = 0;
        if (!findThemeSleepImage(op.data, id, next, selectedSleep, actual, false) || selectedSleep.empty()) {
          success = false;
          break;
        }
        lastSleepIndex = next;
      }
      const std::string& image = op.sleepDirectory ? selectedSleep
                                 : touchArt        ? op.touchData
                                 : touchFooter     ? screenTouchFile
                                                   : op.data;
      if (!themebitmap::draw(renderer, image, options)) {
        success = false;
        break;
      }
    } else if (op.kind == Kind::Text) {
      const char* text = op.data.c_str();
      char temporal[40] = {};
      if (op.source == "screen_title")
        text = screenTitle ? screenTitle : "";
      else if (op.source == "device_name")
        text = BoardConfig::ACTIVE.name;
      else if (op.source == "book_title")
        text = recentBooks && !recentBooks->empty() ? (*recentBooks)[0].title.c_str() : "";
      else if (op.source == "book_author")
        text = recentBooks && !recentBooks->empty() ? (*recentBooks)[0].author.c_str() : "";
      else if (op.source == "date") {
        tm clock{};
        if (SETTINGS.clockHasBeenSynced && halClock.isAvailable() && halClock.localTime(clock) &&
            clock.tm_year + 1900 >= 2025)
          strftime(temporal, sizeof(temporal), "%a %d %b", &clock);
        text = temporal;
      } else if (op.source == "tagline")
        text = "";
      else if (!op.source.empty())
        text = "0%";
      int font = op.font == "display" && renderer.getFontMap().count(ThemeFonts::DISPLAY_ID) ? ThemeFonts::DISPLAY_ID
                 : op.font == "display"                                                      ? UI_12_FONT_ID
                 : op.font == "ui_small"                                                     ? SMALL_FONT_ID
                 : op.font == "ui_bold"                                                      ? UI_12_FONT_ID
                                                                                             : UI_10_FONT_ID;
      if (region == Region::Header && op.source == "screen_title" && headerTitleFontId) font = headerTitleFontId;
      // Short theme headers, especially X3 Home, keep the title inside the
      // remaining band rather than clipping a large UI font or moving content.
      if (region == Region::Header && op.source == "screen_title" && renderer.getLineHeight(font) > area.height) {
        font = renderer.getLineHeight(UI_10_FONT_ID) <= area.height ? UI_10_FONT_ID : SMALL_FONT_ID;
        if (renderer.getLineHeight(font) > area.height) continue;
      }
      const bool overrideTitle = region == Region::Header && op.source == "screen_title" && headerTitleFontId;
      const auto style = overrideTitle || op.font == "ui_bold" ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      int limit = std::max(1, op.maxWidth > 0 ? std::min(area.width, op.maxWidth) : area.width - 24);
      // The optional arrow shifts the heading right; keep battery/status
      // chrome clear instead of stretching the title into its reserved lane.
      if (region == Region::Header && op.source == "screen_title" && headerShift > 0)
        limit = std::max(1, std::min(limit, area.width - op.offsetX - headerShift - 112));
      const int reserve = static_cast<int>(strlen(text)) * op.tracking;
      const auto shortened = renderer.truncatedText(font, text, std::max(1, limit - reserve), style);
      const auto title = overrideTitle ? shortened : upperAscii(shortened);
      const int width = renderer.getTextAdvanceX(font, title.c_str(), style, op.tracking);
      const int height = renderer.getLineHeight(font);
      const int y = anchored(area.y, area.height, height, op.anchorY, op.offsetY);
      const int x = anchored(area.x, area.width, width, op.anchorX, op.offsetX);
      if (op.plate && !title.empty())
        drawChamfer(renderer, x - 8, y - 4, width + 16, height + 8, cornerCut, op.plateBlack, true);
      renderer.drawText(font, x + (region == Region::Header && op.source == "screen_title" ? headerShift : 0), y,
                        title.c_str(), op.black, style, BidiUtils::BidiBaseDir::AUTO, op.tracking);
    } else if (op.kind == Kind::Line) {
      const int thickness = std::max(1, std::min(op.thickness, 12));
      const int x = anchored(area.x, area.width, thickness, op.anchorX, op.offsetX);
      const int y = anchored(area.y, area.height, thickness, op.anchorY, op.offsetY);
      if (op.vertical)
        renderer.fillRect(x, area.y, thickness, area.height, op.black);
      else
        renderer.fillRect(area.x, y, area.width, thickness, op.black);
    } else if (op.kind == Kind::BookCard) {
      // The book data, focus state and actual navigation remain firmware owned.
      const bool hasBook = recentBooks && bookIndex < recentBooks->size();
      const bool selected = hasBook && selectorIndex == 0;
      const int width = std::max(1, area.width - 28);
      const int height = std::min(area.height, 66);
      const int x = anchored(area.x, area.width, width, op.anchorX, op.offsetX);
      const int y = anchored(area.y, area.height, height, op.anchorY, op.offsetY);
      const int cut = cardCut;
      if (op.data == "@native-cover") {
        // Featured native thumbnail, title and saved progress; never bake cover
        // artwork into the theme. The theme owns the geometry only.
        const RecentBook* first = hasBook ? &(*recentBooks)[bookIndex] : nullptr;
        const int coverHeight = std::min(area.height, 166);
        const int coverY = anchored(area.y, area.height, coverHeight, op.anchorY, op.offsetY);
        const int coverX = x;
        // Keep the actual cover pane white, regardless of selection. The
        // selected ink inversion belongs exclusively to the metadata pane.
        const int textX = coverX + 128;
        renderer.fillRect(coverX, coverY, width, coverHeight, false);
        if (selected) {
          renderer.fillRect(coverX + 122, coverY + 4, width - 126, coverHeight - 8, true);
          renderer.drawRect(coverX, coverY, width, coverHeight, true);
          renderer.drawRect(coverX + 2, coverY + 2, width - 4, coverHeight - 4, true);
        } else {
          renderer.drawRect(coverX, coverY, width, coverHeight, true);
        }
        const Rect imageSlot{coverX + 10, coverY + 9, 102, std::max(1, coverHeight - 18)};
        renderer.fillRect(imageSlot.x, imageSlot.y, imageSlot.width, imageSlot.height, false);
        bool coverDrawn = false;
        if (first && !first->coverBmpPath.empty()) {
          // Use the sized thumb first, then the underlying cached BMP.
          // The second candidate supports legacy paths that do not carry
          // the [HEIGHT] template. Don't generate thumbnails in a render.
          const std::string thumb =
              UITheme::getCoverThumbPath(first->coverBmpPath, UITheme::getInstance().getMetrics().homeCoverHeight);
          const std::string candidates[2] = {thumb, first->coverBmpPath};
          for (const auto& candidate : candidates) {
            if (coverDrawn || candidate.empty()) break;
            HalFile file;
            if (!Storage.openFileForRead("HOME", candidate, file)) continue;
            Bitmap bitmap(file);
            if (bitmap.parseHeaders() == BmpReaderError::Ok)
              coverDrawn = BaseTheme::drawCoverThumbFill(renderer, bitmap, imageSlot);
            file.close();
          }
        }
        if (!coverDrawn) {
          // Light card stays light when unfocused; the generic placeholder
          // painted its lower two-thirds solid black and looked selected.
          paintIcon(renderer, BookIcon, imageSlot.x + (imageSlot.width - 32) / 2,
                    imageSlot.y + (imageSlot.height - 32) / 2, true);
        }
        renderer.drawRect(imageSlot.x, imageSlot.y, imageSlot.width, imageSlot.height, true);
        const int available = std::max(1, width - 146);
        const auto titleText = upperAscii(renderer.truncatedText(
            UI_12_FONT_ID,
            first ? (first->title.empty() ? first->path.c_str() : first->title.c_str()) : tr(STR_NO_OPEN_BOOK),
            available));
        renderer.drawText(UI_12_FONT_ID, textX, coverY + 25, titleText.c_str(), !selected, EpdFontFamily::BOLD);
        if (first) {
          const auto author = renderer.truncatedText(UI_10_FONT_ID, first->author.c_str(), available);
          renderer.drawText(UI_10_FONT_ID, textX, coverY + 58, author.c_str(), !selected);
          if (!first->series.empty()) {
            std::string series = first->series;
            if (first->seriesIndex) {
              char index[24];
              snprintf(index, sizeof(index), " #%.2f", static_cast<double>(*first->seriesIndex));
              series += index;
              while (series.back() == '0') series.pop_back();
              if (series.back() == '.') series.pop_back();
            }
            // Keep the series index with its text while allowing two lines.
            std::string firstLine = series;
            std::string secondLine;
            if (renderer.getTextWidth(UI_10_FONT_ID, firstLine.c_str()) > available) {
              size_t split = firstLine.find_last_of(' ');
              while (split != std::string::npos && split > 0 &&
                     renderer.getTextWidth(UI_10_FONT_ID, firstLine.substr(0, split).c_str()) > available)
                split = firstLine.find_last_of(' ', split - 1);
              if (split != std::string::npos && split > 0) {
                secondLine = firstLine.substr(split + 1);
                firstLine.resize(split);
              }
            }
            firstLine = renderer.truncatedText(UI_10_FONT_ID, firstLine.c_str(), available);
            if (!secondLine.empty()) secondLine = renderer.truncatedText(UI_10_FONT_ID, secondLine.c_str(), available);
            renderer.drawText(UI_10_FONT_ID, textX, coverY + 88, firstLine.c_str(), !selected);
            if (!secondLine.empty())
              renderer.drawText(UI_10_FONT_ID, textX, coverY + 112, secondLine.c_str(), !selected);
          }
          // Cached briefly to avoid constructing EPUB metadata on every arrow
          // repaint. Refresh periodically so progress is updated after reading.
          static std::string cachedBook;
          static uint32_t lastRead = 0;
          static int cachedPercent = -1;
          const uint32_t now = millis();
          if (first->path != cachedBook || now - lastRead > 10000u) {
            cachedBook = first->path;
            cachedPercent = loadBookProgress(first->path);
            lastRead = now;
          }
          if (cachedPercent >= 0 && cachedPercent <= 100) {
            char percent[8];
            snprintf(percent, sizeof(percent), "%d%%", cachedPercent);
            // Percentage and bar share the same baseline and never overlap.
            const int barWidth = std::max(28, std::min(available - 58, 206));
            // A second series line must never collide with the progress bar.
            const int barY = coverY + coverHeight - 20;
            renderer.drawRect(textX, barY, barWidth, 12, !selected);
            if (cachedPercent > 0 && barWidth > 4)
              renderer.fillRect(textX + 2, barY + 2, (barWidth - 4) * cachedPercent / 100, 8, !selected);
            renderer.drawText(SMALL_FONT_ID, textX + barWidth + 9, barY - 6, percent, !selected);
          }
        }
        continue;
      }
      drawChamfer(renderer, x, y, width, height, cut, true, true);
      if (selected)
        drawChamfer(renderer, x + 3, y + 3, width - 6, height - 6, cut, false, true);
      else
        drawChamfer(renderer, x + 3, y + 3, width - 6, height - 6, cut, false, false);
      paintIcon(renderer, BookIcon, x + 18, y + (height - 32) / 2, selected);
      const int textX = x + 64;
      const int usable = std::max(1, width - 116);
      const char* heading = hasBook ? tr(STR_CONTINUE_READING) : tr(STR_NO_OPEN_BOOK);
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
      if (hasBook && library::audioFile((*recentBooks)[bookIndex].path)) heading = tr(STR_CONTINUE_LISTENING);
#endif
      const auto upper = upperAscii(renderer.truncatedText(UI_10_FONT_ID, heading, usable));
      renderer.drawText(UI_10_FONT_ID, textX, y + 12, upper.c_str(), selected, EpdFontFamily::BOLD);
      const RecentBook* first = hasBook ? &(*recentBooks)[bookIndex] : nullptr;
      const char* detail =
          first ? (first->title.empty() ? first->path.c_str() : first->title.c_str()) : tr(STR_START_READING);
      const auto line = renderer.truncatedText(SMALL_FONT_ID, detail, usable);
      renderer.drawText(SMALL_FONT_ID, textX, y + 34, line.c_str(), selected);
      if (selected) {
        const int cx = x + width - 25;
        const int cy = y + height / 2;
        renderer.drawLine(cx - 4, cy - 7, cx + 3, cy, 2, true);
        renderer.drawLine(cx + 3, cy, cx - 4, cy + 7, 2, true);
      } else if (!op.data.empty()) {
        themebitmap::Options badge;
        badge.x = x + width - 50;
        badge.y = y + (height - 32) / 2;
        badge.width = 32;
        badge.height = 32;
        badge.fit = themebitmap::Fit::Native;
        badge.inkOnly = true;
        badge.inkBlack = false;
        if (!themebitmap::draw(renderer, op.data, badge)) {
          success = false;
          break;
        }
      }
    } else if (op.kind == Kind::Progress) {
      const int width = std::max(1, std::min(area.width - 32, 240));
      const int height = std::max(1, std::min(op.thickness, 12));
      const int x = anchored(area.x, area.width, width, op.anchorX, op.offsetX);
      const int y = anchored(area.y, area.height, height, op.anchorY, op.offsetY);
      renderer.drawRect(x, y, width, height, op.black);
    }
  }
  if (showArrow) paintIcon(renderer, icon_header_back_32_bits, area.x + 10, area.y + (area.height - 32) / 2, true);
  renderer.setClipRect(clip[0], clip[1], clip[2], clip[3]);
  return success;
}
