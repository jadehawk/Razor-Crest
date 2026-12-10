#pragma once

#include <EpdFontFamily.h>

#include <functional>
#include <memory>

#include "CrossPointSettings.h"
#include "components/themes/BaseTheme.h"
#include "components/themes/ThemeFonts.h"
#include "components/themes/ThemeScene.h"

class CoverGridHomeUi;

class UITheme {
  // Static instance
  static UITheme instance;

 public:
  enum class TextVerticalAlignment { TOP, CENTER, BOTTOM };

  UITheme();
  static UITheme& getInstance() { return instance; }

  const ThemeMetrics& getMetrics() const;
  const BaseTheme& getTheme() const { return currentTheme ? *currentTheme : fallbackTheme; }
  // The drawable content area: full screen minus the board's viewable insets
  // (bezel / rounded-corner clearance from BoardConfig::ACTIVE.viewableInsets,
  // oriented to the current rotation). THE single place activities should get
  // their content bounds from so every screen clears the bezel identically.
  // Zero-inset on rectangular panels, so no visible change there.
  static Rect getContentArea(const GfxRenderer& renderer);
  Rect getScreenSafeArea(const GfxRenderer& renderer, bool hasFrontButtonHints = false,
                         bool hasSideButtonHints = false);
  // Header rect for GUI.drawHeader() on a screen laid out in getScreenSafeArea():
  // clear of the button hints but NOT inset for the bezel, since the header band
  // applies the board's viewable insets itself.
  Rect getHeaderRect(const GfxRenderer& renderer, bool hasFrontButtonHints = false, bool hasSideButtonHints = false);
  static void drawCenteredText(const GfxRenderer& renderer, Rect screen, int fontId, int y, const char* text,
                               bool black = true, EpdFontFamily::Style style = EpdFontFamily::REGULAR);
  // Wraps only overflowing text, then aligns the complete line block within bounds.
  static void drawCenteredWrappedText(const GfxRenderer& renderer, Rect bounds, int fontId, const char* text,
                                      int maxLines, bool black = true,
                                      EpdFontFamily::Style style = EpdFontFamily::REGULAR,
                                      TextVerticalAlignment verticalAlignment = TextVerticalAlignment::CENTER);
  static bool supportsCoverGrid();
  static bool hasCoverGridHome();
  static void drawCoverGridHome(CoverGridHomeUi& home);
  void reload();
  // Release SD-backed fonts and scene handles before replacing an active theme pack.
  // Preserves SETTINGS.sdThemeId; call reload() after the directory swap.
  void suspendExternalAssets();
  void syncFonts();  // Call after display/font initialization and on theme change.
  // During a TLS file transfer, keep the normal UI but avoid SD-backed artwork
  // on the render task (especially the X3's limited task stack).
  class ScopedArtworkSuppression {
   public:
    ScopedArtworkSuppression(UITheme& theme, bool suppress) : theme(theme), previous(theme.artworkSuppressed) {
      if (suppress) theme.artworkSuppressed = true;
    }
    ~ScopedArtworkSuppression() { theme.artworkSuppressed = previous; }
    ScopedArtworkSuppression(const ScopedArtworkSuppression&) = delete;
    ScopedArtworkSuppression& operator=(const ScopedArtworkSuppression&) = delete;

   private:
    UITheme& theme;
    bool previous;
  };
  const ThemeScene* activeExternalScene() const {
    return externalActive && !artworkSuppressed ? &externalScene : nullptr;
  }
  bool hasExternalListSeparators() const { return externalActive && externalScene.usesRowSeparators(); }
  bool useTabbedSettings() const {
    if (SETTINGS.settingsNavigation == CrossPointSettings::SETTINGS_NAV_LIST) return false;
    if (SETTINGS.settingsNavigation == CrossPointSettings::SETTINGS_NAV_TABS) return true;
    // Follow theme (default): undeclared preference and built-in themes use List.
    return externalActive && externalScene.prefersTabbedSettings();
  }
  // Draws one optional monochrome decorative asset only inside an explicitly
  // reported blank region; native UI/controls remain above and untouched.
  bool renderScreenDecoration(const GfxRenderer& renderer, int blankTop, int blankBottom) const;
  // Opt-in sparse underlay for non-reading screens; draw immediately after clear.
  bool renderScreenBackground(const GfxRenderer& renderer, int endBeforeY = -1) const;
  const std::string& usbGrayscalePath() const;
  bool selectSleepGrayscalePath(std::string& path) const;
  bool renderExternalScene(ThemeScene::Region region, const GfxRenderer& renderer, Rect area,
                           const char* title = nullptr, const std::vector<RecentBook>* books = nullptr,
                           int selection = 0, ThemeScene::Phase phase = ThemeScene::Phase::Full, size_t bookIndex = 0,
                           int headerTitleFontId = 0) const;
  // Validated theme-local names resolve to compact handles; never a file path.
  uint8_t homeSceneHandle(const char* name) const;
  bool renderExternalHomeScene(uint16_t handle, const GfxRenderer& renderer, Rect area, const char* title = nullptr,
                               const std::vector<RecentBook>* books = nullptr, int selection = 0,
                               ThemeScene::Phase phase = ThemeScene::Phase::Full, size_t bookIndex = 0) const;
  void setTheme(CrossPointSettings::UI_THEME type);
  // Thumbs are generated at physical pixels: a logical cover height times the
  // board's UI scale. getCoverThumbPath() names the file by that size too.
  static int coverThumbPixels(int coverHeight);
  static std::string getCoverThumbPath(std::string coverBmpPath, int coverHeight);
  static UIIcon getFileIcon(const std::string& filename);

 private:
  BaseTheme fallbackTheme;
  const ThemeMetrics* currentMetrics = &BaseMetrics::values;
  ThemeMetrics externalMetrics{};
  ThemeScene externalScene;
  ThemeFonts themeFonts;
  bool externalActive = false;
  bool artworkSuppressed = false;
  std::unique_ptr<BaseTheme> currentTheme;
  mutable ThemeMetrics adjustedMetrics;
  mutable bool metricsValid = false;
  mutable bool metricsForHiddenHints = false;
  mutable int metricsVisibleTop = -1;
};

// Helper macro to access current theme
#define GUI UITheme::getInstance().getTheme()
