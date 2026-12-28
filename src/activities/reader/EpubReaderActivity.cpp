#include "EpubReaderActivity.h"

#include <BitmapHelpers.h>
#include <BlePageTurner.h>
#include <Epub/Page.h>
#include <Epub/blocks/TextBlock.h>
#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <HalGPIO.h>
#include <HalMemory.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <TrustedTime.h>
#include <WiFi.h>
#include <esp_system.h>

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstring>
#include <functional>
#include <iterator>
#include <limits>
#include <utility>

#include "../../util/BookmarkFile.h"
#include "BookFontSystem.h"
#include "BookmarkEntry.h"
#include "ChapterBuildGate.h"
#include "ClipSelectionActivity.h"
#include "ClippingStore.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "DictionaryWordSelectActivity.h"
#include "EpubReaderBookmarksActivity.h"
#include "EpubReaderChapterSelectionActivity.h"
#include "EpubReaderClippingListActivity.h"
#include "EpubReaderFootnoteSelectActivity.h"
#include "EpubReaderPercentSelectionActivity.h"
#include "EpubReaderUtils.h"
#include "KOReaderCredentialStore.h"
#include "KOReaderSyncActivity.h"
#include "LcpPassphraseStore.h"
#include "MappedInputManager.h"
#include "ProgressMapper.h"
#include "QrDisplayActivity.h"
#include "QueuedTurns.h"
#include "ReaderActivity.h"
#include "ReaderFontSizes.h"
#include "ReaderLineSpacing.h"
#include "ReaderToolbarUi.h"
#include "ReaderUtils.h"
#include "RecentBooksStore.h"
#include "SdCardFont.h"
#include "SdCardFontSystem.h"
#include "SettingLabels.h"
#include "SilentRestart.h"
#include "activities/network/WifiSelectionActivity.h"
#include "activities/settings/PaperGuidesActivity.h"
#include "activities/settings/StatusBarSettingsActivity.h"
#if CROSSPOINT_TTS
#include <NarrationMemory.h>
#include <SkipNotice.h>

#include "BookAudioPanelActivity.h"
#include "ReadAloudPageWords.h"
#include "audio/AudioOutput.h"
#endif
#include "activities/settings/TextSettingsActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "clippings/ClippingText.h"
#include "clippings/ClippingsManager.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/LcpUnlock.h"
#include "util/BookmarkUtil.h"
#include "util/ButtonNavigator.h"
#include "util/PluginEvents.h"
#include "util/ScreenshotUtil.h"

#if CROSSPOINT_TTS
namespace {
// Sentences the voice left without a highlight because too little speech was ready. It lasts until a restart,
// not only while the book is open, so a note shown once does not come back when the book is opened again.
audiocore::SkipNotice readAloudSkips;
}  // namespace
#endif

namespace {
// The X4 Pro and X4 Classic carry the X4's panel but sit outside isXteinkDevice()
// (that helper also gates power management). Overlay refresh choices are per-panel:
// this family runs the grayscale anti-aliasing pass, so chrome painted over a
// fresh page needs the HALF ghost-cleanup and closing re-renders the page.
bool xteinkClassPanel() {
  return gpio.isXteinkDevice() || BoardConfig::isX4Pro() || BoardConfig::isX4Classic() || BoardConfig::isEegoA4();
}

constexpr int PAGE_TURN_RATES[] = {1, 1, 3, 6, 12};
constexpr float bookmarkProgressEpsilon = 0.0001f;
constexpr int CLIP_SELECTION_PAGE_WINDOW = 3;
#if CROSSPOINT_TTS
// After this many highlight repaints on one page, the next read-aloud page turn cleans the panel.
constexpr uint16_t HIGHLIGHT_REPAINTS_BEFORE_CLEANUP = 20;
// With less speech ready than this, the highlight waits. On the 4 Plus a repaint stops synthesis:
// EPDiy runs the frame on both cores at the top priority for about half a second. On the E-Ink 4 the
// render runs below the synthesis worker and only shares memory bandwidth, so there the wait mostly
// delays the highlight.
constexpr uint32_t HIGHLIGHT_MIN_READY_MS = 1500;
// Recover the current highlight sooner after a readiness deferral, but don't
// force a display paint when the speech buffer is nearly empty.
constexpr uint32_t HIGHLIGHT_RECOVER_READY_MS = 1000;
// A resume says what it waits for only when that takes this long: each popup is a screen refresh.
constexpr uint32_t RESUME_STEP_DELAY_MS = 1000;
// A low-memory hold of the read-aloud view is logged once it lasts this long; shorter dips are routine.
constexpr uint32_t READ_ALOUD_HELD_LOG_MS = 1000;

// A read-aloud unit for the log: "generation:id", or "none".
void formatUnit(char* out, const size_t cap, const uint64_t unit) {
  if (unit == audiocore::NO_UNIT) {
    snprintf(out, cap, "none");
  } else {
    snprintf(out, cap, "%lu:%lu", static_cast<unsigned long>(unit >> 32),
             static_cast<unsigned long>(unit & 0xFFFFFFFFu));
  }
}
#endif

#if CROSSPOINT_TTS
// The medium read-aloud shade inks 6 of every 16 pixels: the light gray pattern (x and y even) plus
// the cells (1, 1) and (3, 3) of each 4x4 tile. That is a 4x4 ordered dither below 6, where light
// gray is the same dither below 4 and dark gray below 8, so the three shades nest.
void addMediumShadeDots(const GfxRenderer& renderer, int x, int y, int width, int height) {
  // In panel pixels, where fillRectDither draws the light gray pattern too (it converts its rect the same way).
  renderer.physicalRect(x, y, width, height);
  const GfxRenderer::PhysicalScope physical(renderer);
  for (int py = y + ((1 - y) & 1); py < y + height; py += 2) {
    const int column = py & 3;  // row 1 of a tile takes column 1, row 3 column 3
    for (int px = x + ((column - x) & 3); px < x + width; px += 4) renderer.drawPixel(px, py, true);
  }
}
#endif

// Word i's font: headings and CSS font-size runs can differ from the section font.
int clippingWordFont(const GfxRenderer& renderer, const int fontId, const TextBlock& block, const uint16_t i) {
  return TextBlock::renderFontId(renderer, block.wordFontId(i, fontId), fontId);
}

Rect clippingWordRect(const GfxRenderer& renderer, const int fontId, const PageLine& line, const uint16_t i,
                      const int top, const int left, const int wordWidth) {
  const auto& block = line.getBlock();
  const int wordFont = clippingWordFont(renderer, fontId, *block, i);
  const char* text = block->wordText(i);
  const auto style = static_cast<EpdFontFamily::Style>(block->wordStyle(i) & ~EpdFontFamily::UNDERLINE);
  const int skipX =
      clippingText::hasEmSpacePrefix(text) ? renderer.getTextAdvanceX(wordFont, "\xe2\x80\x83", style) : 0;
  int width = wordWidth - skipX;
  if (i + 1 < block->wordCount() && block->wordXpos(i + 1) > block->wordXpos(i)) {
    width = std::min(width, static_cast<int>(block->wordXpos(i + 1) - block->wordXpos(i) - skipX));
  }
  const int lineFont = TextBlock::renderFontId(renderer, block->blockFontId(fontId), fontId);
  return Rect{left + line.xPos + block->wordXpos(i) + skipX,
              top + line.yPos + block->getRubyShift(renderer.getFontAscenderSize(lineFont)) +
                  block->wordYOffset(renderer, fontId, i),
              width, renderer.getLineHeight(wordFont)};
}

int clampPercent(int percent) {
  if (percent < 0) {
    return 0;
  }
  if (percent > 100) {
    return 100;
  }
  return percent;
}

constexpr char READ_FOLDER[] = "/read";
constexpr char LCP_PROCESSED_DIR[] = "/.crosspoint/lcp/processed";

// Never consume the source license until a page has successfully rendered.
// An SD error leaves it exactly where the user can retry the acquisition.
bool archiveOpenedLcpLicense(const std::string& sourcePath) {
  if (!FsHelpers::checkFileExtension(sourcePath, ".lcpl")) return false;
  const std::string archivePrefix = std::string(LCP_PROCESSED_DIR) + "/";
  if (sourcePath.compare(0, archivePrefix.size(), archivePrefix) == 0) return true;
  if (!Storage.exists(sourcePath.c_str())) return false;
  if (!Storage.exists(LCP_PROCESSED_DIR) && !Storage.mkdir(LCP_PROCESSED_DIR, true)) return false;

  const auto slash = sourcePath.find_last_of('/');
  const std::string filename = sourcePath.substr(slash == std::string::npos ? 0 : slash + 1);
  if (filename.size() <= 5) return false;
  const std::string stem = filename.substr(0, filename.size() - 5);
  for (unsigned i = 0; i <= 999; ++i) {
    const std::string name = stem + (i ? "_" + std::to_string(i) : std::string()) + ".lcpl";
    if (name.size() > 240) return false;
    const std::string archived = archivePrefix + name;
    if (Storage.exists(archived.c_str())) continue;
    if (Storage.rename(sourcePath.c_str(), archived.c_str())) {
      LOG_INF("LCP", "Archived processed license: %s", archived.c_str());
      return true;
    }
    LOG_ERR("LCP", "Could not archive processed LCPL: %s", sourcePath.c_str());
    return false;
  }
  return false;
}

bool isInReadFolder(const std::string& path) {
  constexpr size_t n = sizeof(READ_FOLDER) - 1;
  return path.size() > n && path.compare(0, n, READ_FOLDER) == 0 && path[n] == '/';
}

struct ProgressRange {
  float start;
  float end;
};

ProgressRange getPageProgressRange(const std::shared_ptr<Epub>& epub, const int spineIndex, const int page,
                                   const int pageCount) {
  if (pageCount <= 1) {
    return {epub->calculateProgress(spineIndex, 0.0f), epub->calculateProgress(spineIndex, 1.0f)};
  }

  const float step = 1.0f / static_cast<float>(pageCount - 1);
  const float anchor = std::clamp(static_cast<float>(page) * step, 0.0f, 1.0f);
  const float start = std::max(0.0f, anchor - (step * 0.5f));
  const float end = std::min(1.0f, anchor + (step * 0.5f));
  return {epub->calculateProgress(spineIndex, start), epub->calculateProgress(spineIndex, end)};
}

bool bookmarkMatchesProgress(const BookmarkEntry& bookmark, const int spineIndex, const int page, const int pageCount,
                             const ProgressRange& pageRange) {
  if (bookmark.computedSpineIndex == spineIndex && bookmark.computedChapterPageCount == pageCount &&
      bookmark.computedChapterProgress == page) {
    return true;
  }

  const float bookmarkProgress = std::clamp(bookmark.percentage, 0.0f, 1.0f);
  return bookmarkProgress + bookmarkProgressEpsilon >= pageRange.start &&
         bookmarkProgress - bookmarkProgressEpsilon <= pageRange.end;
}

std::string buildReadFolderDestination(const std::string& srcPath) {
  const size_t lastSlash = srcPath.rfind('/');
  const std::string filename = (lastSlash != std::string::npos) ? srcPath.substr(lastSlash + 1) : srcPath;

  Storage.mkdir(READ_FOLDER);
  std::string dstPath = std::string(READ_FOLDER) + "/" + filename;
  if (!Storage.exists(dstPath.c_str())) {
    return dstPath;
  }

  const size_t dotPos = filename.rfind('.');
  const std::string base = (dotPos != std::string::npos) ? filename.substr(0, dotPos) : filename;
  const std::string ext = (dotPos != std::string::npos) ? filename.substr(dotPos) : "";
  int suffix = 2;
  do {
    dstPath = std::string(READ_FOLDER) + "/" + base + " (" + std::to_string(suffix) + ")" + ext;
    suffix++;
  } while (Storage.exists(dstPath.c_str()) && suffix < 100);
  return dstPath;
}

void moveFinishedBookToReadFolder(const std::string& srcPath, const std::string& dstPath,
                                  const std::string& oldCachePath) {
  LOG_INF("ERS", "Moving finished epub: %s -> %s", srcPath.c_str(), dstPath.c_str());
  if (!ClippingStore::moveBook(srcPath, dstPath)) {
    LOG_ERR("ERS", "Failed to move finished book and clippings to '/Read' folder");
    return;
  }

  // Sidecars travel with the book: a protected book separated from its key no
  // longer opens, and sync reads the plugin metadata next to the book. A failed
  // move rolls everything back.
  static constexpr const char* SIDECARS[] = {".key", ".rights", ".meta.json"};
  for (size_t i = 0; i < std::size(SIDECARS); i++) {
    const std::string from = srcPath + SIDECARS[i];
    if (!Storage.exists(from.c_str())) continue;
    const std::string to = dstPath + SIDECARS[i];
    if (Storage.rename(from.c_str(), to.c_str())) continue;
    LOG_ERR("ERS", "Failed to move sidecar %s -> %s", from.c_str(), to.c_str());
    for (size_t j = 0; j < i; j++) {
      Storage.rename((dstPath + SIDECARS[j]).c_str(), (srcPath + SIDECARS[j]).c_str());
    }
    if (!Storage.rename(dstPath.c_str(), srcPath.c_str())) {
      LOG_ERR("ERS", "Failed to restore epub after sidecar move failure: %s -> %s", dstPath.c_str(), srcPath.c_str());
    }
    return;
  }

  const std::string newCachePath = Epub::makeCachePath(dstPath, "/.crosspoint", dstPath);
  bool cacheMoved = false;
  if (!oldCachePath.empty() && Storage.exists(oldCachePath.c_str())) {
    cacheMoved = Storage.rename(oldCachePath.c_str(), newCachePath.c_str());
    if (!cacheMoved) {
      LOG_ERR("ERS", "Failed to rename cache dir %s -> %s (non-fatal)", oldCachePath.c_str(), newCachePath.c_str());
    }
  }

  // Bookmarks are stored under the book's path. Like the cache, a failed move
  // is not fatal: the book is already in place.
  const std::string oldBookmarkPath = BookmarkUtil::getBookmarkPath(srcPath);
  const std::string newBookmarkPath = BookmarkUtil::getBookmarkPath(dstPath);
  if (Storage.exists(oldBookmarkPath.c_str()) &&
      (Storage.exists(newBookmarkPath.c_str()) || !Storage.rename(oldBookmarkPath.c_str(), newBookmarkPath.c_str()))) {
    LOG_ERR("ERS", "Failed to move bookmarks %s -> %s (non-fatal)", oldBookmarkPath.c_str(), newBookmarkPath.c_str());
  }

  RECENT_BOOKS.updatePath(srcPath, dstPath, oldCachePath, cacheMoved ? newCachePath : oldCachePath);
  if (APP_STATE.openEpubPath == srcPath) {
    APP_STATE.openEpubPath = dstPath;
    APP_STATE.saveToFile();
  }
}

// A button contact is closed right now. Reads the Xteink ADC ladder, power pin, and T5S3 expander
// key only; on other boards a press stops the build once the loop has debounced it.
bool buttonContactClosed() { return gpio.rawInputActive(); }

}  // namespace

EpubReaderActivity::~EpubReaderActivity() {
  ImageBlock::setExtractor(nullptr, nullptr);
  // ActivityManager destroys activities with its RenderLock already held;
  // taking another here self-deadlocks (renderingMutex is non-recursive).
  settleOverlayRefresh();
  discardOverlayPage();  // free the overlay's page snapshot if one is held
  // A radio still stopped for this book's build may start again in the next one.
  if (radioReleasedForBuild.load()) bleturner::afterPaint();

  if (footnoteDepth > 0 && epub) saveLinkStack();

  section.reset();
  CLIPPINGS.unload();
#if CROSSPOINT_VECTOR_FONTS
  bookFontSystem.close();  // holds a reference to epub
#endif
  if (pendingReadFolderMove && epub) {
    const std::string srcPath = epub->getPath();
    const std::string oldCachePath = epub->getCachePath();
    const std::string dstPath = buildReadFolderDestination(srcPath);
    epub.reset();
    moveFinishedBookToReadFolder(srcPath, dstPath, oldCachePath);
  } else {
    epub.reset();
  }
}

void EpubReaderActivity::getBookSeries(std::string& name, std::string& index) {
  Epub::SyncMetadata metadata;
  if (!epub || !epub->loadSyncMetadata(metadata)) return;
  name = std::move(metadata.series);
  if (metadata.seriesIndex) {
    char value[24];
    snprintf(value, sizeof(value), "%.2f", static_cast<double>(*metadata.seriesIndex));
    index = value;
    while (!index.empty() && index.back() == '0') index.pop_back();
    if (!index.empty() && index.back() == '.') index.pop_back();
  }
}

#if CROSSPOINT_TTS
void EpubReaderActivity::onEnter() {
  // Read Along's start floors keep a playing session above these gates.
  static_assert(RENDER_MIN_FREE_HEAP == audiocore::READER_FREE_GATE &&
                    BACKGROUND_BUILD_MIN_MAX_ALLOC == audiocore::READER_LARGEST_GATE,
                "NarrationMemory.h names the reader's gates");
  ReaderActivity::onEnter();
  READ_ALOUD.setReaderOpen(epub != nullptr);
}

void EpubReaderActivity::onExit() {
  // Leaving the book is what ends reading aloud. The render lock is not taken: stop() only waits
  // for the speech tasks, which never use it.
  READ_ALOUD.setReaderOpen(false);
  readAloud.stop();
  logReadAloudWatch();
  // A start that claimed the speaker but did not open a session gives it back.
  if (readAloudStartPhase != StartPhase::None) READ_ALOUD.releaseSpeakerIfStopped();
  readAloudStartPhase = StartPhase::None;
  ReaderActivity::onExit();
}

// Another screen is on top (the reader menu, the control center): the reading goes on.
void EpubReaderActivity::coveredLoop() {
  if (epub) readAloudTick(/*stacked=*/true);
}
#endif

bool EpubReaderActivity::loadBook() {
  auto loadedEpub = makeUniqueNoThrow<Epub>(bookPath, "/.crosspoint");
  if (!loadedEpub) {
    LOG_ERR("ERS", "Failed to allocate EPUB object");
    return false;
  }

  const bool uncached = !Storage.exists((loadedEpub->getCachePath() + "/book.bin").c_str());
  if (uncached) {
    disableFastInitialRefresh();
    GUI.drawPopup(renderer, tr(STR_INDEXING));
  }

  bool loaded;
  {
    std::optional<GfxRenderer::FrameBufferLoan> loan;
    if (uncached) loan.emplace(renderer);
    loaded = loadedEpub->load(true, SETTINGS.embeddedStyle == 0);
  }
  if (!loaded) {
    // Surfaced by handleLoadFailure() as a dialog; loadedEpub dies with this
    // scope, so carry the reason out in a member.
    loadProtectionError = loadedEpub->getProtectionError();
    LOG_ERR("ERS", "Failed to load EPUB%s%s", loadProtectionError.empty() ? "" : ": ", loadProtectionError.c_str());
    return false;
  }
  epub = std::move(loadedEpub);
  statusTitleSpine = statusParagraphSpine = -1;
  statusMarksLoaded = false;
  statusMarkCount = 0;
  vocabularyMetadata.reset();
#if CROSSPOINT_VECTOR_FONTS
  bookFontSystem.open(epub, renderer);
#endif

  ImageBlock::clearRenderFailures();
  ImageBlock::setExtractor(epub.get(), [](void* ctx, const char* src, const char* dest) {
    return static_cast<Epub*>(ctx)->extractItemToFile(src, dest);
  });

  epub->setupCacheDir();

  bool progressLoaded = false;
  HalFile f;
  if (Storage.openFileForRead("ERS", epub->getCachePath() + "/progress.bin", f)) {
    uint8_t data[10];
    int dataSize = f.read(data, sizeof(data));
    if (dataSize == 4 || dataSize == 6 || dataSize == 10) {
      progressCheckpoint.seed(ProgressCheckpoint::Record::fromBytes(data, dataSize));
      progressLoaded = true;
      currentSpineIndex = data[0] + (data[1] << 8);
      nextPageNumber = data[2] + (data[3] << 8);
      if (nextPageNumber == UINT16_MAX) {
        LOG_DBG("ERS", "Ignoring stale last-page sentinel from progress cache");
        nextPageNumber = 0;
      }
      cachedSpineIndex = currentSpineIndex;
      LOG_DBG("ERS", "Loaded cache: %d, %d", currentSpineIndex, nextPageNumber);
    }
    if (dataSize == 6) {
      cachedChapterTotalPageCount = data[4] + (data[5] << 8);
    } else if (dataSize == 10) {
      cachedChapterTotalPageCount = data[4] + (data[5] << 8);
      cachedVisibleTextOffset = static_cast<uint32_t>(data[6]) | (static_cast<uint32_t>(data[7]) << 8) |
                                (static_cast<uint32_t>(data[8]) << 16) | (static_cast<uint32_t>(data[9]) << 24);
    }
  }

  // Only a book with no saved position starts at the text reference; a reader
  // who paged back into spine 0 stays there.
  if (!progressLoaded && currentSpineIndex == 0) {
    int textSpineIndex = epub->getSpineIndexForTextReference();
    if (textSpineIndex != 0) {
      currentSpineIndex = textSpineIndex;
      cachedVisibleTextOffset.reset();
      LOG_DBG("ERS", "Opened for first time, navigating to text reference at index %d", textSpineIndex);
    }
  }
  if (!progressLoaded) fallbackSpineIndex = currentSpineIndex;

  // A finished book reopens on its last page.
  if (isAtEndOfBook()) onReturnFromEndOfBook();

  loadLinkStack();
  loadCachedBookmarks();
  if (!CLIPPINGS.loadForBook(epub->getPath(), epub->getTitle(), epub->getAuthor(), "epub")) {
    LOG_ERR("CLIP", "Failed to load clippings for %s", epub->getPath().c_str());
  }
  return true;
}

ChapterPosition EpubReaderActivity::chapterPosition() const {
  if (section) return {section->currentPage, section->estimatedTotalPages()};
  return {nextPageNumber, cachedChapterTotalPageCount};
}

int EpubReaderActivity::bookPercentFor(const ChapterPosition& position) const {
  if (!epub || epub->getBookSize() == 0 || !position.hasTotal()) return 0;
  // The page index can run past the chapter's estimated total while it is still
  // building, so the fraction is clamped before the cast.
  const float fraction = epub->calculateProgress(currentSpineIndex, position.chapterFraction());
  return std::clamp(static_cast<int>(std::clamp(fraction, 0.0f, 1.0f) * 100.0f + 0.5f), 0, 99);
}

void EpubReaderActivity::openReaderMenu() {
  pendingManualTurn = 0;
  if (usesToolbarMenu()) {
    // Reached from a child activity's result handler (footnotes, bookmarks,
    // go-to-percent... cancelled back to the menu), so the framebuffer holds
    // that screen, not the page: re-render the page and let renderBook() put
    // the toolbar on top. The in-reader fast path is openOverlay().
    overlay = Overlay::Toolbar;
    focusedTool = 0;
    panelHoldJumped = false;
    panelCursorShown = !mappedInput.hasTouch();
    if (!toolbarUi) toolbarUi = std::make_unique<ReaderToolbarUi>(renderer);
    toolbarUi->begin();
    discardOverlayPage();
    requestUpdate();
    return;
  }
  // Child screens (chapter list, text settings) release the section to free its
  // pagination buffers; chapterPosition() covers that with the cached position.
  const ChapterPosition position = chapterPosition();
  const int bookProgressPercent = section ? pageEndPercent() : bookPercentFor(position);

  startActivityForResult(
      std::make_unique<EpubReaderMenuActivity>(
          renderer, mappedInput, epub->getTitle(), position.displayPage(), position.totalPages, bookProgressPercent,
          SETTINGS.autoRotate && halTiltSensor.isAvailable() ? CrossPointSettings::ORIENTATION_COUNT
                                                             : SETTINGS.orientation,
          !currentPageFootnotes.empty(), !cachedBookmarks.empty(), CLIPPINGS.hasClippings(), selectedMenuAction
#if CROSSPOINT_TTS
          , readAloudMenuState()
#endif
          ),
      [this](const ActivityResult& result) {
        const auto& menu = std::get<MenuResult>(result.data);

        if (menu.orientation == CrossPointSettings::ORIENTATION_COUNT && halTiltSensor.isAvailable()) {
          if (!SETTINGS.autoRotate) {
            SETTINGS.autoRotate = 1;
            SETTINGS.saveToFile();
          }
        } else if (SETTINGS.orientation != menu.orientation || SETTINGS.autoRotate) {
          applyOrientation(menu.orientation);
        }

        toggleAutoPageTurn(menu.pageTurnOption);
        if (!result.isCancelled) {
          onReaderMenuConfirm(static_cast<EpubReaderMenuActivity::MenuAction>(menu.action));
        }
      });
}

// Runs on the render task, under its lock, right before every chapter build. The page turner's
// radio holds about 50 KB while it runs, and no heap figure taken before a build tells whether the
// build fits next to it (X3: with the radio up, 55 KB free and a 47 KB block, a 6 KB chapter ran
// out of memory). So the radio stops for every build and starts again once the chapter is built
// and its page is shown. A radio that did not stop within the module's 3 s, or a start still
// settling, usually lets go soon after: the build waits up to BUILD_ROOM_WAIT_MS more, then is
// refused rather than run next to it. The stop finishes on the main loop (the module's tick) and
// the start on its own task; neither needs the render lock this task holds.
bool EpubReaderActivity::makeRoomForChapterBuild() {
  bool asked = false;
  const auto roomMade = [this, &asked] {
    // The first ask stops the radio. A later one asks again only once a start that was still
    // settling has left the radio up.
    if (!radioReleasedForBuild.load() && (!asked || !bleturner::status().starting)) {
      radioReleasedForBuild = bleturner::beforeChapterBuild() != bleturner::BuildRelease::NotHeld;
    }
    asked = true;
    return chapterBuildMayRun(bleturner::status());
  };
  const auto nowMs = [] { return static_cast<uint32_t>(millis()); };
  const auto nap = [](const uint32_t ms) { delay(ms); };
  if (waitForBuildRoom(roomMade, nowMs, nap, BUILD_ROOM_WAIT_MS, BUILD_ROOM_STEP_MS)) return true;
  LOG_ERR("ERS", "Bluetooth radio still holds the heap after %u ms; chapter build refused",
          static_cast<unsigned>(BUILD_ROOM_WAIT_MS));
  return false;
}

bool EpubReaderActivity::buildTickHeapGate() {
#if CROSSPOINT_AUDIOBOOK
  // Starting audio needs internal DMA RAM, the S3 keeps none in reserve, and a paused build keeps what it
  // holds: audio builds keep gating on internal RAM.
  const auto heap = HalMemory::getInternalHeap();
#else
  // The heap the build's malloc and new draw from. With PSRAM, small requests fall back to it once internal
  // RAM runs out, so internal RAM alone paused builds for good (OnePage). Without PSRAM both are the same.
  const auto heap = HalMemory::getDefaultHeap();
#endif
  bool paused =
      heap.freeBytes < BACKGROUND_BUILD_MIN_FREE_HEAP || heap.largestBlockBytes < BACKGROUND_BUILD_MIN_MAX_ALLOC;
#if CROSSPOINT_TTS
  // While read aloud plays, its audio output is up. A paused build keeps its memory, DMA RAM too, and the
  // highlight then waits for it; a finished build frees it. So the build pauses only under the reader's floor.
  if (READ_ALOUD.outputUp() && !READ_ALOUD.isPaused()) {
    paused = audiocore::underReaderFloor(heap.freeBytes, heap.largestBlockBytes);
  }
#endif
  if (paused && !buildHeapPaused) {
    LOG_DBG("ERS", "Background build paused: heap free=%u largest=%u", static_cast<unsigned>(heap.freeBytes),
            static_cast<unsigned>(heap.largestBlockBytes));
  }
  buildHeapPaused = paused;
  return !buildHeapPaused;
}

void EpubReaderActivity::showBuildPopup(GfxRenderer& renderer, int& pagesUntilFullRefresh) {
  if (!buildPopupPending || !renderer.hasFrameBuffer()) return;
  GUI.drawPopup(renderer, tr(STR_INDEXING));
  pagesUntilFullRefresh = 1;
  buildPopupPending = false;
}

// Debounced state of every button. Covers the frame between a raw release and its debounced
// release edge, which would otherwise run a build step before the page turn.
bool EpubReaderActivity::anyButtonPressed() const {
  using Button = MappedInputManager::Button;
  for (const Button button :
       {Button::Back, Button::Confirm, Button::Left, Button::Right, Button::Up, Button::Down, Button::Power}) {
    if (mappedInput.isPressed(button)) return true;
  }
  return false;
}

bool EpubReaderActivity::backgroundBuildTick() {
  RenderLock lock(RenderLock::Mode::Try);
  // Not under an open toolbar or panel: those repaint straight onto the page in the framebuffer.
  if (!lock.ownsLock() || overlay != Overlay::None || !backgroundBuildWanted()) return false;
  // A button is down or a page turn is queued: the next loop frames act on it first.
  if (buttonContactClosed() || anyButtonPressed() || pendingManualTurn != 0 || !buildTickHeapGate()) return false;
  // A build step can lend the framebuffer (image probes), which hands it back white while the
  // panel still shows the page; redraw so nothing is later painted over the blank buffer.
  const uint32_t loansBefore = renderer.frameBufferLoanCount();
  const bool built = section->buildSomeMore(BACKGROUND_BUILD_PAGES_PER_TICK, &buttonContactClosed);
  if (renderer.frameBufferLoanCount() != loansBefore) {
    pageBufferStale = true;
    requestUpdate();
    return true;
  }
  if (!built) {
    LOG_ERR("ERS", "Background section build failed");
    backgroundBuildFailedSpine = currentSpineIndex;
    nextPageNumber = section->currentPage;
    section.reset();
    requestUpdate();
    return true;
  }
  // A finished layout can confirm the book's last page: redraw to show and save it.
  if (section->isBuildComplete() && (applyDeferredReposition() || (onLastPageOfBook() && !lastObservedAtEnd))) {
    requestUpdate();
    return true;
  }
  return false;
}

void EpubReaderActivity::idlePrewarmTick() {
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) return;

  if (!section || section->isBuilding() || !renderer.hasFrameBuffer() || overlay != Overlay::None ||
      lastRenderCompleteMs == 0) {
    return;
  }
  if (idlePrewarmSpine != currentSpineIndex || idlePrewarmPage != section->currentPage) {
    // Look ahead in the direction the reader last moved; page 0 (e.g. a chapter jump) reads forward.
    idlePrewarmBackward =
        section->currentPage > 0 && (currentSpineIndex < idlePrewarmSpine ||
                                     (currentSpineIndex == idlePrewarmSpine && section->currentPage < idlePrewarmPage));
    idlePrewarmSpine = currentSpineIndex;
    idlePrewarmPage = section->currentPage;
    idlePrewarmOffset = 0;
  }
  auto* fcm = renderer.getFontCacheManager();
  if (!fcm) return;
  const int maxLookahead = fcm->getIdleLookaheadPages(SETTINGS.getReaderFontId());
  if (idlePrewarmOffset >= maxLookahead) return;

  // Single-page SD (.cpfont) reader fonts use a 400ms post-render debounce to protect
  // the SD card and avoid bus contention during rapid page turns (especially backward).
  // Multi-page TTF vector fonts on PSRAM prewarm immediately (0ms).
  const unsigned long debounceMs = (maxLookahead > 1) ? 0UL : 400UL;
  if (debounceMs > 0 && millis() - lastRenderCompleteMs <= debounceMs) {
    return;
  }

  if (ESP.getFreeHeap() <= RENDER_MIN_FREE_HEAP || ESP.getMaxAllocHeap() <= BACKGROUND_BUILD_MIN_MAX_ALLOC) {
    return;
  }

  float nx = 0.0f;
  float ny = 0.0f;
  if (buttonContactClosed() || anyButtonPressed() || pendingManualTurn != 0 ||
      (gpio.hasTouch() && gpio.isTouchHeldAt(nx, ny))) {
    return;
  }

  const int step = idlePrewarmOffset + 1;
  const int targetPage = idlePrewarmBackward ? section->currentPage - step : section->currentPage + step;
  if (targetPage < 0 || targetPage >= static_cast<int>(section->pageCount)) {
    idlePrewarmOffset = maxLookahead;
    return;
  }

  HalPowerManager::Lock powerLock;
  if (const auto p = section->loadPage(targetPage)) {
    const auto t0 = millis();
    auto scope = fcm->createPrewarmScope(true);
    p->render(renderer, SETTINGS.getReaderFontId(), 0, 0);
    if (!scope.endScanAndPrewarm()) {
      idlePrewarmOffset = maxLookahead;
      return;
    }
    LOG_DBG("ERS", "Idle prewarm: page %d in %lums", targetPage, millis() - t0);
    ++idlePrewarmOffset;
  } else {
    idlePrewarmOffset = maxLookahead;
  }
}

void EpubReaderActivity::openDictionaryWordSelect() {
  if (SETTINGS.dictionaryName[0] == '\0') {
    showDictionaryMessage = true;
    dictionaryMessageTime = millis();
    requestUpdate();
    return;
  }
  startClipSelection(-1, -1, ClipSelectionActivity::Mode::Lookup);
}

void EpubReaderActivity::startClipSelection(const int initialX, const int initialY,
                                            const ClipSelectionActivity::Mode mode,
                                            const ClipSelectionActivity::Selection selection) {
  if (!section || !epub || section->currentPage < 0 || section->currentPage >= section->pageCount) return;

  const int pageNumber = section->currentPage;
  const uint16_t pageCount = section->pageCount;
  const uint16_t spineIndex = static_cast<uint16_t>(currentSpineIndex);
  std::vector<std::unique_ptr<Page>> pages;
  pages.reserve(CLIP_SELECTION_PAGE_WINDOW);
  for (int pageOffset = 0; pageOffset < CLIP_SELECTION_PAGE_WINDOW && pageNumber + pageOffset < pageCount;
       ++pageOffset) {
    auto page = section->loadPage(pageNumber + pageOffset);
    if (!page) break;
    if (pageOffset == 0 && initialX >= 0 && CLIPPINGS.hasClippings()) {
      RenderLock lock;
      const int clippingIndex = clippingAtPoint(*page, initialX, initialY);
      if (clippingIndex >= 0) {
        const bool removed = CLIPPINGS.removeClippingAt(static_cast<size_t>(clippingIndex));
        pagePrerender.valid = false;  // a prerendered page may hold the removed highlight
        if (!removed) LOG_ERR("CLIP", "Failed to delete highlighted clipping %d", clippingIndex);
        clippingMessage = removed ? StrId::STR_CLIPPING_REMOVED : StrId::STR_CLIPPING_DELETE_FAILED;
        showClippingMessage = true;
        clippingMessageTime = millis();
        requestUpdate();
        return;
      }
    }
    pages.push_back(std::move(page));
  }
  if (pages.empty()) {
    LOG_ERR("CLIP", "Failed to load page %d for clipping selection", pageNumber);
    requestUpdate();
    return;
  }

  if (buildViewportWidth == 0 || buildViewportHeight == 0) {
    LOG_ERR("CLIP", "Cannot anchor clipping before the reader viewport is initialized");
    requestUpdate();
    return;
  }
  const uint32_t layoutSignature =
      readerRenderSpecSignature(SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight));

  int marginTop, marginRight, marginBottom, marginLeft;
  renderer.getOrientedViewableTRBL(&marginTop, &marginRight, &marginBottom, &marginLeft);
  marginTop += SETTINGS.screenMargin;
  marginLeft += SETTINGS.screenMargin;

  std::string chapterTitle;
  const int tocIndex = epub->getTocIndexForSpineIndex(currentSpineIndex);
  if (tocIndex >= 0) chapterTitle = epub->getTocItem(tocIndex).title;
  std::string bookTitle = epub->getTitle();
  std::string author = epub->getAuthor();

  auto activity = makeUniqueNoThrow<ClipSelectionActivity>(renderer, mappedInput, std::move(pages), marginLeft,
                                                           marginTop, initialX, initialY, mode, selection);
  if (!activity) {
    LOG_ERR("CLIP", "Failed to allocate clipping selection activity");
    requestUpdate();
    return;
  }
  startActivityForResult(std::move(activity), [this, spineIndex, pageNumber, pageCount, layoutSignature,
                                               bookTitle = std::move(bookTitle), author = std::move(author),
                                               chapterTitle = std::move(chapterTitle)](const ActivityResult& result) {
    if (result.isCancelled) {
      requestUpdate();
      return;
    }
    const auto& clipping = std::get<ClippingResult>(result.data);
    const uint16_t startPage = static_cast<uint16_t>(pageNumber + clipping.startPageOffset);
    const uint16_t endPage = static_cast<uint16_t>(pageNumber + clipping.endPageOffset);
    if (section && currentSpineIndex == spineIndex && endPage < section->pageCount) {
      section->currentPage = endPage;
      currentPageVisibleOffset = section->getVisibleTextOffsetForPage(endPage);
    }
    if (clipping.action == ClippingResult::Action::Bookmark) {
      addBookmark();
      requestUpdate();
      return;
    }
    if (clipping.action == ClippingResult::Action::Lookup) {
      auto page = section ? section->loadPage(section->currentPage) : nullptr;
      if (!page) {
        LOG_ERR("CLIP", "Failed to load lookup page");
        requestUpdate();
        return;
      }
      int top, right, bottom, left;
      renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
      std::string chapter = chapterTitle;
      if (section && currentSpineIndex == spineIndex) {
        // TOC anchors are indexed by rendered page, not by the selected word's offset.
        // Multiple chapter anchors on one page cannot be distinguished here.
        const int selectedTocIndex = section->getTocIndexForPage(startPage);
        if (selectedTocIndex >= 0) chapter = epub->getTocItem(selectedTocIndex).title;
      }
      VocabularyContext vocabulary;
      vocabulary.title = std::move(bookTitle);
      vocabulary.author = std::move(author);
      vocabulary.chapter = std::move(chapter);
      vocabulary.page = startPage + 1;
      vocabulary.spine = spineIndex;
      vocabulary.startOffset = clipping.startOffset;
      if (SETTINGS.vocabularyHistoryEnabled && !vocabularyMetadata) {
        auto metadata = makeUniqueNoThrow<Epub::SyncMetadata>();
        if (metadata && epub->loadSyncMetadata(*metadata)) {
          vocabularyMetadata = std::move(metadata);
        }
      }
      if (vocabularyMetadata) {
        vocabulary.series = vocabularyMetadata->series;
        vocabulary.seriesIndex = vocabularyMetadata->seriesIndex;
      }
      auto lookup = makeUniqueNoThrow<DictionaryWordSelectActivity>(
          renderer, mappedInput, std::move(page), left + SETTINGS.screenMargin, top + SETTINGS.screenMargin,
          clipping.text, std::move(vocabulary));
      if (!lookup) {
        LOG_ERR("CLIP", "OOM: dictionary lookup activity");
        requestUpdate();
        return;
      }
      // Retain the selected range on both touch and button devices, including multi-page selections.
      const ClipSelectionActivity::Selection restore{clipping.startPageOffset, clipping.endPageOffset,
                                                     clipping.startWordIndex, clipping.endWordIndex, true};
      startActivityForResult(std::move(lookup), [this, spineIndex, pageNumber, restore](const ActivityResult& result) {
        if (result.isCancelled) return;
        if (section && currentSpineIndex == spineIndex && pageNumber < section->pageCount) {
          section->currentPage = pageNumber;
          currentPageVisibleOffset = section->getVisibleTextOffsetForPage(pageNumber);
          startClipSelection(-1, -1, ClipSelectionActivity::Mode::Lookup, restore);
        } else {
          // The book or layout changed while the dictionary was open.
          openDictionaryWordSelect();
        }
      });
      return;
    }
    const uint16_t paragraphIndex =
        section ? section->getParagraphIndexForPage(startPage).value_or(UINT16_MAX) : UINT16_MAX;
    const auto addResult = CLIPPINGS.addClipping(
        spineIndex, startPage, endPage, pageCount, clipping.startWordIndex, clipping.endWordIndex, clipping.wordCount,
        chapterTitle.c_str(), paragraphIndex, clipping.text, layoutSignature, clipping.startOffset, clipping.endOffset);
    bool exported = false;
    if (addResult == ClippingStore::AddResult::Added) {
      exported = ClippingsManager::saveClipping(bookTitle, author, chapterTitle, startPage + 1, clipping.text);
    }
    clippingMessage = addResult == ClippingStore::AddResult::LimitReached ? StrId::STR_CLIPPING_LIMIT_REACHED
                      : exported                                          ? StrId::STR_CLIPPING_SAVED
                      : addResult == ClippingStore::AddResult::Added      ? StrId::STR_CLIPPING_EXPORT_FAILED
                                                                          : StrId::STR_CLIPPING_FAILED;
    showClippingMessage = true;
    clippingMessageTime = millis();
    if (PRERENDER_BUILT) {
      RenderLock lock;
      pagePrerender.valid = false;  // a prerendered page may lack the new highlight
    }
    requestUpdate();
  });
}

void EpubReaderActivity::openFootnoteSelect(const bool reopenMenuOnCancel) {
  if (!section || currentPageFootnotes.empty()) return;
  if (currentPageFootnotes.size() == 1) {
    navigateToHref(currentPageFootnotes[0].href, true);
    return;
  }

  auto page = section->loadPage(section->currentPage);
  if (!page) return;

  int orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft;
  renderer.getOrientedViewableTRBL(&orientedMarginTop, &orientedMarginRight, &orientedMarginBottom,
                                   &orientedMarginLeft);
  orientedMarginTop += SETTINGS.screenMargin;
  orientedMarginLeft += SETTINGS.screenMargin;
  auto selector = makeUniqueNoThrow<EpubReaderFootnoteSelectActivity>(renderer, mappedInput, std::move(page),
                                                                      orientedMarginLeft, orientedMarginTop);
  if (!selector) {
    LOG_ERR("ERA", "OOM: EpubReaderFootnoteSelectActivity");
    return;
  }
  startActivityForResult(std::move(selector), [this, reopenMenuOnCancel](const ActivityResult& result) {
    if (result.isCancelled) {
      if (reopenMenuOnCancel) {
        openReaderMenu();
      } else {
        requestUpdate();
      }
      return;
    }
    const auto& footnoteResult = std::get<FootnoteResult>(result.data);
    navigateToHref(footnoteResult.href, true);
    requestUpdate();
  });
}

void EpubReaderActivity::openClippings() {
  if (!CLIPPINGS.hasClippings()) {
    requestUpdate();
    return;
  }
  auto list = makeUniqueNoThrow<EpubReaderClippingListActivity>(renderer, mappedInput);
  if (!list) {
    LOG_ERR("CLIP", "OOM: clipping list");
    return;
  }
  startActivityForResult(std::move(list), [this](const ActivityResult& result) {
    if (PRERENDER_BUILT) {
      RenderLock lock;
      pagePrerender.valid = false;  // a clipping may have been deleted from the list
    }
    if (!result.isCancelled) {
      if (const auto* progress = std::get_if<ProgressChangeResult>(&result.data)) {
        applyProgressChange(*progress);
        return;
      }
    }
    requestUpdate();
  });
}

void EpubReaderActivity::loop() {
  if (loadFailurePopup.isActive()) {
    loadFailurePopup.handleInput(mappedInput, [this] { requestUpdate(); });
    return;
  }
  if (!epub) {
    finish();
    return;
  }
#if CROSSPOINT_TTS
  if (readAloudPopup.isActive()) {
    // Play from the power button or the control center: a pause message closes and reading goes on.
    if (!readAloudPopupEndsOnPlay || !READ_ALOUD.isActive() || READ_ALOUD.isPaused()) {
      readAloudPopup.handleInput(mappedInput, [this] { requestUpdate(); });
      return;
    }
    {
      RenderLock lock;
      readAloudPopup.dismiss();
      oweReadAloudClean();  // a full paint, not a highlight-only one over the message
    }
    requestUpdate();
  }
#endif

  rememberBookOnceRendered();
  if (bookRemembered && !acquiredLcplPath.empty()) {
    // The first page is now visible; a passphrase cancellation or failed
    // protected open never reaches this point. Keep the license if archiving
    // fails so it can be retried manually.
    if (!archiveOpenedLcpLicense(acquiredLcplPath))
      LOG_ERR("LCP", "Retaining unarchived acquisition license: %s", acquiredLcplPath.c_str());
    acquiredLcplPath.clear();
  }
  if (syncOnOpenPending && bookRemembered) {
    syncOnOpenPending = false;  // Suppress retries and loops on internal reader returns.
    if (KOREADER_STORE.getSyncOnBookOpen() && KOREADER_STORE.hasCredentials() &&
        powerManager.getBatteryPercentage() >= 20) {
      launchKOReaderSync(/*automatic=*/true);
      return;
    }
  }

  // The radio stopped for a chapter build: once the render task has let go of the lock, that page
  // is on screen; once the build tick below has finished the chapter, no parser is left alive and
  // the radio may start again.
  if (radioReleasedForBuild.load()) {
    RenderLock lock(RenderLock::Mode::Try);
    if (lock.ownsLock() && !(section && section->isBuilding())) {
      radioReleasedForBuild = false;
      bleturner::afterPaint();
    }
  }

  // The remote linked, or failed to, after the status bar showed its note: paint the page again.
  {
    RenderLock lock(RenderLock::Mode::Try);
    if (lock.ownsLock()) {
      flushProgressCheckpoint(false);
      if (linkNoteTitle.repaint(bleturner::linkNote())) requestUpdate();
    }
  }

  // Someone else turned the screen while this reader was stacked (the control
  // center's orientation tile). Reflow before the next render, or the page
  // would be drawn with a layout built for the previous frame size.
  if (appliedOrientation != SETTINGS.orientation) {
    discardOverlayPage();
    applyOrientation(SETTINGS.orientation, false);
    requestUpdate();
    return;
  }

  {
    RenderLock lock(RenderLock::Mode::Try);
    // Never while the radio holds the heap: once the reader reaches the watermark, the build starts in
    // renderBook(), which stops the radio first.
    if (lock.ownsLock() && section && !section->isBuilding() && section->isPartial() && buildViewportWidth > 0 &&
        !partialRebuildStartFailed && !bleturner::holdsHeap() &&
        section->currentPage + PARTIAL_REBUILD_START_MARGIN >= static_cast<int>(section->pageCount)) {
      const ReaderRenderSpec buildSpec = SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight);
      if (!section->startBuild(buildSpec)) {
        partialRebuildStartFailed = true;
        LOG_ERR("ERS", "Failed to start deferred partial extension build");
      } else {
        LOG_DBG("ERS", "Reader near partial watermark (%d/%d), resuming extension build", section->currentPage,
                section->pageCount);
      }
    }
  }

  const bool atEndOfBook = currentSpineIndex > 0 && currentSpineIndex >= epub->getSpineItemsCount();
  clearEndOfBookOptionsIfNeeded();

  // A plugin-replaced end-of-book finish latches `bookFinished`: the handoff
  // stepped back off the end, so without the latch the finished-book handling
  // below would skip (or undo) on the very next pass. Leaving the last chapter
  // (or paging back or a percent jump, see pageTurn/skipPages/jumpToPercent)
  // resumes reading and drops it.
  if (bookFinished && currentSpineIndex < epub->getSpineItemsCount() - 1) bookFinished = false;
  const bool finished = atEndOfBook || bookFinished;

  if (SETTINGS.removeReadBooksFromRecents) {
    if (finished && !recentsEntryRemoved) {
      recentsEntryRemoved = RECENT_BOOKS.removeByPath(epub->getPath());
    } else if (!finished && recentsEntryRemoved) {
      RECENT_BOOKS.addBook(epub->getPath(), epub->getTitle(), epub->getAuthor(), epub->getThumbBmpPath());
      recentsEntryRemoved = false;
    }
  }

  if (finished) {
    pendingReadFolderMove = SETTINGS.moveFinishedToReadFolder && !isInReadFolder(epub->getPath());
  } else {
    pendingReadFolderMove = false;
  }

  const bool rtlBook = ReaderUtils::isRtlBookLanguage(epub->getLanguage());
  const auto touch = ReaderUtils::detectTouchPageTurn(renderer, mappedInput, rtlBook);

  if (showBookmarkMessage && (millis() - bookmarkMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {
    showBookmarkMessage = false;
    requestUpdate();
  }

  if (showDictionaryMessage && (millis() - dictionaryMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {
    showDictionaryMessage = false;
    requestUpdate();
  }

  if (showFontDamagedMessage && (millis() - fontDamagedMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {
    showFontDamagedMessage = false;
    requestUpdate();
  }

  // The toolbar reader menu owns all input while shown, ahead of the automatic page turn
  // below: the More panel's rate popup switches automatic turning on and leaves the panel
  // open, so the timer must neither flip the page under it nor eat the panel's next
  // Confirm/Back release.
  if (overlay != Overlay::None) {
    if (usesToolbarMenu()) {
      // Hold the interval at zero elapsed so closing the panel starts a fresh one.
      lastPageTurnTime = millis();
      handleOverlayInput();
#if CROSSPOINT_TTS
      if (overlay != Overlay::None) {
        readAloudTick(/*stacked=*/false);  // reading goes on under the panel
        refreshMoreReadAloudRows();
      }
#endif
      return;
    }
    // The style was switched off while an overlay was up (Settings reached via
    // the More panel); fall back to the clean page.
    overlay = Overlay::None;
    discardOverlayPage();
    requestUpdate();
    return;
  }

  int selectionX = 0;
  int selectionY = 0;
  if (!atEndOfBook && SETTINGS.touchReaderControls && mappedInput.wasScreenLongPress(selectionX, selectionY)) {
    automaticPageTurnActive = false;
    pendingManualTurn = 0;
    startClipSelection(selectionX, selectionY);
    return;
  }

  switch (mappedInput.homeButtonAction()) {
    case HomeButtonAction::FileBrowser:
    case HomeButtonAction::ReaderMenu:
    case HomeButtonAction::Bookmark:
    case HomeButtonAction::Sync:
    case HomeButtonAction::Dictionary:
    case HomeButtonAction::Footnotes:
    case HomeButtonAction::CreateClipping:
      automaticPageTurnActive = false;
      break;
    default:
      break;
  }

  // Link taps take priority over the reader-menu and page-turn zones.
  if (!atEndOfBook && SETTINGS.touchReaderControls && mappedInput.hasTouch()) {
    int touchX = 0;
    int touchY = 0;
    if (mappedInput.wasScreenTapped(touchX, touchY)) {
      std::string tappedHref;
      {
        RenderLock lock;
        const auto* link = EpubReaderUtils::linkAtPoint(currentPageLinks, touchX, touchY, currentPageLinkMarginLeft,
                                                        currentPageLinkMarginTop);
        if (link) {
          tappedHref = link->href();
        }
      }
      if (!tappedHref.empty()) {
        navigateToHref(tappedHref, true);
        haptic_feedback::touchAction();
        return;
      }
    }
  }

#if FREEINK_CAP_TOUCH
  if (!atEndOfBook && handleTapZone(rtlBook)) return;
#endif

  if (automaticPageTurnActive) {
    const bool touchStopsAutoTurn = ReaderUtils::isTouchMenuGesture(renderer, mappedInput, rtlBook);
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) ||
        mappedInput.wasReleased(MappedInputManager::Button::Back) || touchStopsAutoTurn) {
      automaticPageTurnActive = false;
      if (touchStopsAutoTurn) haptic_feedback::touchAction();
      requestUpdate();
      return;
    }

    if (!section) {
      requestUpdate();
      return;
    }

    if (RenderLock::peek()) {
      lastPageTurnTime = millis();
      return;
    }

    if ((millis() - lastPageTurnTime) >= pageTurnDuration) {
      const bool succeeded = pageTurn(true);
      notePageTurn(true, succeeded);
      requestUpdate();
      return;
    }
  }

  if (showClippingMessage && (millis() - clippingMessageTime) >= ReaderUtils::BOOKMARK_MESSAGE_DURATION_MS) {
    showClippingMessage = false;
    requestUpdate();
  }

  // While the end-of-book suggestion menu is up it owns Confirm/Back/navigation, so it
  // gets this tick's input first and the long-press shortcuts below stay inert behind it
  // -- a hold there must not drop a bookmark onto the suggestion screen or paint the
  // dictionary word picker over it. Anything the menu does not handle (long-press Back to
  // the file browser, say) still falls through to the regular handlers.
  // reader.end fires here (and a replacer app takes over the end-of-book screen).
  if (handleEndOfBookReached()) {
    return;
  }
  if (handleEndOfBookMenu()) {
    return;
  }
  const bool endOfBookMenuOpen = endOfBookMenuActive();

  const unsigned long confirmHoldMs = confirmLongPressThreshold();
  // wasLongPressed() suppresses the release that follows it, so leave it unpolled while
  // the end-of-book menu owns Confirm -- otherwise the menu never sees that release.
  const bool confirmLongPressed = !endOfBookMenuOpen && confirmHoldMs != 0 &&
                                  mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, confirmHoldMs);
  const bool confirmReleased = mappedInput.wasReleased(MappedInputManager::Button::Confirm);
  if (confirmLongPressed) {
    switch (SETTINGS.longPressMenuFunction) {
      case CrossPointSettings::LP_MENU_BOOKMARK:
        addBookmark();
        break;
      case CrossPointSettings::LP_MENU_KOSYNC:
        if (launchKOReaderSync()) {
          return;
        }
        break;
      case CrossPointSettings::LP_MENU_DICTIONARY:
        openDictionaryWordSelect();
        return;
      case CrossPointSettings::LP_MENU_CREATE_CLIPPING:
        startClipSelection();
        return;
      case CrossPointSettings::LP_MENU_FOOTNOTES:
        if (footnoteDepth > 0) {
          restoreSavedPosition();
        } else {
          openFootnoteSelect(false);
        }
        return;
      case CrossPointSettings::LP_MENU_READER_MENU:
      case CrossPointSettings::LP_MENU_DISABLED:
      default:
        break;
    }
  }

  if (!endOfBookMenuOpen) {
    switch (mappedInput.homeButtonAction()) {
      case HomeButtonAction::Bookmark:
        if (!showBookmarkMessage) addBookmark();
        return;
      case HomeButtonAction::Sync:
        launchKOReaderSync();
        return;
      case HomeButtonAction::Dictionary:
        if (!showDictionaryMessage) openDictionaryWordSelect();
        return;
      case HomeButtonAction::CreateClipping:
        startClipSelection();
        return;
      case HomeButtonAction::ReaderMenu:
        if (usesToolbarMenu() && section)
          openOverlay(Overlay::Toolbar);
        else
          openReaderMenu();
        return;
      default:
        break;
    }
  }

  // Two-finger pinch steps the font size: spread apart = larger, pinch in = smaller.
  // Metalio E-Ink4-Plus only until the other multi-touch boards are tested.
  float pinchScale = 1.0f;
  if (!atEndOfBook && SETTINGS.touchReaderControls && BoardConfig::isMetalioEInk4Plus() &&
      mappedInput.wasPinch(pinchScale)) {
    stepFontSize(pinchScale > 1.0f ? 1 : -1);
    return;
  }

  // Link taps take priority over the reader-menu and page-turn zones.
  if (!atEndOfBook && !currentPageLinks.empty() && SETTINGS.touchReaderControls && mappedInput.hasTouch()) {
    int touchX = 0;
    int touchY = 0;
    if (mappedInput.wasScreenTapped(touchX, touchY)) {
      const auto* link = EpubReaderUtils::linkAtPoint(currentPageLinks, touchX, touchY, currentPageLinkMarginLeft,
                                                      currentPageLinkMarginTop);
      if (link) {
        navigateToHref(link->href(), true);
        haptic_feedback::touchAction();
        return;
      }
    }
  }

  const bool touchMenu = ReaderUtils::isTouchMenuGesture(renderer, mappedInput, rtlBook);
  if (confirmReleased || touchMenu) {
    if (touchMenu) haptic_feedback::touchAction();
    // Toolbar style: the page is on screen and in the framebuffer, so paint the
    // toolbar over it (one refresh) instead of pushing a full-screen menu.
    if (usesToolbarMenu() && section) {
      pendingManualTurn = 0;
      openOverlay(Overlay::Toolbar);
    } else {
      openReaderMenu();
    }
    return;  // no build step before the menu shows
  }

  if (footnoteDepth > 0 && mappedInput.wasReleased(MappedInputManager::Button::Back) &&
      mappedInput.getHeldTime() < ReaderUtils::GO_BACK_OR_HOME_MS) {
    restoreSavedPosition();
    return;
  }

  if (handleBackNavigation()) {
    return;
  }

  if (!endOfBookMenuOpen && SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::CREATE_CLIPPING &&
      mappedInput.wasPowerSingleClick() && !mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    startClipSelection();
    return;
  }

  if (!endOfBookMenuOpen && SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::PWR_DICTIONARY &&
      mappedInput.wasReleased(MappedInputManager::Button::Power) &&
      !mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    openDictionaryWordSelect();
    return;
  }

  if (!endOfBookMenuOpen &&
      (mappedInput.homeButtonAction() == HomeButtonAction::Footnotes ||
       (SETTINGS.shortPwrBtn == CrossPointSettings::SHORT_PWRBTN::FOOTNOTES && mappedInput.wasPowerSingleClick() &&
        !mappedInput.wasReleased(MappedInputManager::Button::Down)))) {
    if (footnoteDepth > 0) {
      restoreSavedPosition();
    } else {
      openFootnoteSelect(false);
    }
    return;
  }

  constexpr unsigned long kMinManualTurnGapMs = 200;
  bool turnGuardActive = RenderLock::peek() || (millis() - lastPageTurnTime) < kMinManualTurnGapMs;
  bool queuedTurnTouch = false;
  // Taps queued while the panel was busy collapse into one refresh that
  // lands on the final page. A run pauses at a chapter edge: the next
  // section has to load before it can be paged through.
  const auto applyQueuedTurns = [this, &queuedTurnTouch](const int8_t pending) -> int8_t {
    const bool forward = pending > 0;
    int queued = forward ? pending : -pending;
    int held = 0;
    if (forward) {
      const auto turns =
          splitQueuedForwardTurns(queued, section->isBuilding(), section->currentPage, section->pageCount);
      queued = turns.now;
      held = turns.held;
    }
    bool succeeded = false;
    while (queued > 0 && section && !isAtEndOfBook()) {
      if (!pageTurnLocked(forward)) break;
      succeeded = true;
      --queued;
    }
    readerSession.noteTurn(forward, succeeded);
    queuedTurnTouch = succeeded && pendingManualTurnTouch;
    pendingManualTurnTouch = false;
    requestUpdate();
    // Held turns follow the render that finds where the chapter ends; a run
    // that crossed into another chapter resumes once that chapter has loaded.
    const int carried = isAtEndOfBook() ? 0 : queuedTurnsToCarry(queued, held, !section);
    return static_cast<int8_t>(forward ? carried : -carried);
  };
  if (pendingManualTurn != 0 && !turnGuardActive) {
    RenderLock lock(RenderLock::Mode::Try);
    turnGuardActive = !lock.ownsLock();
    if (!turnGuardActive && drainQueuedTurns(pendingManualTurn, section != nullptr, millis() - lastPageTurnTime,
                                             applyQueuedTurns) == QueuedTurnsPass::Done) {
      lock.unlock();
      if (isAtEndOfBook() && pluginevents::anyEndOfBookReplacer()) {
        handleEndOfBookReached();
        return;
      }
      if (queuedTurnTouch) haptic_feedback::touchAction();
      return;
    }
  }

  auto [prevTriggered, nextTriggered, fromTilt] = ReaderUtils::detectPageTurn(mappedInput);
  prevTriggered = prevTriggered || touch.prev;
  nextTriggered = nextTriggered || touch.next;
  if (!prevTriggered && !nextTriggered) {
#if CROSSPOINT_TTS
    readAloudTick(/*stacked=*/false);
#endif
    // Nothing to act on in this frame: build more of the chapter or prewarm ahead.
    if (!backgroundBuildTick()) {
      idlePrewarmTick();
    }
    return;
  }

  if (handleEndOfBookPageTurn(prevTriggered, nextTriggered)) {
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Power) &&
      mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    return;
  }

  const unsigned long heldMs = (touch.prev || touch.next) ? touch.heldMs : mappedInput.getHeldTime();
  const bool longPress = !fromTilt && heldMs >= ReaderUtils::SKIP_HOLD_MS;
  if (longPress && SETTINGS.longPressButtonBehavior == SETTINGS.CHAPTER_SKIP) {
    const bool succeeded = skipPages(nextTriggered ? 1 : -1);
    notePageTurn(false, succeeded);
    if (succeeded && (touch.prev || touch.next)) haptic_feedback::touchAction(true);
    requestUpdate();
    return;
  }

  if (longPress && SETTINGS.longPressButtonBehavior == SETTINGS.ORIENTATION_CHANGE) {
    const uint8_t newOrientation =
        nextTriggered ? (SETTINGS.orientation - 1 + SETTINGS.ORIENTATION_COUNT) % SETTINGS.ORIENTATION_COUNT
                      : (SETTINGS.orientation + 1) % SETTINGS.ORIENTATION_COUNT;
    applyOrientation(newOrientation);
    if (touch.prev || touch.next) haptic_feedback::touchAction(true);
    requestUpdate();
    return;
  }

  const bool sectionLoaded = section != nullptr;
  // While a chapter loads, presses can adjust turns carried over from the previous chapter.
  if (sectionLoaded ? turnGuardActive : pendingManualTurn != 0) {
    pendingManualTurn = queueTurn(pendingManualTurn, !prevTriggered);
    pendingManualTurnTouch = touch.prev || touch.next;
    return;
  }
  if (!sectionLoaded) {
    requestUpdate();
    return;
  }

  const bool succeeded = pageTurn(!prevTriggered);
  notePageTurn(!prevTriggered, succeeded);
  if (succeeded && (touch.prev || touch.next)) haptic_feedback::touchAction();
  requestUpdate();
}

void EpubReaderActivity::jumpToPercent(int percent) {
  if (!epub) return;
  const size_t bookSize = epub->getBookSize();
  if (bookSize == 0) return;

  percent = clampPercent(percent);

  size_t targetSize =
      (bookSize / 100) * static_cast<size_t>(percent) + (bookSize % 100) * static_cast<size_t>(percent) / 100;
  if (percent >= 100) targetSize = bookSize - 1;

  const int spineCount = epub->getSpineItemsCount();
  if (spineCount == 0) return;

  int targetSpineIndex = spineCount - 1;
  size_t prevCumulative = 0;

  const int found = epub->getSpineIndexForSize(targetSize);
  if (found >= 0) {
    targetSpineIndex = found;
    prevCumulative = (found > 0) ? epub->getCumulativeSpineItemSize(found - 1) : 0;
  }

  const size_t cumulative = epub->getCumulativeSpineItemSize(targetSpineIndex);
  const size_t spineSize = (cumulative > prevCumulative) ? (cumulative - prevCumulative) : 0;
  pendingSpineProgress =
      (spineSize == 0) ? 0.0f : static_cast<float>(targetSize - prevCumulative) / static_cast<float>(spineSize);
  pendingSpineProgress = std::clamp(pendingSpineProgress, 0.0f, 1.0f);

  {
    RenderLock lock;
    clearDeferredReposition();
    bookFinished = false;  // an explicit jump resumes reading, even inside the last chapter
    currentSpineIndex = targetSpineIndex;
    nextPageNumber = 0;
    pendingPercentJump = true;
    section.reset();
  }
  requestUpdate();
}

void EpubReaderActivity::applyProgressChange(const ProgressChangeResult& sync) {
  if (sync.hasVisibleTextOffset && sync.spineIndex >= 0 && sync.spineIndex < epub->getSpineItemsCount()) {
    RenderLock lock;
    clearDeferredReposition();
    const auto page = section && currentSpineIndex == sync.spineIndex
                          ? section->getPageForVisibleTextOffset(sync.visibleTextOffset)
                          : std::nullopt;
    if (page) {
      section->currentPage = *page;
    } else {
      currentSpineIndex = sync.spineIndex;
      pendingOffsetJump = sync.visibleTextOffset;
      nextPageNumber = std::max(0, sync.page);
      section.reset();
    }
    requestUpdate();
    return;
  }

  int targetSpineIndex = sync.spineIndex;
  int targetPage = sync.page;
  const int activeTotalPages = section ? section->estimatedTotalPages() : 0;
  const bool cachedPageMatchesActiveSection = section && sync.totalPages > 0 && currentSpineIndex == sync.spineIndex &&
                                              sync.page >= 0 && sync.page < sync.totalPages &&
                                              activeTotalPages == sync.totalPages;

  if (!cachedPageMatchesActiveSection && sync.hasSavedProgress) {
    const int totalPages = section ? section->estimatedTotalPages() : cachedChapterTotalPageCount;
    CrossPointPosition fallback =
        ProgressMapper::toCrossPoint(epub, {sync.xpath, sync.percentage}, renderer, currentSpineIndex, totalPages);
    targetSpineIndex = fallback.spineIndex;
    targetPage = fallback.pageNumber;
  }

  RenderLock lock;
  clearDeferredReposition();

  if (currentSpineIndex != targetSpineIndex) {
    currentSpineIndex = targetSpineIndex;
    nextPageNumber = targetPage;
    section.reset();
  } else if (section && section->currentPage != targetPage) {
    const int clampedTargetPage = std::max(0, targetPage);
    section->currentPage = clampedTargetPage;
  } else if (!section) {
    nextPageNumber = targetPage;
  }
  requestUpdate();
}

int EpubReaderActivity::currentTocIndex() const {
  if (!epub) return 0;
  if (section) return std::max(0, section->getTocIndexForPage(section->currentPage));
  // Child screens may have released the section; its saved anchor map remains readable.
  Section cachedSection(epub, currentSpineIndex, renderer);
  return std::max(0, cachedSection.getTocIndexForPage(nextPageNumber));
}

void EpubReaderActivity::openTextSettings(const bool reopenMenu) {
  startActivityForResult(std::make_unique<TextSettingsActivity>(renderer, mappedInput, &sdFontSystem.registry(),
                                                                TextSettingsActivity::Tab::Family),
                         [this, reopenMenu](const ActivityResult&) {
                           {
                             RenderLock lock;
                             if (section) {
                               rememberCurrentContentOffset();
                               cachedSpineIndex = currentSpineIndex;
                               cachedChapterTotalPageCount = section->pageCount;
                               nextPageNumber = section->currentPage;
                             }
                             section.reset();
                           }
                           if (reopenMenu) {
                             openReaderMenu();
                           } else {
                             requestUpdate();
                           }
                         });
}

void EpubReaderActivity::openBookmarks(const bool reopenMenuOnCancel) {
  startActivityForResult(std::make_unique<EpubReaderBookmarksActivity>(renderer, mappedInput, epub, epub->getPath()),
                         [this, reopenMenuOnCancel](const ActivityResult& result) {
                           loadCachedBookmarks();
                           if (!result.isCancelled) {
                             applyProgressChange(std::get<ProgressChangeResult>(result.data));
                           } else if (reopenMenuOnCancel) {
                             openReaderMenu();
                           } else {
                             requestUpdate();
                           }
                         });
}

#if FREEINK_CAP_TOUCH
bool EpubReaderActivity::onTapZoneAction(const tap_zones::Action action) {
  switch (action) {
    case tap_zones::Action::Back:
      if (footnoteDepth > 0) {
        haptic_feedback::touchAction();
        restoreSavedPosition();
        return true;
      }
      return ReaderActivity::onTapZoneAction(action);
    case tap_zones::Action::Bookmarks:
      haptic_feedback::touchAction();
      automaticPageTurnActive = false;
      pendingManualTurn = 0;
      openBookmarks(false);
      return true;
    case tap_zones::Action::FontSettings:
      haptic_feedback::touchAction();
      automaticPageTurnActive = false;
      pendingManualTurn = 0;
      openTextSettings(false);
      return true;
    case tap_zones::Action::ToggleBookmark:
      if (!section || !epub) return false;
      haptic_feedback::touchAction();
      automaticPageTurnActive = false;
      pendingManualTurn = 0;
      addBookmark();
      return true;
    default:
      return ReaderActivity::onTapZoneAction(action);
  }
}
#endif

void EpubReaderActivity::onReaderMenuConfirm(EpubReaderMenuActivity::MenuAction action) {
  switch (action) {
    case EpubReaderMenuActivity::MenuAction::SELECT_CHAPTER: {
      int tocIndex;
      // Release the section while the chapter list is up (mirrors the
      // TEXT_SETTINGS path): picking a chapter resets it anyway, and its
      // tens-of-KB footprint is the difference between the chapter list
      // holding its CJK glyph arena (RAM-only repaints) and re-reading
      // glyphs from SD on every row step. Cancel restores via the same
      // cached-position rebuild TEXT_SETTINGS uses.
      {
        RenderLock lock;
        tocIndex = currentTocIndex();
        if (section) {
          rememberCurrentContentOffset();
          cachedSpineIndex = currentSpineIndex;
          cachedChapterTotalPageCount = section->pageCount;
          nextPageNumber = section->currentPage;
        }
        section.reset();
      }
      startActivityForResult(
          std::make_unique<EpubReaderChapterSelectionActivity>(renderer, mappedInput, epub, tocIndex),
          [this](const ActivityResult& result) {
            if (result.isCancelled) {
              openReaderMenu();
              return;
            }
            const auto& chapterResult = std::get<ChapterResult>(result.data);
            RenderLock lock;
            clearDeferredReposition();
            currentSpineIndex = chapterResult.spineIndex;
            pendingAnchor = chapterResult.anchor;
            nextPageNumber = 0;
            section.reset();
            requestUpdate();
          });
      break;
    }
    case EpubReaderMenuActivity::MenuAction::FOOTNOTES: {
      openFootnoteSelect(true);
      break;
    }
    case EpubReaderMenuActivity::MenuAction::STATUS_BAR_SETTINGS: {
      // Release chapter buffers before opening the settings on non-PSRAM boards.
      {
        RenderLock lock;
        if (section) {
          rememberCurrentContentOffset();
          cachedSpineIndex = currentSpineIndex;
          cachedChapterTotalPageCount = section->pageCount;
          nextPageNumber = section->currentPage;
        }
        section.reset();
      }
      auto settings = makeUniqueNoThrow<StatusBarSettingsActivity>(renderer, mappedInput);
      if (!settings) {
        LOG_ERR("ERS", "OOM: Reader status bar settings");
        openReaderMenu();
        break;
      }
      startActivityForResult(std::move(settings), [this](const ActivityResult&) { openReaderMenu(); });
      break;
    }
    case EpubReaderMenuActivity::MenuAction::DECORATORS: {
      // The same reader position preservation used for chapter selection:
      // release the section before pushing two nested lists on low-RAM boards.
      {
        RenderLock lock;
        if (section) {
          rememberCurrentContentOffset();
          cachedSpineIndex = currentSpineIndex;
          cachedChapterTotalPageCount = section->pageCount;
          nextPageNumber = section->currentPage;
        }
        section.reset();
      }
      auto decorators =
          makeUniqueNoThrow<PaperGuidesActivity>(renderer, mappedInput, PaperGuidesActivity::Page::Decorators);
      if (!decorators) {
        LOG_ERR("ERS", "OOM: Reader decorators");
        openReaderMenu();
        break;
      }
      startActivityForResult(std::move(decorators), [this](const ActivityResult&) { openReaderMenu(); });
      break;
    }
    case EpubReaderMenuActivity::MenuAction::TEXT_SETTINGS: {
      openTextSettings(true);
      break;
    }
    case EpubReaderMenuActivity::MenuAction::BLUETOOTH:
    case EpubReaderMenuActivity::MenuAction::STATUS_BAR_TOGGLE:
    case EpubReaderMenuActivity::MenuAction::NIGHT_MODE:
      // Handled in-place by EpubReaderMenuActivity so its On/Off value updates
      // without closing the menu.
      break;
    case EpubReaderMenuActivity::MenuAction::FRONTLIGHT:
      // Handled in-place by EpubReaderMenuActivity using the live frontlight HAL.
      break;
    case EpubReaderMenuActivity::MenuAction::GO_TO_PERCENT: {
      const int initialPercent = bookPercentFor(chapterPosition());
      startActivityForResult(
          std::make_unique<EpubReaderPercentSelectionActivity>(renderer, mappedInput, initialPercent),
          [this](const ActivityResult& result) {
            if (result.isCancelled) {
              openReaderMenu();
            } else {
              jumpToPercent(std::get<PercentResult>(result.data).percent);
            }
          });
      break;
    }
    case EpubReaderMenuActivity::MenuAction::DICTIONARY: {
      openDictionaryWordSelect();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::DISPLAY_QR: {
      if (section && section->currentPage >= 0 && section->currentPage < section->pageCount) {
        std::string fullText = section->getTextFromSectionFile();
        if (!fullText.empty()) {
          startActivityForResult(std::make_unique<QrDisplayActivity>(renderer, mappedInput, fullText),
                                 [this](const ActivityResult&) { openReaderMenu(); });
          break;
        }
      }
      requestUpdate();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::GO_HOME: {
      onGoHome();
      return;
    }
    case EpubReaderMenuActivity::MenuAction::DELETE_CACHE: {
      {
        RenderLock lock;
        if (epub && section) {
          uint16_t backupSpine = currentSpineIndex;
          uint16_t backupPage = section->currentPage;
          uint16_t backupPageCount = section->pageCount;
          if (onLastPageOfBook()) backupSpine = epub->getSpineItemsCount();
          section.reset();
          epub->clearCache();
          epub->setupCacheDir();
          progressCheckpoint.seed({});
          if (!saveProgress(backupSpine, backupPage, backupPageCount)) {
            LOG_ERR("ERS", "Failed to save progress before cache clear");
          }
        }
      }
      onGoHome();
      return;
    }
    case EpubReaderMenuActivity::MenuAction::SCREENSHOT: {
      {
        RenderLock lock;
        pendingScreenshot = true;
      }
      requestUpdate();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::SYNC: {
      launchKOReaderSync();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::BOOKMARKS: {
      openBookmarks(true);
      break;
    }
    case EpubReaderMenuActivity::MenuAction::SAVE_CLIPPING: {
      startClipSelection();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::VIEW_CLIPPINGS: {
      openClippings();
      break;
    }
    case EpubReaderMenuActivity::MenuAction::TOGGLE_BOOKMARK: {
      addBookmark();
      break;
    }
#if CROSSPOINT_TTS
    case EpubReaderMenuActivity::MenuAction::READ_ALOUD_PANEL:
      openReadAloudPanel(readaloud::Feature::Voice);
      break;
    case EpubReaderMenuActivity::MenuAction::READ_ALONG_PANEL:
      openReadAloudPanel(readaloud::Feature::Narration);
      break;
    case EpubReaderMenuActivity::MenuAction::READ_ALOUD_GO_TO_POSITION:
      goToReadingPosition();
      break;
#endif
  }
}

unsigned long EpubReaderActivity::confirmLongPressThreshold() const {
  // The setting is hidden on these boards, so a stale stored value must not act.
  if (BoardConfig::hasTouch()) return 0;
  switch (SETTINGS.longPressMenuFunction) {
    case CrossPointSettings::LP_MENU_BOOKMARK:
    case CrossPointSettings::LP_MENU_DICTIONARY:
    case CrossPointSettings::LP_MENU_CREATE_CLIPPING:
    case CrossPointSettings::LP_MENU_FOOTNOTES:
      return ReaderUtils::BOOKMARK_HOLD_MS;
    case CrossPointSettings::LP_MENU_KOSYNC:
      return KOREADER_STORE.hasCredentials() ? ReaderUtils::GO_HOME_MS : 0;
    case CrossPointSettings::LP_MENU_READER_MENU:
    case CrossPointSettings::LP_MENU_DISABLED:
    default:
      return 0;
  }
}

bool EpubReaderActivity::captureSleepSyncProgress(CrossPointPosition& local, SavedProgressPosition& saved,
                                                  KOReaderMetadata& metadata) {
  if (!epub || !section || section->isBuilding() || !bookRemembered || !pageRendered.load()) return false;
  RenderLock lock(*this);
  local = getCurrentPosition();
  if (KOREADER_STORE.getSendMetadata()) {
    metadata.title = epub->getTitle();
    metadata.authors = epub->getAuthor();
    if (KOREADER_STORE.supportsExtendedMetadata()) {
      Epub::SyncMetadata bookMeta;
      if (epub->loadSyncMetadata(bookMeta)) {
        metadata.isbn = std::move(bookMeta.isbn);
        metadata.asin = std::move(bookMeta.asin);
        metadata.series = std::move(bookMeta.series);
        metadata.seriesIndex = bookMeta.seriesIndex;
      }
    }
  }
  if (!saveProgress(currentSpineIndex, section->currentPage, section->estimatedTotalPages())) return false;
  {
    GfxRenderer::FrameBufferLoan loan(renderer);
    saved = ProgressMapper::toSavedProgress(epub, local);
  }
  return !saved.xpath.empty() && std::isfinite(saved.percentage) && saved.percentage >= 0.0f &&
         saved.percentage <= 1.0f;
}

bool EpubReaderActivity::launchKOReaderSync(const bool automatic) {
  const uint32_t sessionSeconds = readerSession.trackedSeconds();
  const uint32_t sessionTurns = readerSession.qualifiedTurns();
  flushReaderSession();

  // Without a KOReader server the sync activity only brings the device online
  // and drains that outbox; a failed join exits back to the reader with the
  // events still queued.
  if (!KOREADER_STORE.hasCredentials()) {
    activityManager.replaceActivity(std::make_unique<KOReaderSyncActivity>(
        renderer, mappedInput, epub->getPath(), getCurrentPosition(), SavedProgressPosition{}, "",
        /*pluginEventsOnly=*/true));
    return true;
  }

  RenderLock renderLock;

  const int currentPage = section ? section->currentPage : nextPageNumber;
  const int totalPages = section ? section->estimatedTotalPages() : cachedChapterTotalPageCount;

  CrossPointPosition localPos = getCurrentPosition();
  SavedProgressPosition localKoPos;
  const int tocIdx = epub->getTocIndexForSpineIndex(currentSpineIndex);
  std::string localChapterName = (tocIdx >= 0) ? epub->getTocItem(tocIdx).title : "";
  const std::string savedEpubPath = epub->getPath();

  if (!saveProgress(currentSpineIndex, currentPage, totalPages)) {
    LOG_ERR("KOSync", "Aborting sync because current progress could not be saved");
    pendingSyncSaveError = true;
    requestUpdate();
    return true;
  }

  LOG_DBG("KOSync", "Releasing epub for sync (heap before: %u)", (unsigned)ESP.getFreeHeap());
  {
    if (section) {
      nextPageNumber = section->currentPage;
    }
    discardOverlayPage();
    ImageBlock::releaseRenderCache();
    ImageBlock::setExtractor(nullptr, nullptr);
    section.reset();
    if (auto* fcm = renderer.getFontCacheManager()) {
      fcm->releaseSdFontCaches();
    }
    // No rendering may run while the chapter mapper borrows the framebuffer.
    {
      GfxRenderer::FrameBufferLoan loan(renderer);
      localKoPos = ProgressMapper::toSavedProgress(epub, localPos);
    }
    // The destructor can no longer save the back-stack once epub is gone.
    if (footnoteDepth > 0) saveLinkStack();
    rememberBookOnceRendered();
#if CROSSPOINT_VECTOR_FONTS
    bookFontSystem.close();
#endif
    epub.reset();
  }
  LOG_DBG("KOSync", "Epub released (heap after: %u)", (unsigned)ESP.getFreeHeap());

  activityManager.replaceActivity(std::make_unique<KOReaderSyncActivity>(
      renderer, mappedInput, savedEpubPath, localPos, std::move(localKoPos), std::move(localChapterName), false,
      sessionSeconds, sessionTurns, automatic));
  return true;
}

void EpubReaderActivity::applyInitialOrientation() {
  ReaderActivity::applyInitialOrientation();
  appliedOrientation = SETTINGS.orientation;
}

void EpubReaderActivity::applyOrientation(const uint8_t orientation, const bool manual) {
  // Also runs when SETTINGS already holds the new value but this layout was
  // built for the old one — that is what an external change looks like here.
  if (SETTINGS.orientation == orientation && appliedOrientation == orientation && (!manual || !SETTINGS.autoRotate)) {
    return;
  }

  RenderLock lock(*this);
  if (section) {
    rememberCurrentContentOffset();
    cachedSpineIndex = currentSpineIndex;
    cachedChapterTotalPageCount = section->pageCount;
    nextPageNumber = section->currentPage;
  }

  if (manual && SETTINGS.autoRotate) {
    SETTINGS.autoRotate = 0;
    SETTINGS.saveToFile();
  }
  if (SETTINGS.orientation != orientation) {
    SETTINGS.orientation = orientation;
    SETTINGS.saveToFile();
  }
  ReaderUtils::applyOrientation(renderer, SETTINGS.orientation);
  appliedOrientation = orientation;
  section.reset();
}

void EpubReaderActivity::toggleAutoPageTurn(const uint8_t selectedPageTurnOption) {
#if CROSSPOINT_TTS
  // The speech turns the pages; the timer would turn them under it.
  if (readAloud.active()) {
    automaticPageTurnActive = false;
    return;
  }
#endif
  if (selectedPageTurnOption == 0 || selectedPageTurnOption >= std::size(PAGE_TURN_RATES)) {
    automaticPageTurnActive = false;
    return;
  }

  lastPageTurnTime = millis();
  pageTurnDuration = (1UL * 60 * 1000) / PAGE_TURN_RATES[selectedPageTurnOption];
  automaticPageTurnActive = true;

  const auto& config = SETTINGS.readerStatusBar;
  const auto adjusted = activeStatusBar();
  if (BaseTheme::readerStatusBarHeight(renderer, config, reader_status_bar::Edge::Bottom, true) !=
      BaseTheme::readerStatusBarHeight(renderer, adjusted, reader_status_bar::Edge::Bottom, true)) {
    RenderLock lock;
    if (section) {
      rememberCurrentContentOffset();
      cachedSpineIndex = currentSpineIndex;
      cachedChapterTotalPageCount = section->pageCount;
      nextPageNumber = section->currentPage;
    }
    section.reset();
  }
}

bool EpubReaderActivity::pageTurn(bool isForwardTurn) {
  RenderLock lock;
  const bool succeeded = pageTurnLocked(isForwardTurn);
  lock.unlock();
  if (succeeded && isForwardTurn && isAtEndOfBook() && pluginevents::anyEndOfBookReplacer()) {
    handleEndOfBookReached();
    return false;
  }
  return succeeded;
}

bool EpubReaderActivity::pageTurnLocked(bool isForwardTurn) {
  if (!section) return false;
  // A "Bluetooth failed" note has been read: the page this turn paints shows the title again.
  bleturner::acknowledgeLinkNote();
  clearDeferredReposition();
  if (isForwardTurn) {
    if (section->currentPage < section->pageCount - 1 || section->isBuilding()) {
      section->currentPage++;
      pendingTurnDirection = 1;
      lastPageTurnTime = millis();
      return true;
    } else if (currentSpineIndex + 1 < epub->getSpineItemsCount()) {
      nextPageNumber = 0;
      currentSpineIndex++;
      section.reset();
      pendingTurnDirection = 1;
      lastPageTurnTime = millis();
      return true;
    } else {
      currentSpineIndex = epub->getSpineItemsCount();
      lastPageTurnTime = millis();
      // Plugin handoff runs after the caller releases the render lock.
      return true;
    }
  } else {
    bookFinished = false;  // paging back resumes reading
    if (section->currentPage > 0) {
      section->currentPage--;
      pendingTurnDirection = -1;
      lastPageTurnTime = millis();
      return true;
    } else if (currentSpineIndex > 0) {
      nextPageNumber = 0;
      pendingPageJump = std::numeric_limits<uint16_t>::max();
      currentSpineIndex--;
      section.reset();
      pendingTurnDirection = -1;
      lastPageTurnTime = millis();
      return true;
    }
  }
  return false;
}

bool EpubReaderActivity::skipPages(int amount) {
  if (!section) return false;
  bleturner::acknowledgeLinkNote();
  if (amount > 0) {
    RenderLock lock;
    nextPageNumber = 0;
    currentSpineIndex++;
    section.reset();
    return true;
  } else {
    bookFinished = false;  // skipping back resumes reading
    if (section->currentPage > 0) {
      section->currentPage = 0;
      return true;
    } else if (currentSpineIndex > 0) {
      RenderLock lock;
      nextPageNumber = 0;
      currentSpineIndex--;
      section.reset();
      return true;
    }
  }
  return false;
}

// Failed protected open: show the standard option dialog (wrapped message)
// instead of silently falling back to the previous screen. Exact error
// strings are set by openProtectedBook (ContentProtection.cpp).
bool EpubReaderActivity::handleLoadFailure() {
  if (loadProtectionError == "no content key for this book") {
    freeink::content::LcpLicense parsed;
    if (lcpunlock::embeddedLicense(bookPath, pendingLcpJson, parsed)) {
      pendingLcpProvider = std::move(parsed.provider);
      pendingLcpHint = std::move(parsed.hint);
      startLcpOpen();
      return true;
    }
  }
  if (loadProtectionError.empty()) return false;
  const std::string& perr = loadProtectionError;
  StrId msg = StrId::STR_DRM_PROTECTED_FILE;
  bool offerSync = false;
  if (perr == "access expired") {
    msg = StrId::STR_LOAN_EXPIRED;
  } else if (perr == "loan date unverified") {
    msg = StrId::STR_LOAN_TIME_UNVERIFIED;
    offerSync = true;
  }
  const char* options[2] = {I18N.get(offerSync ? StrId::STR_CLOCK_SYNC_NOW : StrId::STR_OK_BUTTON),
                            I18N.get(StrId::STR_OK_BUTTON)};
  loadFailurePopup.showMessage("", I18N.get(msg), options, offerSync ? 2 : 1, 0, [this, offerSync](const int index) {
    if (offerSync && index == 0) {
      beginLoanTimeSync();
      return;
    }
    finish();
  });
  requestUpdate();
  return true;  // stay alive; the popup's Back dismiss lands in loop()'s !epub finish
}

void EpubReaderActivity::showLcpOpenFailure(const StrId message) {
  const char* options[1] = {tr(STR_OK_BUTTON)};
  loadFailurePopup.showMessage("", I18N.get(message), options, 1, 0, [this](int) { finish(); });
  requestUpdate();
}

void EpubReaderActivity::startLcpOpen() {
  if (WiFi.status() != WL_CONNECTED) {
    auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput);
    if (!wifi) {
      showLcpOpenFailure(StrId::STR_MEMORY_ERROR);
      return;
    }
    startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
      if (result.isCancelled || WiFi.status() != WL_CONNECTED) {
        finish();
        return;
      }
      startLcpOpen();
    });
    return;
  }

  if (!pendingLcpProvider.empty()) {
    const std::string saved = LCP_PASSPHRASES.get(pendingLcpProvider);
    if (!saved.empty()) {
      switch (lcpunlock::unlock(bookPath, pendingLcpJson, saved)) {
        case lcpunlock::Result::Ok:
          loadProtectionError.clear();
          pendingLcpJson.clear();
          if (!loadBook()) {
            if (!handleLoadFailure()) finish();
          } else {
            requestUpdate();
          }
          return;
        case lcpunlock::Result::WrongPassphrase:
          break;  // A changed library passphrase needs user input.
        case lcpunlock::Result::NotEnrollable:
          showLcpOpenFailure(StrId::STR_LCP_OFFICIAL_BUILD);
          return;
        case lcpunlock::Result::Unsupported:
          showLcpOpenFailure(StrId::STR_LCP_UNSUPPORTED);
          return;
        case lcpunlock::Result::Failed:
          showLcpOpenFailure(StrId::STR_DOWNLOAD_FAILED);
          return;
      }
    }
  }
  promptLcpOpen(false);
}

void EpubReaderActivity::promptLcpOpen(const bool retry) {
  const char* title = retry                     ? tr(STR_LCP_WRONG_PASSPHRASE)
                      : !pendingLcpHint.empty() ? pendingLcpHint.c_str()
                                                : tr(STR_LCP_PASSPHRASE);
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, title);
  if (!keyboard) {
    showLcpOpenFailure(StrId::STR_MEMORY_ERROR);
    return;
  }
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    if (result.isCancelled) {
      finish();  // The protected EPUB remains on SD for another attempt.
      return;
    }
    const auto hash = lcpunlock::userKey(std::get<KeyboardResult>(result.data).text);
    completeLcpOpen(hash);
  });
}

void EpubReaderActivity::completeLcpOpen(const std::string& userKeyHash) {
  GUI.drawPopup(renderer, tr(STR_LOADING));
  switch (lcpunlock::unlock(bookPath, pendingLcpJson, userKeyHash)) {
    case lcpunlock::Result::Ok:
      if (!pendingLcpProvider.empty()) LCP_PASSPHRASES.put(pendingLcpProvider, userKeyHash);
      pendingLcpJson.clear();
      pendingLcpProvider.clear();
      pendingLcpHint.clear();
      loadProtectionError.clear();
      if (!loadBook()) {
        if (!handleLoadFailure()) finish();
      } else {
        requestUpdate();
      }
      return;
    case lcpunlock::Result::WrongPassphrase:
      promptLcpOpen(true);
      return;
    case lcpunlock::Result::NotEnrollable:
      showLcpOpenFailure(StrId::STR_LCP_OFFICIAL_BUILD);
      return;
    case lcpunlock::Result::Unsupported:
      showLcpOpenFailure(StrId::STR_LCP_UNSUPPORTED);
      return;
    case lcpunlock::Result::Failed:
      showLcpOpenFailure(StrId::STR_DOWNLOAD_FAILED);
      return;
  }
}

void EpubReaderActivity::beginLoanTimeSync() {
  auto wifi = makeUniqueNoThrow<WifiSelectionActivity>(renderer, mappedInput);
  if (!wifi) {
    LOG_ERR("ERS", "OOM: Wi-Fi selection for loan time sync");
    finish();
    return;
  }
  startActivityForResult(std::move(wifi), [this](const ActivityResult& result) {
    if (result.isCancelled || WiFi.status() != WL_CONNECTED) {
      finish();
      return;
    }
    GUI.drawPopup(renderer, tr(STR_SYNCING_TIME));
    const bool synced = trustedtime::syncNow(5000);
    WiFi.disconnect(false);
    delay(30);
    if (!synced) {
      // Reopening would hit the same unverified-time refusal: offer a retry.
      const char* options[2] = {I18N.get(StrId::STR_RETRY), I18N.get(StrId::STR_OK_BUTTON)};
      loadFailurePopup.showMessage("", I18N.get(StrId::STR_CLOCK_SYNC_FAIL), options, 2, 0, [this](const int index) {
        if (index == 0) {
          beginLoanTimeSync();
          return;
        }
        finish();
      });
      requestUpdate();
      return;
    }
    APP_STATE.openEpubPath = bookPath;
    APP_STATE.saveToFile();
    // Reboot straight back into this book with a clean heap (no-op on touch
    // boards, which fall through to the in-place relaunch below).
    silentRestartToReader();
    activityManager.goToReader(bookPath);
  });
}

void EpubReaderActivity::render(RenderLock&& lock) {
  if (loadFailurePopup.isActive()) {
    renderer.clearScreen();
    loadFailurePopup.processRender(renderer, mappedInput);
    return;
  }
#if CROSSPOINT_TTS
  readAloudStepShown = readaloud::Step::None;  // this paint covers it
  if (readAloudPopup.isActive()) {
    renderer.clearScreen();
    readAloudPopup.processRender(renderer, mappedInput);
    return;
  }
  // Only the sentence highlight moved: paint the same page again with a fast refresh. The reading
  // time of the page keeps running, so the session's render-complete step is skipped.
  if (highlightOnlyPending.exchange(false) && canPaintHighlightOnly()) {
    highlightOnlyPaint = true;
    [[maybe_unused]] const unsigned long paintStartMs = millis();
    renderBook();
    LOG_DBG("ERS", "Highlight paint %lu ms", millis() - paintStartMs);
    highlightOnlyPaint = false;
    return;
  }
#endif
  ReaderActivity::render(std::move(lock));
}

bool EpubReaderActivity::remoteShortcut(const bool readerMenu) {
  if (!section) return false;
  automaticPageTurnActive = false;
  if (!readerMenu) {
    startClipSelection();
  } else if (usesToolbarMenu()) {
    openOverlay(Overlay::Toolbar);
  } else {
    openReaderMenu();
  }
  return true;
}

bool EpubReaderActivity::isAtEndOfBook() const { return epub && currentSpineIndex >= epub->getSpineItemsCount(); }

void EpubReaderActivity::onReturnFromEndOfBook() {
  if (epub && epub->getSpineItemsCount() > 0) {
    currentSpineIndex = epub->getSpineItemsCount() - 1;
    nextPageNumber = 0;
    pendingPageJump = std::numeric_limits<uint16_t>::max();
  }
}

void EpubReaderActivity::onEndOfBookReplaced() {
  // The plugin takes over the end screen and onReturnFromEndOfBook() steps back
  // off the end, so the atEndOfBook-driven finished handling (see update loop)
  // would otherwise never run. Latch "finished" and commit the handling now, in
  // case the reader is suspended/destroyed behind the app before the loop runs;
  // the latch then keeps the loop from undoing it.
  bookFinished = true;
  if (!epub) return;
  if (!lastObservedAtEnd && !saveProgress(epub->getSpineItemsCount(), 0, 0)) {
    LOG_ERR("ERS", "Failed to save replaced end-of-book progress");
  }
  if (SETTINGS.removeReadBooksFromRecents && !recentsEntryRemoved) {
    recentsEntryRemoved = RECENT_BOOKS.removeByPath(epub->getPath());
  }
  pendingReadFolderMove = SETTINGS.moveFinishedToReadFolder && !isInReadFolder(epub->getPath());
}

// A started build runs to the end of the chapter, one bounded step per idle loop frame, so the
// parser and its page LUT are freed soon (and a radio stopped for the build comes back with no
// parser alive). Not while the radio holds the heap, and not in a spine whose background build
// failed.
bool EpubReaderActivity::backgroundBuildWanted() const {
  return section && section->isBuilding() && !bleturner::holdsHeap() && currentSpineIndex != backgroundBuildFailedSpine;
}

bool EpubReaderActivity::skipLoopDelay() {
  // The main loop holds the render lock while querying this hint. It keeps yielding while a button
  // is down: a press that starts inside a long build step gets its second debounce sample ~5 ms
  // after the step instead of after a 10 ms sleep.
  return overlay == Overlay::None && !buildHeapPaused && backgroundBuildWanted();
}

void EpubReaderActivity::renderBook() {
  currentPageLinks.clear();
  if (!epub) return;
  // A radio start in flight takes ~50 KB while the stack comes up: the page waits for it rather than
  // take the heap beside it (X3: abort() in a page restore at free 22,676 B). About 20 ms, once a visit.
  bleturner::settleStart();
  // Runs under the render task's RenderLock; catches every requestUpdate()
  // exit from the overlay while its deferred chrome refresh is still pending.
  settleOverlayRefresh();

  // The old page snapshot must not compete with chapter builds for heap.
  // An open overlay gets a fresh snapshot after the new page is rendered.
  discardOverlayPage();

  const auto showPendingSyncSaveError = [this]() {
    if (!pendingSyncSaveError) return;
    pendingSyncSaveError = false;
    GUI.drawPopup(renderer, tr(STR_SAVE_PROGRESS_FAILED));
  };

  const auto showBuildError = [this](const char* message = nullptr) {
    renderer.clearScreen();
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    GUI.drawPopup(renderer, message ? message : tr(STR_INDEX_FAILED));
    automaticPageTurnActive = false;
  };

  if (currentSpineIndex < 0) currentSpineIndex = 0;
  if (currentSpineIndex > epub->getSpineItemsCount()) currentSpineIndex = epub->getSpineItemsCount();

  if (currentSpineIndex == epub->getSpineItemsCount()) {
    return;
  }

  int orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft;
  renderer.getOrientedViewableTRBL(&orientedMarginTop, &orientedMarginRight, &orientedMarginBottom,
                                   &orientedMarginLeft);
  orientedMarginTop += SETTINGS.screenMargin;
  orientedMarginLeft += SETTINGS.screenMargin;
  orientedMarginRight += SETTINGS.screenMargin;

  const auto barConfig = activeStatusBar();
  ensureStatusMarks(barConfig);
  orientedMarginTop += BaseTheme::readerStatusBarHeight(renderer, barConfig, reader_status_bar::Edge::Top, true);
  orientedMarginBottom += SETTINGS.screenMargin +
                          BaseTheme::readerStatusBarHeight(renderer, barConfig, reader_status_bar::Edge::Bottom, true);

  const uint16_t viewportWidth = renderer.getScreenWidth() - orientedMarginLeft - orientedMarginRight;
  const uint16_t viewportHeight = renderer.getScreenHeight() - orientedMarginTop - orientedMarginBottom;
  // A status-bar change (including stopping auto-turn) can change pagination.
  const bool viewportChanged = buildViewportWidth > 0 && buildViewportHeight > 0 &&
                               (buildViewportWidth != viewportWidth || buildViewportHeight != viewportHeight);
  if (section && viewportChanged) {
    rememberCurrentContentOffset();
    cachedSpineIndex = currentSpineIndex;
    cachedChapterTotalPageCount = section->pageCount;
    nextPageNumber = section->currentPage;
    section.reset();
  }
  // Preserve the old layout's text anchor even if the new layout has a cached section.
  if (viewportChanged && currentSpineIndex == cachedSpineIndex && cachedVisibleTextOffset && !pendingOffsetJump &&
      !pendingPageJump && pendingAnchor.empty() && !pendingPercentJump) {
    pendingOffsetJump = cachedVisibleTextOffset;
  }
  buildViewportWidth = viewportWidth;
  buildViewportHeight = viewportHeight;

  const ReaderRenderSpec renderSpec = SETTINGS.readerRenderSpec(viewportWidth, viewportHeight);

  if (!section) {
    statusParagraphSpine = -1;
    idlePrewarmOffset = 0;
    // A prerendered page belongs to the chapter layout that is being replaced.
    pagePrerender.valid = false;
    const auto filepath = epub->getSpineItem(currentSpineIndex).href;
    LOG_DBG("ERS", "Loading file: %s, index: %d", filepath.c_str(), currentSpineIndex);
    section = std::unique_ptr<Section>(new Section(epub, currentSpineIndex, renderer));
    partialRebuildStartFailed = false;

    const bool cacheLoaded = section->loadSectionFile(renderSpec);
    if (cacheLoaded) {
      cachedChapterTotalPageCount = 0;
      cachedVisibleTextOffset.reset();
    }
    const bool cacheComplete = cacheLoaded && !section->isPartial();
    const bool explicitOffsetJump = pendingOffsetJump.has_value();
    const std::optional<uint32_t> offsetJump =
        explicitOffsetJump ? pendingOffsetJump
        : (pendingPageJump.has_value() || !pendingAnchor.empty() || currentSpineIndex != cachedSpineIndex)
            ? std::nullopt
            : cachedVisibleTextOffset;
    if (!cacheComplete) {
      if (section->isPartial()) {
        LOG_DBG("ERS", "Partial cache found (%d pages), resuming build...", section->pageCount);
      } else {
        LOG_DBG("ERS", "Cache not found, building...");
      }

      const bool needsFullBuild = pendingPercentJump;
      if (needsFullBuild) {
        GUI.drawPopup(renderer, tr(STR_INDEXING));
        pagesUntilFullRefresh = 1;
        const auto popupFn = [this]() {
          if (renderer.hasFrameBuffer()) GUI.drawPopup(renderer, tr(STR_INDEXING));
        };
        if (!makeRoomForChapterBuild()) {
          section.reset();
          showBuildError(tr(STR_BT_BUILD_REFUSED));
          return;
        }
        GfxRenderer::FrameBufferLoan loan(renderer);
        if (!section->createSectionFile(renderSpec, popupFn)) {
          LOG_ERR("ERS", "Failed to persist page data to SD");
          section.reset();
          loan.end();
          showBuildError();
          return;
        }
        loan.end();
      } else {
        const int target = pendingPageJump.has_value() ? *pendingPageJump : (nextPageNumber < 0 ? 0 : nextPageNumber);
        const bool anchorJump = !pendingAnchor.empty();

        if (section->isPartial() &&
            (anchorJump ? section->getPageForAnchor(pendingAnchor).has_value()
                        : target + PARTIAL_REBUILD_START_MARGIN < static_cast<int>(section->pageCount))) {
          LOG_DBG("ERS", "Partial covers target %d of %d; deferring extension build", target, section->pageCount);
        } else {
          const size_t spineBytes =
              epub->getCumulativeSpineItemSize(currentSpineIndex) -
              (currentSpineIndex > 0 ? epub->getCumulativeSpineItemSize(currentSpineIndex - 1) : 0);
          const bool willInflate = !section->hasHtmlCache();
          bool showPopup;
          if (anchorJump) {
            showPopup = !section->findAnchor(pendingAnchor).has_value() && spineBytes > BUILD_POPUP_BYTE_THRESHOLD;
          } else {
            const bool targetAvailable = target < static_cast<int>(section->pageCount);
            showPopup = !targetAvailable && ((spineBytes > BUILD_POPUP_BYTE_THRESHOLD && willInflate) ||
                                             target > BUILD_POPUP_PAGE_THRESHOLD);
          }
          if (showPopup) {
            GUI.drawPopup(renderer, tr(STR_INDEXING));
            pagesUntilFullRefresh = 1;
          }
          buildPopupPending = !showPopup;
          // Section (re)builds are the heap-hungriest path (per-word
          // allocations for the whole section). Under TTF heap pressure, shed
          // every rebuildable font cache first — dropped glyphs re-fault on
          // demand after the build. Skipped for cpfont/builtin reading: the
          // release drops the persistent advance table and mini tables, which
          // would force SD metric re-reads on every fresh chapter for no gain.
          if (renderer.getTtfFonts().count(renderSpec.fontId) != 0) {
            if (auto* fcm = renderer.getFontCacheManager()) {
              fcm->releaseSdFontCaches();
            }
          }
          if (!makeRoomForChapterBuild()) {
            section.reset();
            buildPopupPending = false;
            showBuildError(tr(STR_BT_BUILD_REFUSED));
            return;
          }
          LOG_DBG("ERS", "Heap before section build: %u (max block %u)", (unsigned)ESP.getFreeHeap(),
                  (unsigned)ESP.getMaxAllocHeap());
          const unsigned long buildStartMs = millis();
          bool started;
          {
            GfxRenderer::FrameBufferLoan loan(renderer);
            started = section->startBuild(renderSpec, [this] { showBuildPopup(renderer, pagesUntilFullRefresh); });
          }
          if (!started) {
            LOG_ERR("ERS", "Failed to start section build");
            section.reset();
            buildPopupPending = false;
            showBuildError();
            return;
          }
          while (!section->isBuildComplete() &&
                 (anchorJump               ? !section->findAnchorDuringBuild(pendingAnchor)
                  : offsetJump.has_value() ? !section->buildReachedVisibleTextOffset(*offsetJump)
                                           : static_cast<int>(section->pageCount) <= target)) {
            if (buildPopupPending && millis() - buildStartMs >= BUILD_POPUP_DEADLINE_MS) {
              showBuildPopup(renderer, pagesUntilFullRefresh);
            }
            // The render lock is held for the whole build, so the main loop
            // cannot power the EEGO A4 panel down; left powered it fuzzes.
            if (BoardConfig::isEegoA4()) display.controllerIdle();
            if (!section->buildSomeMore(BUILD_PAGES_PER_CHUNK)) {
              LOG_ERR("ERS", "Failed during incremental section build");
              section.reset();
              buildPopupPending = false;
              showBuildError();
              return;
            }
          }
          buildPopupPending = false;
        }
      }
    } else {
      LOG_DBG("ERS", "Cache found, skipping build...");
    }

    if (pendingPageJump.has_value()) {
      section->currentPage = *pendingPageJump;
      pendingPageJump.reset();
    } else {
      section->currentPage = nextPageNumber;
      if (section->currentPage < 0) section->currentPage = 0;
    }

    if (offsetJump.has_value()) {
      if (const auto offsetPage = section->getPageForVisibleTextOffset(*offsetJump)) {
        section->currentPage = *offsetPage;
        clearDeferredReposition();
      }
    }
    if (explicitOffsetJump) {
      clearDeferredReposition();
    }
    pendingOffsetJump.reset();

    if (!pendingAnchor.empty()) {
      auto page = section->findAnchor(pendingAnchor);
      if (!page) page = section->findUnindexedAnchor(pendingAnchor);
      if (page) {
        section->currentPage = *page;
        LOG_DBG("ERS", "Resolved anchor '%s' to page %d", pendingAnchor.c_str(), *page);
      }
      pendingAnchor.clear();
    }

    if (pendingPercentJump && section->pageCount > 0) {
      int newPage = static_cast<int>(pendingSpineProgress * static_cast<float>(section->pageCount));
      if (newPage >= section->pageCount) newPage = section->pageCount - 1;
      section->currentPage = newPage;
      pendingPercentJump = false;
    }
  }

  // The two loops below build on until the page to show exists.
  if ((section->isPartial() || section->isBuilding()) && section->currentPage >= static_cast<int>(section->pageCount) &&
      !makeRoomForChapterBuild()) {
    section.reset();
    showBuildError(tr(STR_BT_BUILD_REFUSED));
    return;
  }
  if (section->isPartial() && section->currentPage >= static_cast<int>(section->pageCount)) {
    GUI.drawPopup(renderer, tr(STR_INDEXING));
    pagesUntilFullRefresh = 1;
  }
  while (section->isPartial() && section->currentPage >= static_cast<int>(section->pageCount)) {
    if (!section->isBuilding() && !section->startBuild(renderSpec)) {
      LOG_ERR("ERS", "Failed to start partial extension build");
      section.reset();
      showBuildError();
      return;
    }
    while (!section->isBuildComplete() && section->currentPage >= static_cast<int>(section->pageCount)) {
      if (!section->buildSomeMore(BUILD_PAGES_PER_CHUNK)) {
        LOG_ERR("ERS", "Failed during incremental section build");
        section.reset();
        showBuildError();
        return;
      }
    }
  }
  if (section->isBuilding()) {
    while (!section->isBuildComplete() && section->currentPage >= static_cast<int>(section->pageCount)) {
      if (!section->buildSomeMore(BUILD_PAGES_PER_CHUNK)) {
        LOG_ERR("ERS", "Failed during incremental section build");
        section.reset();
        showBuildError();
        return;
      }
    }
  }

  if (!section->isBuilding() && section->pageCount > 0 &&
      section->currentPage >= static_cast<int>(section->pageCount)) {
    section->currentPage = section->pageCount - 1;
  }

  applyDeferredReposition();

  renderer.clearScreen();

  if (section->pageCount == 0) {
    LOG_DBG("ERS", "No pages to render");
    renderer.drawCenteredText(UI_12_FONT_ID, 300, tr(STR_EMPTY_CHAPTER), true, EpdFontFamily::BOLD);
    renderStatusBar();
    renderer.displayBuffer();
    pageBufferStale = false;
    automaticPageTurnActive = false;
    showPendingSyncSaveError();
    return;
  }

  if (section->currentPage < 0 || section->currentPage >= section->pageCount) {
    LOG_DBG("ERS", "Page out of bounds: %d (max %d)", section->currentPage, section->pageCount);
    renderer.drawCenteredText(UI_12_FONT_ID, 300, tr(STR_OUT_OF_BOUNDS), true, EpdFontFamily::BOLD);
    renderStatusBar();
    renderer.displayBuffer();
    automaticPageTurnActive = false;
    showPendingSyncSaveError();
    return;
  }

  updateBookmarkFlag();

  {
    auto p = section->loadPage(section->currentPage);
    if (!p) {
      LOG_ERR("ERS", "Failed to load page from SD - clearing section cache");
      automaticPageTurnActive = false;
      const bool giveUp = ++pageLoadRetryCount > MAX_PAGE_LOAD_RETRIES;
      section->abandonBuild();
      section->clearCache();
      section.reset();
      if (giveUp) {
        LOG_ERR("ERS", "Page load retry limit reached, aborting");
        pageLoadRetryCount = 0;
        renderer.clearScreen();
        renderer.drawCenteredText(UI_12_FONT_ID, 300, tr(STR_PAGE_LOAD_ERROR), true, EpdFontFamily::BOLD);
        renderer.displayBuffer();
        showPendingSyncSaveError();
        return;
      }
      requestUpdate();
      showPendingSyncSaveError();
      return;
    }
    pageLoadRetryCount = 0;

    currentPageVisibleOffset = p->visibleTextOffset;
    currentPageFootnotes = std::move(p->footnotes);
    currentPageLinks = std::move(p->links);
    currentPageLinkMarginLeft = orientedMarginLeft;
    currentPageLinkMarginTop = orientedMarginTop;

    const auto start = millis();
#if CROSSPOINT_TTS
    if (!highlightOnlyPaint) {
      lastFullPaint.spine = currentSpineIndex;
      lastFullPaint.page = section->currentPage;
      lastFullPaint.layout = readerRenderSpecSignature(renderSpec);
      lastFullPaint.paragraphIndent = renderSpec.paragraphIndentSpaces;
      lastFullPaint.inverted = SETTINGS.screenInverted != 0;
      lastFullPaint.hasImages = p->hasImages();
    }
#endif
    renderContents(std::move(p), orientedMarginTop, orientedMarginRight, orientedMarginBottom, orientedMarginLeft);
    LOG_DBG("ERS", "Rendered page in %dms", millis() - start);
    lastRenderCompleteMs = millis();
    markPageRendered();
  }

  const int estimatedTotalPages = section->estimatedTotalPages();
  if (currentSpineIndex != lastObservedSpineIndex || section->currentPage != lastObservedPage ||
      estimatedTotalPages != lastObservedPageCount || onLastPageOfBook() != lastObservedAtEnd) {
    saveProgress(currentSpineIndex, section->currentPage, estimatedTotalPages, false);
  }

  showPendingSyncSaveError();

  if (pendingScreenshot) {
    pendingScreenshot = false;
    ScreenshotUtil::takeScreenshot(renderer);
  }

  if (showBookmarkMessage) {
    GUI.drawPopup(renderer, bookmarkRemoved ? tr(STR_BOOKMARK_REMOVED) : tr(STR_BOOKMARK_ADDED));
  }

  if (showDictionaryMessage) {
    GUI.drawPopup(renderer, tr(STR_DICT_NO_DICT_SET));
  }

  // Glyphs of a damaged .cpfont draw as blanks; say why, once per loaded font.
  if (SdCardFont::takeCorruptGlyphNotice()) {
    showFontDamagedMessage = true;
    fontDamagedMessageTime = millis();
  }
  if (showFontDamagedMessage) {
    GUI.drawPopup(renderer, tr(STR_FONT_DAMAGED));
  }

  if (showClippingMessage) {
    GUI.drawPopup(renderer, I18N.get(clippingMessage));
  }

  pageBufferStale = false;  // the page is back in the framebuffer

  // Toolbar menu: overlay the toolbar / panel on top of the freshly rendered page.
  if (overlay != Overlay::None && usesToolbarMenu()) {
    // The page just re-rendered under the overlay: refresh the snapshot that
    // backs panel->toolbar restores (any previous copy is stale).
    overlayPageStored = renderer.storeBwBuffer();
    ++overlayPaintsAfterRender;
    renderOverlay();
    // An open option picker rides on top of the freshly drawn panel.
    if (overlayPopup.isActive()) overlayPopup.render(renderer);
    // FAST, same as openOverlay: HALF's inverting pass flashes the sheet
    // (white, in night mode) on every repaint under an open panel. Any AA
    // residue a FAST differential leaves under the chrome has not shown in
    // practice; restore a HALF cleanup here if text ever visibly ghosts
    // through the sheet (see #2190 for the mechanism).
    pushOverlayRefresh();
  }
}

void EpubReaderActivity::onEndOfBookRendered() {
  automaticPageTurnActive = false;
  // Home reads this position as a finished book (100%).
  if (epub && !lastObservedAtEnd && !saveProgress(currentSpineIndex, 0, 0)) {
    LOG_ERR("ERS", "Failed to save end-of-book progress");
  }
  if (pendingSyncSaveError) {
    pendingSyncSaveError = false;
    GUI.drawPopup(renderer, tr(STR_SAVE_PROGRESS_FAILED));
  }
}

bool EpubReaderActivity::applyDeferredReposition() {
  if ((!cachedVisibleTextOffset.has_value() && cachedChapterTotalPageCount == 0) || !section || section->isBuilding()) {
    return false;
  }
  bool changed = false;
  if (currentSpineIndex == cachedSpineIndex) {
    int newPage = section->currentPage;
    bool mappedOffset = false;
    if (cachedVisibleTextOffset.has_value()) {
      if (const auto offsetPage = section->getPageForVisibleTextOffset(*cachedVisibleTextOffset)) {
        newPage = *offsetPage;
        mappedOffset = true;
      }
    }
    if (!mappedOffset && cachedChapterTotalPageCount > 0 && section->pageCount != cachedChapterTotalPageCount) {
      const float progress = static_cast<float>(section->currentPage) / static_cast<float>(cachedChapterTotalPageCount);
      newPage = static_cast<int>(progress * static_cast<float>(section->pageCount));
    }
    if (newPage < 0) newPage = 0;
    if (section->pageCount > 0 && newPage >= static_cast<int>(section->pageCount)) {
      newPage = section->pageCount - 1;
    }
    if (newPage != section->currentPage) {
      section->currentPage = newPage;
      changed = true;
    }
  }
  clearDeferredReposition();
  return changed;
}

void EpubReaderActivity::clearDeferredReposition() {
  cachedChapterTotalPageCount = 0;
  cachedVisibleTextOffset.reset();
}

bool EpubReaderActivity::saveProgress(int spineIndex, int currentPage, int pageCount, bool force) {
  if (!epub) return false;
  if (!progressCheckpoint.hasSavedRecord() && spineIndex == fallbackSpineIndex && currentPage == 0 &&
      Storage.exists((epub->getCachePath() + "/progress.bin").c_str())) {
    progressCheckpoint.seed({});
    LOG_ERR("ERS", "Saved position could not be read; keeping it");
    return true;
  }
  const bool atEnd = spineIndex >= epub->getSpineItemsCount() ||
      (spineIndex == currentSpineIndex && section && currentPage == section->currentPage && onLastPageOfBook());
  const bool endChanged = atEnd != lastObservedAtEnd;
  std::optional<uint32_t> offset;
  if (section && spineIndex == currentSpineIndex && currentPage >= 0 && currentPage < section->pageCount) {
    offset = (currentPage == section->currentPage && currentPageVisibleOffset.has_value())
                 ? currentPageVisibleOffset
                 : section->getVisibleTextOffsetForPage(static_cast<uint16_t>(currentPage));
  }
  // Preserve the coalesced/atomic Razor-Crest checkpoint path. A confirmed
  // book end is recorded using upstream's spine-count sentinel, not a page estimate.
  const auto record = atEnd
      ? EpubReaderUtils::progressRecord(epub->getSpineItemsCount(), 0, 0)
      : EpubReaderUtils::progressRecord(spineIndex, currentPage, pageCount, offset);
  if (!record.valid()) return false;
  const bool urgent = endChanged ||
      (lastObservedSpineIndex >= 0 && (spineIndex != lastObservedSpineIndex || currentPage > lastObservedPage + 1 ||
                                      currentPage < lastObservedPage - 1));
  observeProgress(record, urgent);
  lastObservedSpineIndex = spineIndex;
  lastObservedPage = currentPage;
  lastObservedPageCount = pageCount;
  lastObservedAtEnd = atEnd;
  const bool saved = flushProgressCheckpoint(force);
  if (progressCheckpoint.hasSavedRecord()) fallbackSpineIndex = -1;
  return saved;
}

void EpubReaderActivity::rememberCurrentContentOffset() {
  cachedVisibleTextOffset.reset();
  if (section && section->currentPage >= 0 && section->currentPage < section->pageCount) {
    cachedVisibleTextOffset = section->getVisibleTextOffsetForPage(static_cast<uint16_t>(section->currentPage));
  }
}

void EpubReaderActivity::renderContents(std::unique_ptr<Page> page, const int orientedMarginTop,
                                        const int orientedMarginRight, const int orientedMarginBottom,
                                        const int orientedMarginLeft) {
  const ReaderUtils::ReaderRefreshScope readerRefresh;
  const auto t0 = millis();
  const int fontId = SETTINGS.getReaderFontId();
  bool nativeGuides = false;
  // Draw guides into the existing page/gray-plane targets before text and images.
  // Strip bounds are physical framebuffer Y; the renderer uses logical XY.
  const auto drawPaperGuides = [&](const int stripY0, const int stripY1) {
    const int mode = SETTINGS.paperGuidesMode;
    if (mode != 1 && mode != 2) return;

    const int inset = std::min<int>(SETTINGS.paperGuidesInset, 20);
    const int originX = orientedMarginLeft + inset;
    const int originY = orientedMarginTop + (mode == 2 ? inset : 0);
    const int limitX = renderer.getScreenWidth() - orientedMarginRight - inset;
    const int limitY = renderer.getScreenHeight() - orientedMarginBottom - (mode == 2 ? inset : 0);
    int x0 = originX;
    int x1 = limitX;
    int y0 = originY;
    int y1 = limitY;
    const int displayHeight = renderer.getDisplayHeight();
    switch (renderer.getOrientation()) {
      case GfxRenderer::Portrait:
        x0 = std::max(x0, displayHeight - stripY1);
        x1 = std::min(x1, displayHeight - stripY0);
        break;
      case GfxRenderer::PortraitInverted:
        x0 = std::max(x0, stripY0);
        x1 = std::min(x1, stripY1);
        break;
      case GfxRenderer::LandscapeClockwise:
        y0 = std::max(y0, displayHeight - stripY1);
        y1 = std::min(y1, displayHeight - stripY0);
        break;
      case GfxRenderer::LandscapeCounterClockwise:
        y0 = std::max(y0, stripY0);
        y1 = std::min(y1, stripY1);
        break;
    }
    if (x1 <= x0 || y1 <= y0) return;

    const int darkness = std::min<int>(SETTINGS.paperGuidesDarkness, 3);
    const auto ink = [&](const int x, const int y, const int w, const int h) {
      if (w <= 0 || h <= 0) return;
      if (nativeGuides) {
        if (renderer.getRenderMode() == GfxRenderer::BW) {
          // Overlay masks require the complete ink area in the base frame.
          renderer.fillRect(x, y, w, h, true);
        } else {
          // The reader's four-level path has two intermediate shades. At 50%,
          // prefer the lighter shade so rules do not compete with text.
          const uint8_t level = darkness == 2 ? 1 : 2;
          const auto pixel = grayPlanePixel(level, renderer.getRenderMode() == GfxRenderer::GRAYSCALE_MSB,
                                           renderer.grayPlanesAreAbsolute());
          if (pixel.write) renderer.fillRect(x, y, w, h, pixel.black);
        }
        return;
      }
      if (darkness == 1 || darkness == 3) {
        renderer.fillRectDither(x, y, w, h, darkness == 1 ? Color::DarkGray : Color::Black);
        return;
      }
      for (int yy = y; yy < y + h; ++yy) {
        for (int xx = x; xx < x + w; ++xx) {
          if ((darkness == 0) == (((xx + yy) & 3) == 0)) renderer.drawPixel(xx, yy, true);
        }
      }
    };

    const bool dotted = SETTINGS.paperGuidesDotted != 0;
    const int thickness = std::clamp<int>(SETTINGS.paperGuidesThickness, 1, 4);
    const int dash = std::clamp<int>(SETTINGS.paperGuidesDashLength, 1, 16);
    const int period = dash + std::clamp<int>(SETTINGS.paperGuidesGap, 1, 16);
    const auto horizontal = [&](const int y) {
      // The line can straddle an 80-row grayscale strip: paint its clipped
      // remainder in the next strip without restarting the dash pattern.
      if (y >= y1 || y + thickness <= y0) return;
      const int top = std::max(y, y0);
      const int height = std::min(y + thickness, y1) - top;
      if (!dotted) {
        ink(x0, top, x1 - x0, height);
        return;
      }
      // Anchor the dash phase at the page margin, not at each gray strip.
      for (int x = x0 - (x0 - originX) % period; x < x1; x += period) {
        const int a = std::max(x0, x);
        const int b = std::min(x1, x + dash);
        if (b > a) ink(a, top, b - a, height);
      }
    };
    const auto vertical = [&](const int x) {
      if (x >= x1 || x + thickness <= x0) return;
      const int left = std::max(x, x0);
      const int width = std::min(x + thickness, x1) - left;
      if (!dotted) {
        ink(left, y0, width, y1 - y0);
        return;
      }
      for (int y = y0 - (y0 - originY) % period; y < y1; y += period) {
        const int a = std::max(y0, y);
        const int b = std::min(y1, y + dash);
        if (b > a) ink(left, a, width, b - a);
      }
    };

    if (mode == 2) {
      const int grid = std::clamp<int>(SETTINGS.paperGuidesGridSize, 16, 32);
      for (int y = originY + grid; y < limitY; y += grid) horizontal(y);
      for (int x = originX + grid; x < limitX; x += grid) vertical(x);
      return;
    }

    for (const auto& element : page->elements) {
      if (element->getTag() != TAG_PageLine) continue;
      const auto& line = static_cast<const PageLine&>(*element);
      const TextBlock& block = *line.getBlock();
      if (block.getBlockStyle().alignment == CssTextAlign::Center) continue;
      const int lineFontId = TextBlock::renderFontId(renderer, block.blockFontId(fontId), fontId);
      const int rubyShift = block.getRubyShift(renderer.getFontAscenderSize(lineFontId));
      const int lineHeight = renderer.getLineHeight(lineFontId, SETTINGS.getReaderLineCompression()) +
                             block.extraAscent(renderer, fontId) + rubyShift;
      const int y = orientedMarginTop + line.yPos + lineHeight + std::clamp<int>(SETTINGS.paperGuidesOffset, 0, 10) - 5;
      horizontal(y);
    }
  };
  ImageBlock::clearRenderFailures();

#if CROSSPOINT_TTS
  // A highlight repaint is always a fast refresh and leaves the cleanup schedule alone: a count far
  // from the cleanup point makes every refresh below fast, and the guard puts the real count back.
  struct RefreshCountGuard {
    int& count;
    const int saved;
    const bool active;
    ~RefreshCountGuard() {
      if (active) count = saved;
    }
  } refreshCountGuard{pagesUntilFullRefresh, pagesUntilFullRefresh, highlightOnlyPaint};
  if (highlightOnlyPaint) {
    pagesUntilFullRefresh = INT_MAX / 2;
    readAloud.countHighlightRepaint();
  }
  // This paint draws the sentence being read, so a highlight move that waited is shown.
  highlightPaintDeferred = false;
#endif

  struct PxcSlotGuard {
    ~PxcSlotGuard() { ImageBlock::releaseRenderCache(); }
  } pxcSlotGuard;

  // A page turn may land on the page prerendered during the previous turn's
  // refresh; any other repaint drops it (see PagePrerender). A change of chapter,
  // font, margins, layout or orientation reloads the chapter, which drops it too.
  const int turnDirection = std::exchange(pendingTurnDirection, 0);
  if (turnDirection == 0) pagePrerender.valid = false;
  const bool prerenderHit =
      PRERENDER_BUILT && SETTINGS.paperGuidesMode == 0 && pagePrerender.valid && section && SETTINGS.textAntiAliasing &&
      pagePrerender.page == section->currentPage && pagePrerender.pageCount == section->pageCount &&
      pagePrerender.planeBytes == renderer.getBufferSize() && renderer.hasFrameBuffer() && !page->hasImages();
  pagePrerender.valid = false;

  auto* fcm = renderer.getFontCacheManager();
  auto scope = fcm->createPrewarmScope();
  // A prerendered page already has its glyphs drawn; only the status bar is new.
  if (!prerenderHit) EpubReaderUtils::renderPage(renderer, *page, fontId, orientedMarginLeft, orientedMarginTop);
  // Scan the status bar too: a CJK book/chapter title redirected to the SD
  // fallback font joins the page's single batch prewarm instead of triggering
  // its own SD pass after the scope ends.
  renderStatusBar();
  scope.endScanAndPrewarm();
  const auto tPrewarm = millis();
  const auto renderWeightedPage = [&](bool placeholders = false) {
    const GfxRenderer::TextWeightScope weight(renderer, SETTINGS.textWeight);
    if (placeholders)
      page->renderWithImagePlaceholders(renderer, fontId, orientedMarginLeft, orientedMarginTop);
    else
      EpubReaderUtils::renderPage(renderer, *page, fontId, orientedMarginLeft, orientedMarginTop);
  };

  // Black & White images: the page turns as plain B/W, images dither in the
  // B/W pass and text keeps its usual anti-aliasing. Night Mode does the same on
  // panels that skip the gray pass after an inverted page: an image would keep
  // only its B/W base, where both grays are black.
  const bool nightWithoutGray = display.isInverted() && !renderer.grayscaleCapabilities().supported();
  const bool imageGrayscale = SETTINGS.imageRendering != CrossPointSettings::IMAGES_DISPLAY_BW && !nightWithoutGray;
  struct DitherScope {
    GfxRenderer& renderer;
    ~DitherScope() { renderer.setDitherImagesInBw(false); }
  } ditherScope{renderer};
  renderer.setDitherImagesInBw(!imageGrayscale);
  const bool pageHasImages = imageGrayscale && page->hasImages();
  // Images keep every gray level on panels that otherwise render the text
  // overlay with fewer.
  struct FullToneScope {
    ~FullToneScope() { display.setOverlayFullTone(false); }
  } fullToneScope;
  const bool pageHasImagesNeedingDecode =
      pageHasImages && page->hasImagesNeedingDecode(renderer, orientedMarginLeft, orientedMarginTop);
#if CROSSPOINT_TTS
  if (READ_ALOUD.consumeListClean()) oweReadAloudClean();
#endif
  const bool manualRefreshPending = forcedRefreshPending;
  forcedRefreshPending = false;
  const bool cleanImageBasePending = manualRefreshPending || pagesUntilFullRefresh <= 1;
  const bool needsTextGrayscale = SETTINGS.textAntiAliasing;
  const bool absoluteImageGrayscale =
      pageHasImages && !gpio.deviceIsX3() &&
      (display.getController() == HalDisplay::Controller::UC8279 || BoardConfig::isPicco()) &&
      renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
  const auto grayscale = renderer.grayscaleCapabilities(absoluteImageGrayscale ? HalDisplay::GrayscaleMode::Absolute
                                                                               : HalDisplay::GrayscaleMode::Overlay);
  nativeGuides = (SETTINGS.paperGuidesMode == 1 || SETTINGS.paperGuidesMode == 2) &&
                 SETTINGS.paperGuidesDarkness < 3 && grayscale.supported();
  const bool needsAnyGrayscale = needsTextGrayscale || pageHasImages || nativeGuides;
  display.setOverlayFullTone(pageHasImages || nativeGuides);
  pageShownWithGrays = needsAnyGrayscale && grayscale.supported();
  const bool tiledGrayscale = needsAnyGrayscale && grayscale.stripUploads;
  // Paper Mono only (no other panel combines): defer the B/W base activation so
  // the gray planes join it in a single waveform. Displaying the base
  // separately makes the gray pass re-drive the whole text body — a visible
  // flash on every AA page. The EEGO A4 combines image pages too: its driver
  // then shows base and grays itself instead of repainting a displayed base.
  const bool combinedGrayscaleBase = tiledGrayscale && (!pageHasImages || BoardConfig::isEegoA4()) &&
                                     grayscale.base == HalDisplay::GrayscaleBase::Combined;
  const bool overlapRefresh = tiledGrayscale && grayscale.asyncBase && !pageHasImages;
  // Images cover the paper underneath, including white pixels that an overlay
  // decoder otherwise leaves untouched. No extra mask buffer is needed.
  const auto clearGuideImages = [&] {
    if (!nativeGuides) return;
    const bool clearMask = renderer.getRenderMode() != GfxRenderer::BW && !renderer.grayPlanesAreAbsolute();
    for (const auto& element : page->elements) {
      if (element->getTag() != TAG_PageImage) continue;
      const auto& image = static_cast<const PageImage&>(*element);
      renderer.fillRect(orientedMarginLeft + image.xPos, orientedMarginTop + image.yPos,
                        image.getImageBlock().getWidth(), image.getImageBlock().getHeight(), clearMask);
    }
  };
  auto renderGrayscalePass = [&](const int stripTop, const int stripBottom) {
    drawPaperGuides(stripTop, stripBottom);
    clearGuideImages();
    const GfxRenderer::GrayTextBackgroundScope guideText(renderer, nativeGuides, needsTextGrayscale);
    // A4 gray planes replace the full page, including its clipping highlights.
    if (BoardConfig::isEegoA4()) {
      drawClippingHighlights(*page, fontId, orientedMarginTop, orientedMarginLeft);
#if CROSSPOINT_TTS
      drawReadAloudHighlight(*page, fontId, orientedMarginTop, orientedMarginLeft);
#endif
    }
    if (absoluteImageGrayscale || needsTextGrayscale || nativeGuides) {
      renderWeightedPage();
    } else {
      page->renderImages(renderer, fontId, orientedMarginLeft, orientedMarginTop);
    }
    // A4 replaces the whole frame with its gray planes, including the status bar.
    if (absoluteImageGrayscale || BoardConfig::isEegoA4()) renderStatusBar();
  };

  if (pageHasImagesNeedingDecode) {
    drawPaperGuides(0, renderer.getDisplayHeight());
    clearGuideImages();
    renderWeightedPage(true);
    renderStatusBar();
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    renderer.clearScreen();
  }

  // The cached planes already carry clipping highlights. Paper guides use the regular render path.
  [[maybe_unused]] bool drewClippingHighlights = prerenderHit;
  if (prerenderHit) {
    memcpy(renderer.getFrameBuffer(), pagePrerender.bw.get(), pagePrerender.planeBytes);
  } else {
    drawPaperGuides(0, renderer.getDisplayHeight());
    clearGuideImages();
    drewClippingHighlights = drawClippingHighlights(*page, fontId, orientedMarginTop, orientedMarginLeft);
#if CROSSPOINT_TTS
    drawReadAloudHighlight(*page, fontId, orientedMarginTop, orientedMarginLeft);
#endif
    renderWeightedPage();
  }
  renderStatusBar();
  const auto tBwRender = millis();

  if (absoluteImageGrayscale) {
    const auto baseMode = cleanImageBasePending ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH;
    if (!renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute, baseMode)) {
      LOG_ERR("ERS", "Could not start absolute image page; displaying B/W");
      ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
      return;
    }
    LOG_DBG("ERS", "Image page: absolute grayscale waveform");
    pagesUntilFullRefresh = 1;
  } else if (pageHasImages && !combinedGrayscaleBase) {
    // Image pages use one base refresh before the grayscale pass. FAST leaves
    // the panel receptive to the gray waveform; pending cleanup still honors
    // the scheduled/manual HALF refresh.
    renderer.displayBuffer(cleanImageBasePending ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
    pagesUntilFullRefresh = 1;
  } else if (combinedGrayscaleBase) {
    // Stash the base without activating; displayGrayBuffer() below commits
    // base + grays as one waveform.
    ReaderUtils::displayBaseWithRefreshCycle(renderer, pagesUntilFullRefresh);
  } else if (needsAnyGrayscale) {
    if (pagesUntilFullRefresh <= 1) {
      // A cleanup refresh settles X3 correctly only when its grayscale
      // preconditioning waveform runs before the gray planes are written.
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
      renderer.preconditionGrayscale();
      pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
    } else if (overlapRefresh) {
      ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh, /*async=*/true);
    } else {
      renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
      pagesUntilFullRefresh--;
    }
  } else {
    ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
  }
  const auto tDisplay = millis();

  if (tiledGrayscale) {
    constexpr int STRIP_ROWS = 80;
    const int gh = renderer.getDisplayHeight();
    const int gwBytes = renderer.getDisplayWidthBytes();
    const size_t planeBytes = static_cast<size_t>(gwBytes) * gh;

#ifdef BOARD_HAS_PSRAM
    if (!grayPlanes || grayPlaneCapacity < planeBytes) {
      grayPlanes.reset();
      grayPlaneCapacity = 0;
      grayPlanes = HalMemory::allocatePsram(2 * planeBytes);
      if (grayPlanes) grayPlaneCapacity = planeBytes;
    }
#endif
    const int stripRows =
#ifdef BOARD_HAS_PSRAM
        grayPlanes ? gh :
#endif
                   STRIP_ROWS;

    auto renderPlaneToBuffer = [&](const bool lsbPlane, uint8_t* buf) {
      renderer.setRenderMode(lsbPlane ? GfxRenderer::GRAYSCALE_LSB : GfxRenderer::GRAYSCALE_MSB);
      for (int y = 0; y < gh; y += stripRows) {
        const int rows = (gh - y < stripRows) ? (gh - y) : stripRows;
        renderer.beginStripTarget(buf + static_cast<size_t>(y) * gwBytes, y, rows);
        renderer.clearScreen(absoluteImageGrayscale ? 0xFF : 0x00);
        renderGrayscalePass(y, y + rows);
        renderer.endStripTarget();
      }
    };

    constexpr size_t PLANE_BUF_HEADROOM = 60000;
    constexpr size_t PLANE_BUF_MAX_ALLOC_RESERVE = 16 * 1024;
    const auto planeBufFits = [planeBytes] {
      return ESP.getFreeHeap() >= planeBytes + PLANE_BUF_HEADROOM &&
             ESP.getMaxAllocHeap() >= planeBytes + PLANE_BUF_MAX_ALLOC_RESERVE;
    };
    uint8_t* lsbPlaneBuf = nullptr;
    uint8_t* msbPlaneBuf = nullptr;
#ifdef BOARD_HAS_PSRAM
    if (grayPlanes) {
      lsbPlaneBuf = grayPlanes.get();
      msbPlaneBuf = grayPlanes.get() + planeBytes;
    }
#endif
    auto internalLsb =
        (!lsbPlaneBuf && overlapRefresh && planeBufFits()) ? makeUniqueNoThrow<uint8_t[]>(planeBytes) : nullptr;
    auto internalMsb = (internalLsb && planeBufFits()) ? makeUniqueNoThrow<uint8_t[]>(planeBytes) : nullptr;
    if (internalLsb) {
      lsbPlaneBuf = internalLsb.get();
      msbPlaneBuf = internalMsb.get();
    }

    // Text pages: the waveform time is used to render the neighbouring page into the PSRAM
    // planes, which keep their contents until the next render. Whether the panel driver
    // leaves that time free is found out by displayGrayBuffer().
    const bool prerenderNext = PRERENDER_BUILT && SETTINGS.paperGuidesMode == 0 && msbPlaneBuf && !internalLsb &&
                               needsTextGrayscale && !pageHasImages &&
                               section && !page->hasImages() && planeBytes == renderer.getBufferSize();
    // The planes still hold this page from the previous turn's prerender.
    const bool planesHoldPage = prerenderHit && prerenderNext;

    if (planesHoldPage) {
      // The status bar is always drawn fresh. Only the A4's planes include it.
      if (BoardConfig::isEegoA4()) {
        for (const bool lsbPlane : {true, false}) {
          renderer.setRenderMode(lsbPlane ? GfxRenderer::GRAYSCALE_LSB : GfxRenderer::GRAYSCALE_MSB);
          renderer.beginStripTarget(lsbPlane ? lsbPlaneBuf : msbPlaneBuf, 0, gh);
          renderStatusBar();
          renderer.endStripTarget();
        }
      }
    } else if (lsbPlaneBuf) {
#ifdef BOARD_HAS_PSRAM
      // Native guides, images and A4 clipping highlights need distinct plane writes.
      if (grayPlanes && !nativeGuides && !page->hasImages() && (!drewClippingHighlights || !BoardConfig::isEegoA4())) {
        renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
        renderer.beginGrayPairTarget(lsbPlaneBuf, msbPlaneBuf, gh);
        renderer.clearScreen(absoluteImageGrayscale ? 0xFF : 0x00);
        renderGrayscalePass(0, gh);
        renderer.endStripTarget();
      } else
#endif
      {
        renderPlaneToBuffer(true, lsbPlaneBuf);
        if (msbPlaneBuf) renderPlaneToBuffer(false, msbPlaneBuf);
      }
    }
    if (lsbPlaneBuf) {
      const auto tGrayRender = millis();

      renderer.waitRefreshComplete();
      const auto tWait = millis();

      renderer.writeGrayscalePlaneStrip(true, lsbPlaneBuf, 0, gh);
      if (msbPlaneBuf) {
        renderer.writeGrayscalePlaneStrip(false, msbPlaneBuf, 0, gh);
      } else {
        renderPlaneToBuffer(false, lsbPlaneBuf);
        renderer.writeGrayscalePlaneStrip(false, lsbPlaneBuf, 0, gh);
      }
      const auto tGrayWrite = millis();

      if (prerenderNext) {
        struct HookContext {
          EpubReaderActivity* self;
          int fontId, marginLeft, marginTop, direction;
          uint8_t *lsb, *msb;
        } hookContext{this,        fontId,     orientedMarginLeft, orientedMarginTop, turnDirection < 0 ? -1 : 1,
                      lsbPlaneBuf, msbPlaneBuf};
        // The driver copied the planes; the page, the planes and the prerender's
        // B/W buffer are free for the neighbouring page while the waveform runs.
        renderer.setRenderMode(GfxRenderer::BW);
        page.reset();
        renderer.displayGrayBuffer(
            [](void* ctx) {
              const auto* c = static_cast<HookContext*>(ctx);
              c->self->prerenderAdjacentPage(c->fontId, c->marginLeft, c->marginTop, c->direction, c->lsb, c->msb);
            },
            &hookContext);
      } else {
        renderer.displayGrayBuffer();
      }
      renderer.setRenderMode(GfxRenderer::BW);
      const auto tGrayDisplay = millis();

      renderer.cleanupGrayscaleWithFrameBuffer();
      const auto tEnd = millis();

      LOG_DBG("ERS",
              "Page render (tiled async%s): prewarm=%lums bw_render=%lums display=%lums gray_render=%lums "
              "wait=%lums gray_write=%lums gray_display=%lums cleanup=%lums total=%lums (planes buffered: %d, "
              "next ready: %d)",
              planesHoldPage ? ", prerendered" : "", tPrewarm - t0, tBwRender - tPrewarm, tDisplay - tBwRender,
              tGrayRender - tDisplay, tWait - tGrayRender, tGrayWrite - tWait, tGrayDisplay - tGrayWrite,
              tEnd - tGrayDisplay, tEnd - t0, msbPlaneBuf ? 2 : 1, pagePrerender.valid ? 1 : 0);
    } else {
      auto scratch = makeUniqueNoThrow<uint8_t[]>(static_cast<size_t>(gwBytes) * STRIP_ROWS);
      renderer.waitRefreshComplete();
      if (!scratch) {
        LOG_ERR("ERS", "OOM: grayscale strip scratch (%d bytes); skipping AA this page", gwBytes * STRIP_ROWS);
        if (overlapRefresh || combinedGrayscaleBase) {
          // The BW refresh ran the shadow-free async path, so controller RAM's
          // differential baseline was never rebuilt. Even with AA skipped it must
          // be re-synced from the intact BW framebuffer, or the next differential
          // update diffs against stale contents. On the combined-base path the
          // base activation is still deferred; this cleanup commits it so the
          // page reaches the panel even without its grays.
          renderer.cleanupGrayscaleWithFrameBuffer();
        }
        if (absoluteImageGrayscale) {
          // The absolute base may not have shown the page; cancel it and show B/W.
          renderer.setRenderMode(GfxRenderer::BW);
          ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
        }
      } else {
        renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
        for (int y = 0; y < gh; y += STRIP_ROWS) {
          const int rows = (gh - y < STRIP_ROWS) ? (gh - y) : STRIP_ROWS;
          renderer.beginStripTarget(scratch.get(), y, rows);
          renderer.clearScreen(absoluteImageGrayscale ? 0xFF : 0x00);
          renderGrayscalePass(y, y + rows);
          renderer.endStripTarget();
          renderer.writeGrayscalePlaneStrip(true, scratch.get(), y, rows);
        }
        const auto tGrayLsb = millis();

        renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
        for (int y = 0; y < gh; y += STRIP_ROWS) {
          const int rows = (gh - y < STRIP_ROWS) ? (gh - y) : STRIP_ROWS;
          renderer.beginStripTarget(scratch.get(), y, rows);
          renderer.clearScreen(absoluteImageGrayscale ? 0xFF : 0x00);
          renderGrayscalePass(y, y + rows);
          renderer.endStripTarget();
          renderer.writeGrayscalePlaneStrip(false, scratch.get(), y, rows);
        }
        const auto tGrayMsb = millis();

        renderer.displayGrayBuffer();
        renderer.setRenderMode(GfxRenderer::BW);
        const auto tGrayDisplay = millis();

        renderer.cleanupGrayscaleWithFrameBuffer();
        const auto tCleanup = millis();

        const auto tEnd = millis();
        LOG_DBG("ERS",
                "Page render (tiled): prewarm=%lums bw_render=%lums display=%lums gray_lsb=%lums "
                "gray_msb=%lums gray_display=%lums cleanup=%lums total=%lums",
                tPrewarm - t0, tBwRender - tPrewarm, tDisplay - tBwRender, tGrayLsb - tDisplay, tGrayMsb - tGrayLsb,
                tGrayDisplay - tGrayMsb, tCleanup - tGrayDisplay, tEnd - t0);
      }
    }
  } else {
    if (needsAnyGrayscale) {
      if (!renderer.storeBwBuffer()) {
        LOG_ERR("ERS", "Failed to store BW buffer for grayscale render; skipping grayscale this page");
        if (absoluteImageGrayscale) {
          renderer.setRenderMode(GfxRenderer::BW);
          ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
        }
        return;
      }
      const auto tBwStore = millis();

      renderer.clearScreen(absoluteImageGrayscale ? 0xFF : 0x00);
      renderer.setRenderMode(GfxRenderer::GRAYSCALE_LSB);
      renderGrayscalePass(0, renderer.getDisplayHeight());
      renderer.copyGrayscaleLsbBuffers();
      const auto tGrayLsb = millis();

      renderer.clearScreen(absoluteImageGrayscale ? 0xFF : 0x00);
      renderer.setRenderMode(GfxRenderer::GRAYSCALE_MSB);
      renderGrayscalePass(0, renderer.getDisplayHeight());
      renderer.copyGrayscaleMsbBuffers();
      const auto tGrayMsb = millis();

      renderer.displayGrayBuffer();
      const auto tGrayDisplay = millis();
      renderer.setRenderMode(GfxRenderer::BW);
      renderer.restoreBwBuffer();
      const auto tBwRestore = millis();

      const auto tEnd = millis();
      LOG_DBG("ERS",
              "Page render: prewarm=%lums bw_render=%lums display=%lums bw_store=%lums "
              "gray_lsb=%lums gray_msb=%lums gray_display=%lums bw_restore=%lums total=%lums",
              tPrewarm - t0, tBwRender - tPrewarm, tDisplay - tBwRender, tBwStore - tDisplay, tGrayLsb - tBwStore,
              tGrayMsb - tGrayLsb, tGrayDisplay - tGrayMsb, tBwRestore - tGrayDisplay, tEnd - t0);
    } else {
      const auto tEnd = millis();
      LOG_DBG("ERS", "Page render: prewarm=%lums bw_render=%lums display=%lums total=%lums", tPrewarm - t0,
              tBwRender - tPrewarm, tDisplay - tBwRender, tEnd - t0);
    }
  }
}

bool EpubReaderActivity::ensurePrerenderBuffer(const size_t planeBytes) {
  auto& pre = pagePrerender;
  if (pre.bw && pre.planeBytes == planeBytes) return true;
  pre.valid = false;
  pre.bw = HalMemory::allocatePsram(planeBytes);
  pre.planeBytes = pre.bw ? planeBytes : 0;
  return static_cast<bool>(pre.bw);
}

// Runs while the page-turn waveform drives the panel (see HalDisplay::displayGrayBuffer()),
// so it draws only into PSRAM buffers and never touches the display. lsb and msb are the
// reader's gray planes, which hold the result until the next render.
void EpubReaderActivity::prerenderAdjacentPage(const int fontId, const int marginLeft, const int marginTop,
                                               const int direction, uint8_t* const lsb, uint8_t* const msb) {
  auto& pre = pagePrerender;
  pre.valid = false;
  // A chapter that is still building shares its file with the build.
  if (!section || section->isBuilding() || !lsb || !msb || ESP.getFreeHeap() <= RENDER_MIN_FREE_HEAP ||
      ESP.getMaxAllocHeap() <= BACKGROUND_BUILD_MIN_MAX_ALLOC) {
    return;
  }
  const int target = section->currentPage + direction;
  if (target < 0 || target >= static_cast<int>(section->pageCount)) return;
  auto* fcm = renderer.getFontCacheManager();
  if (!fcm) return;
  const auto t0 = millis();
  const auto p = section->loadPage(target);
  if (!p || p->hasImages()) return;
  // Allocated here, after the A4 driver has taken its own gray buffers for this
  // page, so a short PSRAM never costs the page its gray levels.
  if (!ensurePrerenderBuffer(renderer.getBufferSize())) return;

  // The scope lives until the planes are drawn: ending it drops the warmed
  // glyph cache, as it does in renderContents().
  auto scope = fcm->createPrewarmScope();
  EpubReaderUtils::renderPage(renderer, *p, fontId, marginLeft, marginTop);
  // Glyphs that could not be cached may be missing from the planes.
  if (!scope.endScanAndPrewarm()) return;

  const int gh = renderer.getDisplayHeight();
  const auto renderPlane = [&](const GfxRenderer::RenderMode mode, uint8_t* buf, const uint8_t background) {
    renderer.setRenderMode(mode);
    renderer.beginStripTarget(buf, 0, gh);
    renderer.clearScreen(background);
    // Gray planes carry the highlights only on the A4 (see renderGrayscalePass).
    if (mode == GfxRenderer::BW || BoardConfig::isEegoA4()) {
      drawClippingHighlights(*p, fontId, marginTop, marginLeft, target);
    }
    {
      const GfxRenderer::TextWeightScope weight(renderer, SETTINGS.textWeight);
      EpubReaderUtils::renderPage(renderer, *p, fontId, marginLeft, marginTop);
    }
    renderer.endStripTarget();
  };
  renderPlane(GfxRenderer::BW, pre.bw.get(), 0xFF);
  renderPlane(GfxRenderer::GRAYSCALE_LSB, lsb, 0x00);
  renderPlane(GfxRenderer::GRAYSCALE_MSB, msb, 0x00);
  renderer.setRenderMode(GfxRenderer::BW);

  pre.page = target;
  pre.pageCount = section->pageCount;
  pre.valid = true;
  // The adjacent page's glyphs are now cached, so the idle prewarm starts one
  // page further on in the same direction.
  idlePrewarmSpine = currentSpineIndex;
  idlePrewarmPage = section->currentPage;
  idlePrewarmBackward = direction < 0;
  idlePrewarmOffset = 1;
  LOG_DBG("ERS", "Prerendered page %d in %lums", target, millis() - t0);
}

int EpubReaderActivity::clippingAtPoint(const Page& page, const int x, const int y) const {
  int top, right, bottom, left;
  renderer.getOrientedViewableTRBL(&top, &right, &bottom, &left);
  const int fontId = SETTINGS.getReaderFontId();
  const uint32_t signature =
      readerRenderSpecSignature(SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight));
  uint16_t wordIndex = 0;
  for (const auto& element : page.elements) {
    if (element->getTag() != TAG_PageLine) continue;
    const auto& line = static_cast<const PageLine&>(*element);
    const auto& block = line.getBlock();
    if (!block || !block->valid()) continue;
    for (uint16_t i = 0; i < block->wordCount(); ++i) {
      const char* text = block->wordText(i);
      if (!clippingText::hasVisibleText(text)) continue;
      const auto style = static_cast<EpdFontFamily::Style>(block->wordStyle(i) & ~EpdFontFamily::UNDERLINE);
      const int width = renderer.getTextAdvanceX(clippingWordFont(renderer, fontId, *block, i), block->laidOutWord(i),
                                                 style, block->getBlockStyle().characterSpacing);
      if (width <= 0) continue;
      const uint16_t index = wordIndex++;
      const Rect rect =
          clippingWordRect(renderer, fontId, line, i, top + SETTINGS.screenMargin, left + SETTINGS.screenMargin, width);
      if (x < rect.x || x >= rect.x + rect.width || y < rect.y || y >= rect.y + rect.height) continue;
      const auto range = block->wordSourceRange(i);
      for (size_t j = 0; j < CLIPPINGS.clippingCount(); ++j) {
        if (clippingContainsWord(*CLIPPINGS.clippingAt(j), currentSpineIndex, section->currentPage, section->pageCount,
                                 signature, index, range.start, range.end))
          return static_cast<int>(j);
      }
    }
  }
  return -1;
}

bool EpubReaderActivity::drawClippingHighlights(const Page& page, const int fontId, const int orientedMarginTop,
                                                const int orientedMarginLeft, const int pageIndex) const {
  if (!section || !CLIPPINGS.hasClippings()) return false;
  const int pageNumber = pageIndex >= 0 ? pageIndex : section->currentPage;
  if (pageNumber < 0 || pageNumber >= section->pageCount) return false;

  size_t chapterClippings = 0;
  for (size_t i = 0; i < CLIPPINGS.clippingCount(); ++i) {
    if (CLIPPINGS.clippingAt(i)->spineIndex == currentSpineIndex) ++chapterClippings;
  }
  if (!chapterClippings) return false;

  const auto started = millis();
  size_t highlightedWords = 0;
  const uint16_t currentPage = static_cast<uint16_t>(pageNumber);
  const uint32_t layoutSignature =
      readerRenderSpecSignature(SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight));
  const auto isHighlighted = [&](const uint16_t wordIndex, const TextBlock::SourceRange range) {
    // ponytail: scan at most 256 C3 / 1024 S3 clippings per word; index by chapter if this becomes slow.
    for (size_t index = 0; index < CLIPPINGS.clippingCount(); ++index) {
      const Clipping& clipping = *CLIPPINGS.clippingAt(index);
      if (clippingContainsWord(clipping, static_cast<uint16_t>(currentSpineIndex), currentPage, section->pageCount,
                               layoutSignature, wordIndex, range.start, range.end))
        return true;
    }
    return false;
  };

  const auto fillHighlight = [&](const int x, const int y, const int width, const int height) {
    if (BoardConfig::isEegoA4() && renderer.getRenderMode() != GfxRenderer::BW) {
      // Gray planes start at zero and use set bits for ink, opposite to B/W.
      // MSB plane only: light gray.
      if (renderer.getRenderMode() != GfxRenderer::GRAYSCALE_MSB) return;
      for (int py = y + (y & 1); py < y + height; py += 2) {
        for (int px = x + (x & 1); px < x + width; px += 2) renderer.drawPixel(px, py, false);
      }
    } else {
      renderer.fillRectDither(x, y, width, height, Color::LightGray);
    }
  };

  uint16_t pageWordIndex = 0;
  for (const auto& element : page.elements) {
    if (element->getTag() != TAG_PageLine) continue;
    const auto& line = static_cast<const PageLine&>(*element);
    const auto& block = line.getBlock();
    if (!block || !block->valid()) continue;
    bool hasPreviousHighlight = false;
    int previousHighlightX = 0;
    int previousHighlightWidth = 0;
    for (uint16_t i = 0; i < block->wordCount(); ++i) {
      const char* text = block->wordText(i);
      if (!clippingText::hasVisibleText(text)) continue;
      const auto style = static_cast<EpdFontFamily::Style>(block->wordStyle(i) & ~EpdFontFamily::UNDERLINE);
      int width = renderer.getTextAdvanceX(clippingWordFont(renderer, fontId, *block, i), block->laidOutWord(i), style,
                                           block->getBlockStyle().characterSpacing);
      if (width <= 0) continue;
      const uint16_t wordIndex = pageWordIndex++;
      if (!isHighlighted(wordIndex, block->wordSourceRange(i))) {
        hasPreviousHighlight = false;
        continue;
      }

      const Rect rect = clippingWordRect(renderer, fontId, line, i, orientedMarginTop, orientedMarginLeft, width);
      const int x = rect.x;
      const int y = rect.y;
      width = rect.width;
      if (width > 0) {
        const int highlightRight = x + width;
        const int previousHighlightRight = previousHighlightX + previousHighlightWidth;
        if (hasPreviousHighlight && previousHighlightRight < x) {
          fillHighlight(previousHighlightRight, y, x - previousHighlightRight, renderer.getLineHeight(fontId));
        } else if (hasPreviousHighlight && highlightRight < previousHighlightX) {
          fillHighlight(highlightRight, y, previousHighlightX - highlightRight, renderer.getLineHeight(fontId));
        }
        fillHighlight(x, y, width, renderer.getLineHeight(fontId));
        previousHighlightX = x;
        previousHighlightWidth = width;
        hasPreviousHighlight = true;
        ++highlightedWords;
      } else {
        hasPreviousHighlight = false;
      }
    }
  }
  LOG_DBG("CLIP", "Highlight pass: chapter_clips=%u highlighted_words=%u time=%lums",
          static_cast<unsigned>(chapterClippings), static_cast<unsigned>(highlightedWords), millis() - started);
  return highlightedWords != 0;
}

void EpubReaderActivity::ensureStatusMarks(const reader_status_bar::Config& config) {
  if (statusMarksLoaded || !epub || !config.enabled || !config.chapterMarkers ||
      config.bookProgress.edge == reader_status_bar::Edge::Off)
    return;
  statusMarksLoaded = true;
  statusMarkCount = 0;
  {
    const int tocCount = epub->getTocItemsCount();
    // Do not scan an unbounded TOC for an optional decoration.
    if (tocCount <= 256) {
      int topLevel = 256;
      for (int i = 0; i < tocCount; ++i) {
        const auto toc = epub->getTocItem(i);
        if (toc.spineIndex < 0 || toc.spineIndex >= epub->getSpineItemsCount()) continue;
        if (toc.level < topLevel) {
          topLevel = toc.level;
          statusMarkCount = 0;
        }
        if (toc.level != topLevel) continue;
        const int mark = static_cast<int>(epub->calculateProgress(toc.spineIndex, 0.0f) * 1000);
        if (mark <= 0 || mark >= 1000 || (statusMarkCount && mark <= statusChapterMarks[statusMarkCount - 1])) continue;
        if (statusMarkCount == std::size(statusChapterMarks)) {
          statusMarkCount = 0;
          break;
        }
        statusChapterMarks[statusMarkCount++] = static_cast<uint16_t>(mark);
      }
    }
  }
}

reader_status_bar::Config EpubReaderActivity::activeStatusBar() const {
  using namespace reader_status_bar;
  auto config = SETTINGS.readerStatusBar;
  if (!config.enabled) return config;
  const auto titleVisible = [&](Item item) {
    const auto pos = config.position(item);
    return (config.topText && onEdge(pos, Edge::Top)) || (config.bottomText && onEdge(pos, Edge::Bottom));
  };
  if (automaticPageTurnActive && !titleVisible(Item::BookTitle) && !titleVisible(Item::ChapterTitle)) {
    config.bottomText = true;
    config.set(Item::ChapterTitle, Position::BottomCenter);
  }
  return config;
}

void EpubReaderActivity::renderStatusBar() const {
  using namespace reader_status_bar;
  const auto config = activeStatusBar();
  if (!config.enabled) return;
  const auto visible = [&](Item item) {
    const auto pos = config.position(item);
    return (config.topText && onEdge(pos, Edge::Top)) || (config.bottomText && onEdge(pos, Edge::Bottom));
  };
  Data data;
  data.page = section ? section->currentPage + 1 : 1;
  const float pageCount = section ? section->estimatedTotalPages() : 1;
  data.pages = std::max(1, static_cast<int>(pageCount));
  const float chapterProgress = pageCount > 0 ? data.page / pageCount : 0;
  const float bookProgress = epub ? epub->calculateProgress(currentSpineIndex, chapterProgress) : 0;
  data.bookPercent = section ? pageEndPercent() : std::clamp(static_cast<int>(std::lround(bookProgress * 100)), 0, 99);
  data.chapterPercent = std::clamp(static_cast<int>(std::lround(chapterProgress * 100)), 0, 100);
  data.pageEstimated = section && section->isBuilding();
  data.bookmarked = currentPageBookmarked;
  data.bookTitle = epub ? epub->getTitle().c_str() : "";

  if (epub && (visible(Item::ChapterTitle) || visible(Item::ChapterNumber))) {
    if (statusTitleSpine != currentSpineIndex) {
      const int tocIndex = epub->getTocIndexForSpineIndex(currentSpineIndex);
      statusTitle = tocIndex >= 0 ? epub->getTocItem(tocIndex).title : tr(STR_UNNAMED);
      statusChapterNumber = tocIndex + 1;
      statusChapterCount = epub->getTocItemsCount();
      statusTitleSpine = currentSpineIndex;
    }
    data.chapterTitle = statusTitle.c_str();
    data.chapterNumber = statusChapterNumber;
    data.chapterCount = statusChapterCount;
  }
  if (visible(Item::SessionPages))
    data.sessionPages = static_cast<int>(std::min<uint32_t>(readerSession.forwardPages(), INT32_MAX));
  if (visible(Item::ChapterTime) && section && !data.pageEstimated)
    data.chapterMinutes = estimateChapterMinutes(readerSession.trackedSeconds(), readerSession.qualifiedTurns(),
                                                 std::max(0, data.pages - data.page));
  if (visible(Item::BookTime) && readerSession.qualifiedTurns() >= 5)
    data.bookMinutes = estimateBookMinutes(
        readerSession.trackedSeconds(), readerSession.localStartProgressBp(), readerSession.localEndProgressBp(),
        static_cast<uint16_t>(std::clamp(static_cast<int>(std::lround(bookProgress * 10000)), 0, 10000)));
  if (visible(Item::ParagraphPages) && section && !data.pageEstimated) {
    if (statusParagraphSpine != currentSpineIndex || statusParagraphPage != section->currentPage ||
        statusParagraphTotalPages != data.pages) {
      const auto remaining = section->getParagraphPagesLeft(section->currentPage);
      statusParagraphPages = remaining ? static_cast<int>(*remaining) : -1;
      statusParagraphSpine = currentSpineIndex;
      statusParagraphPage = section->currentPage;
      statusParagraphTotalPages = data.pages;
    }
    data.paragraphPages = statusParagraphPages;
  }
  if (config.chapterMarkers && config.bookProgress.edge != Edge::Off && statusMarksLoaded) {
    data.chapterMarks = statusChapterMarks;
    data.chapterMarkCount = statusMarkCount;
  }
  char notice[96]{};
  const auto note = linkNoteTitle.draw(visible(Item::BookTitle) || visible(Item::ChapterTitle), bleturner::linkNote());
  if (note == bleturner::LinkNote::Connected) {
    const auto peer = bleturner::linked();
    snprintf(notice, sizeof(notice), tr(STR_BT_CONNECTED_TO), peer.name[0] != '\0' ? peer.name : peer.addr);
    data.notice = notice;
  } else if (note == bleturner::LinkNote::LowMemory) {
    data.notice = tr(STR_BT_LOW_MEMORY);
  } else if (note != bleturner::LinkNote::None) {
    data.notice = note == bleturner::LinkNote::Connecting ? tr(STR_BT_CONNECTING) : tr(STR_BT_FAILED);
  } else if (automaticPageTurnActive) {
    snprintf(notice, sizeof(notice), "%s%lu", tr(STR_AUTO_TURN_ENABLED), 60UL * 1000 / pageTurnDuration);
    data.notice = notice;
  }
  GUI.drawReaderStatusBar(renderer, config, data, UITheme::getContentArea(renderer), false, true);
}

#if CROSSPOINT_TTS
// ---------------------------------------------------------------------------
// Read aloud. The session and sentence logic is in FeatureReader and its parts; this is the glue to the page.
// ---------------------------------------------------------------------------

readaloud::FeatureReader::Context EpubReaderActivity::readAloudView(const bool covered, const bool displayHeld) const {
  readaloud::FeatureReader::Context view;
  view.section = section.get();
  view.spine = currentSpineIndex;
  view.page = section ? section->currentPage : -1;
  view.covered = covered;
  view.displayHeld = displayHeld;
  if (buildViewportWidth > 0) {
    // Settings changed under another screen leave the caches on the card for the old layout or the
    // new one: opening one with the other would delete it. No layout until the page is painted.
    const ReaderRenderSpec spec = SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight);
    if (readerRenderSpecSignature(spec) == lastFullPaint.layout &&
        spec.paragraphIndentSpaces == lastFullPaint.paragraphIndent) {
      view.spec = spec;
    }
  }
  return view;
}

EpubReaderMenuActivity::ReadAloudState EpubReaderActivity::readAloudMenuState() const {
  return {readAloud.active(), readAloud.following(), READ_ALOUD.isPaused()};
}

void EpubReaderActivity::showReadAloudMessage(const std::string& text, const bool repaint) {
  readAloudPopupEndsOnPlay = false;
  const char* options[1] = {I18N.get(StrId::STR_OK_BUTTON)};
  readAloudPopup.showMessage("", text.c_str(), options, 1, 0, [this](int) { requestUpdate(); });
  if (repaint) requestUpdate();
}

void EpubReaderActivity::showReadAloudError(const readaloud::Error error, const bool repaint) {
  showReadAloudMessage(readaloud::FeatureReader::errorText(error, readAloud.voice()), repaint);
}

// The More panel is open while reading starts, pauses, resumes or ends under it (the control center, the
// power button): its read-aloud rows are drawn again with the session's state.
void EpubReaderActivity::refreshMoreReadAloudRows() {
  if (overlay != Overlay::More || readAloudPopup.isActive()) return;
  const uint8_t key = EpubReaderMenuActivity::readAloudRowsKey();
  if (key == moreReadAloudKey.load()) return;
  moreReadAloudKey = key;
  RenderLock lock;  // the render task shares the framebuffer
  settleOverlayRefresh();
  renderOverlay();
  if (overlayPopup.isActive()) overlayPopup.render(renderer);  // an open picker stays on top, as in renderBook
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  endOverlayGrayFrame();  // renderOverlay() began one on gray-UI panels
}

// The page that took highlight repaints is cleaned at its next paint, as by a manual refresh: left
// on screen with the panel off, it bleeds. Caller holds the render lock.
void EpubReaderActivity::oweReadAloudClean() {
  pagesUntilFullRefresh = 1;
  forcedRefreshPending = true;
}

// A start's first half, at the displayed page: the voice files and the word list. Caller holds the
// render lock. Under another screen (`stacked`) it never draws: a page that is not loaded, waits until the page is shown again. True when the start goes on with
// readAloud.takeSpeaker(), outside the lock, then finishReadAloudStart().
bool EpubReaderActivity::prepareReadAloudStart(const bool stacked,
                                               const readaloud::Feature feature) {
  // Refused by the settings alone (Headphones chosen, none saved): said before anything is stopped.
  const audiocore::OutputCause refusal = OUTPUT_LINK.refusalAtOnce();
  if (refusal != audiocore::OutputCause::None) {
    READ_ALOUD.noteRefusedStart(refusal);
    showReadAloudError(readaloud::Error::OutputFailed, !stacked);
    return false;
  }
  if (!epub || !section || section->currentPage < 0 || section->currentPage >= section->pageCount) {
    pendingReadAloudStart = stacked;
    return false;
  }
  std::vector<readaloud::Word> firstPage;
  if (const auto loaded = section->loadPage(section->currentPage)) readaloud::collectPageWords(*loaded, firstPage);
  readaloud::Error error = readAloud.prepare(*epub, firstPage, feature);
  if (error != readaloud::Error::None) {
    showReadAloudError(error, !stacked);
    return false;
  }
  return true;
}

// A start's second half, after the speaker was claimed: the session opens at the page displayed now.
// Caller holds the render lock.
void EpubReaderActivity::finishReadAloudStart(const bool stacked) {
  if (!epub || !section || section->currentPage < 0 || section->currentPage >= section->pageCount) {
    pendingReadAloudStart = stacked;
    READ_ALOUD.releaseSpeakerIfStopped();
    return;
  }
  const int page = section->currentPage;
  const uint32_t offset = section->getVisibleTextOffsetForPage(static_cast<uint16_t>(page)).value_or(0);
  const readaloud::Error error = readAloud.start(epub, renderer, readAloudView(stacked || overlay != Overlay::None),
                                                 static_cast<uint16_t>(currentSpineIndex), offset, page);
  if (error != readaloud::Error::None) {
    showReadAloudError(error, !stacked);
    return;
  }
  // The speech turns the pages.
  automaticPageTurnActive = false;
  autoTurnOption = 0;
  readAloudStepDelayMs = 0;  // a start shows each step
}

void EpubReaderActivity::startReadAloud(const readaloud::Feature feature) {
  // This start replaces one the control center asked for; a claim that one made is given back first.
  if (readAloudStartPhase != StartPhase::None) READ_ALOUD.releaseSpeakerIfStopped();
  readAloudStartPhase = StartPhase::None;
  bool ready = false;
  {
    // The word list copy draws its progress straight onto the frame: the render task must wait.
    RenderLock lock;
    ready = prepareReadAloudStart(/*stacked=*/false, feature);
  }
  if (ready) {
    // Stopping an audiobook and opening the audio bus can take seconds: the page keeps painting.
    readAloud.takeSpeaker();
    RenderLock lock;
    finishReadAloudStart(/*stacked=*/false);
  }
  requestUpdate();
}

// A panel's Pause or Resume. It runs before the paint that closes the panel, so a pause and its clean are
// one paint.
void EpubReaderActivity::pauseOrResumeReadAloud() {
  if (READ_ALOUD.isPaused()) {
    READ_ALOUD.resume();
    return;
  }
  READ_ALOUD.pause();
  RenderLock lock;
  if (readAloud.takeHighlightRepaints() > 0) oweReadAloudClean();
}

// The settings changed the voice or the speed: begin again at the sentence that was being read.
void EpubReaderActivity::restartReadAloud() {
  readaloud::Error error = readaloud::Error::None;
  {
    RenderLock lock;
    // A user who had browsed away keeps their page, and a paused session stays paused.
    const bool wasFollowing = !readAloud.active() || readAloud.following();
    const bool wasPaused = readAloud.active() && READ_ALOUD.isPaused();
    const uint16_t repaints = readAloud.takeHighlightRepaints();
    readAloud.stop();
    logReadAloudWatch();
    std::vector<readaloud::Word> firstPage;
    if (section && section->currentPage >= 0 && section->currentPage < section->pageCount) {
      if (const auto loaded = section->loadPage(section->currentPage)) readaloud::collectPageWords(*loaded, firstPage);
    }
    // The session read on goes on with the same feature.
    error = readAloud.prepare(*epub, firstPage, readAloud.feature());
    if (error == readaloud::Error::None) {
      error = readAloud.start(epub, renderer, readAloudView(false), readAloudRestartSpine, readAloudRestartOffset, 0);
    }
    if (error == readaloud::Error::None) {
      // The page keeps the repaints it took: the next pause or turn still cleans it.
      readAloud.addHighlightRepaints(repaints);
      if (!wasFollowing) readAloud.stopFollowing();
      if (wasPaused) READ_ALOUD.pause();
      readAloudStepDelayMs = 0;  // a restart shows each step, as a start does
    } else if (repaints > 0) {
      oweReadAloudClean();  // reading ended on a page that took fast repaints
    }
  }
  if (error != readaloud::Error::None) showReadAloudError(error, true);
  requestUpdate();
}

// The voice or its size changed while nothing reads: the voice files are checked and the word list copied
// now, so a problem shows while the user sets it up rather than at the next Start.
void EpubReaderActivity::checkReadAloud() {
  readaloud::Error error = readaloud::Error::None;
  {
    RenderLock lock;
    std::vector<readaloud::Word> firstPage;
    if (section && section->currentPage >= 0 && section->currentPage < section->pageCount) {
      if (const auto loaded = section->loadPage(section->currentPage)) readaloud::collectPageWords(*loaded, firstPage);
    }
    error = readAloud.prepare(*epub, firstPage, readaloud::Feature::Voice);
  }
  if (error != readaloud::Error::None) {
    showReadAloudError(error, true);
  }
}

void EpubReaderActivity::stopReadAloud() {
  {
    RenderLock lock;
    if (readAloud.takeHighlightRepaints() > 0) oweReadAloudClean();
    readAloud.stop();
  }
  logReadAloudWatch();  // the session's summary now: a start of the other feature may follow at once
  requestUpdate();      // paints the page without the highlight
}

// The menu item "Go to reading position": the view returns to the sentence being read and follows it.
void EpubReaderActivity::goToReadingPosition() {
  uint16_t spine = 0;
  uint32_t offset = 0;
  if (!readAloud.active() || !readAloud.readingPosition(spine, offset)) return;
  ProgressChangeResult jump;
  jump.spineIndex = spine;
  jump.hasVisibleTextOffset = true;
  jump.visibleTextOffset = offset;
  applyProgressChange(jump);
  RenderLock lock;
  readAloud.resumeFollowing(spine, -1);  // the page it lands on is learned in the next tick
}

void EpubReaderActivity::openReadAloudPanel(const readaloud::Feature feature) {
  const readaloud::ReadAloudSettings before = SETTINGS.readAloud;
  readaloud::NarrationInfo narration;
  if (epub && feature == readaloud::Feature::Narration) {
    RenderLock lock;  // the first look reads the package document from the card
    narration = readAloud.narrationInfo(*epub);
  }
  // The reading goes on under the panel. Its result runs here, with the reader on top and before the paint
  // that closes the panel: a start then shows its steps and first highlight on the page.
  startActivityForResult(
      std::make_unique<BookAudioPanelActivity>(renderer, mappedInput, feature, std::move(narration)),
      [this, before, feature](const ActivityResult& result) {
        using Action = BookAudioPanelActivity::Action;
        const auto* chosen = std::get_if<MenuResult>(&result.data);
        const Action action = chosen ? static_cast<Action>(chosen->action) : Action::None;
        if (action == Action::Start) {
          // The other feature stops first, so its page gets its clean; a start the output settings refuse
          // stops nothing. A new start reads the new settings.
          if (readAloud.active() && OUTPUT_LINK.refusalAtOnce() == audiocore::OutputCause::None) stopReadAloud();
          pendingReadAloudRestart = false;
          pendingReadAloudCheck = false;
          pendingReadAloudStart = false;
          startReadAloud(feature);
          return;
        }
        if (action == Action::Stop && readAloud.active()) stopReadAloud();
        if (action == Action::PauseResume && READ_ALOUD.isActive()) pauseOrResumeReadAloud();
        // Choices changed in the panel: a session of this feature restarts at the sentence being read (a paused
        // one stays paused); a newly chosen voice is checked (its word list copied) while nothing reads.
        const readaloud::ReadAloudSettings& now = SETTINGS.readAloud;
        const bool voiceChanged = before.voiceChoice != now.voiceChoice;
        const bool changed = feature == readaloud::Feature::Narration
                                 ? before.narrationSpeedIndex != now.narrationSpeedIndex
                                 : voiceChanged || before.speedIndex != now.speedIndex ||
                                       before.cores != now.cores;
        uint16_t spine = 0;
        uint32_t offset = 0;
        if (readAloud.active()) {
          if (changed && readAloud.feature() == feature && readAloud.readingPosition(spine, offset)) {
            pendingReadAloudRestart = true;
            readAloudRestartSpine = spine;
            readAloudRestartOffset = offset;
          }
        } else if (voiceChanged) {
          pendingReadAloudCheck = true;
        }
      });
}

// One loop pass without input, also under another screen (`stacked`) or the toolbar: the work
// owed to the page, the requests of the control center, then the reader's own tick. It never holds
// up a page turn: it skips while a button or the screen is held and takes the lock only if free.
void EpubReaderActivity::readAloudTick(const bool stacked) {
  const bool covered = stacked || overlay != Overlay::None;
  if (!covered) {
    // Restart only after returning to the reader.
    if (pendingReadAloudRestart) {
      pendingReadAloudRestart = false;
      restartReadAloud();
      return;
    }
    if (pendingReadAloudCheck) {
      pendingReadAloudCheck = false;
      if (!readAloud.active()) checkReadAloud();  // a start since then checked the voice itself
      return;
    }
    if (pendingReadAloudStart) {
      pendingReadAloudStart = false;
      if (!readAloud.active() && epub) startReadAloud(readAloud.chooseFeature(*epub));
      return;
    }
  }
  // Only the reader's own paint may take it, and that waits until the page is shown again.
  if (stacked) {
    highlightOnlyPending = false;
    highlightPaintDeferred = false;
  }
  using Request = readaloud::ReadAloudSession::ReaderRequest;
  if (!readAloud.active() && readAloudStartPhase == StartPhase::None && READ_ALOUD.pendingRequest() == Request::None) {
    readAloudHeldLogged = false;  // a hold ends with its session
    logReadAloudWatch();
    return;
  }
  float touchX = 0.0f;
  float touchY = 0.0f;
  if (buttonContactClosed() || anyButtonPressed() || pendingManualTurn != 0 ||
      (gpio.hasTouch() && gpio.isTouchHeldAt(touchX, touchY))) {
    watchReadAloud(audiocore::SyncHold::InputHeld, covered);
    return;
  }
  // A control-center start claims the speaker here, without the render lock: stopping an audiobook can
  // take seconds.
  if (readAloudStartPhase == StartPhase::Claim) {
    readAloud.takeSpeaker();
    readAloudStartPhase = StartPhase::Finish;
    return;
  }
  RenderLock lock(RenderLock::Mode::Try);
  if (!lock.ownsLock()) {
    watchReadAloud(audiocore::SyncHold::RenderBusy, covered);
    return;
  }
  // A start that waits, or an output that failed, is said also while memory is low.
  showReadAloudStatus(covered);
  // The session's own memory checks decide whether it starts.
  if (readAloudStartPhase == StartPhase::Finish) {
    readAloudStartPhase = StartPhase::None;
    if (!readAloud.active()) finishReadAloudStart(stacked);
    return;
  }
  // Low memory never holds the speech, only the view: it waits, and every few seconds it may move once, to the
  // unit read now. A paused build keeps what it holds, so the view could wait for good.
  const size_t freeHeap = ESP.getFreeHeap();
  const size_t largestBlock = ESP.getMaxAllocHeap();
  const uint32_t now = millis();
  const audiocore::PaintVerdict paint = readAloudPaintGate.decide(now, freeHeap, largestBlock);
  const bool displayHeld = paint == audiocore::PaintVerdict::Hold;
  if (readAloudPaintGate.held()) {
    if (!readAloudHeldLogged && now - readAloudPaintGate.heldSinceMs() >= READ_ALOUD_HELD_LOG_MS) {
      readAloudHeldLogged = true;
      LOG_INF("ERS", "Highlight held: low memory, free %lu largest %lu B (needs over %u and %u)",
              static_cast<unsigned long>(freeHeap), static_cast<unsigned long>(largestBlock),
              static_cast<unsigned>(RENDER_MIN_FREE_HEAP), static_cast<unsigned>(BACKGROUND_BUILD_MIN_MAX_ALLOC));
    }
  } else if (readAloudHeldLogged) {
    readAloudHeldLogged = false;
    LOG_INF("ERS", "Highlight resumed after %lu ms held for low memory, %lu catch-ups",
            static_cast<unsigned long>(now - readAloudPaintGate.heldSinceMs()),
            static_cast<unsigned long>(readAloudPaintGate.holdCatchUps()));
  }
  // A start's sound, ready and held, goes once the page has shown its first highlight or owes none, and at once
  // while the view cannot move. Under the render lock, a unit noted as shown is on the panel: the render task
  // holds that lock through the refresh.
  if (READ_ALOUD.waitsForShade() && readAloud.active() &&
      (displayHeld ||
       audiocore::firstSoundFree(readAloudShadeView(covered), readAloud.shadeTarget(), readAloud.shadeOwed()))) {
    READ_ALOUD.releaseFirstSound();
  }
  bool kickPaint = false;
  if (watchReadAloud(audiocore::readerGateHold(freeHeap, largestBlock), covered) == audiocore::SyncVerdict::Stalled) {
    char owed[24];
    char shown[24];
    formatUnit(owed, sizeof(owed), readAloud.shadeTarget());
    formatUnit(shown, sizeof(shown), readAloud.shownUnit());
    LOG_ERR("TTS",
            "Highlight stalled: unit %s owed for %lu ms of reader passes (sound held: %s); last painted %s; reader "
            "generation %lu",
            owed, static_cast<unsigned long>(audiocore::SyncWatch::STALL_AFTER_MS),
            READ_ALOUD.waitsForShade() ? "yes" : "no", shown, static_cast<unsigned long>(READ_ALOUD.generation()));
    // The speech goes on: a held start sounds, and the page is painted once with the unit read now.
    READ_ALOUD.releaseFirstSound();
    kickPaint = true;
  }
  // A session the control center closed (its X) ends here first: the page is owed its clean, and a
  // request made since then acts on a reader without that session.
  if (readAloud.active() && !READ_ALOUD.isActive()) {
    applyReadAloudAction(readAloud.tick(readAloudView(covered, displayHeld)), covered, stacked, displayHeld);
  }
  // A start waits while memory is low; a skip goes at once, and the view follows when it can.
  const Request request = readAloudPaintGate.held() && READ_ALOUD.pendingRequest() == Request::Start
                              ? Request::None
                              : READ_ALOUD.takeRequest();
  if (request == Request::Start) {
    if (!readAloud.active() && prepareReadAloudStart(stacked, readAloud.chooseFeature(*epub))) {
      readAloudStartPhase = StartPhase::Claim;
    }
  } else if (request != Request::None && readAloud.active()) {
    readAloud.skipParagraph(readAloudView(covered, displayHeld), request == Request::Forward);
  }
  if (!readAloud.active()) return;
  bool moved = applyReadAloudAction(readAloud.tick(readAloudView(covered, displayHeld)), covered, stacked, displayHeld);
  const bool pageShown = section && !isAtEndOfBook() && section->pageCount > 0;
  // The first pass that may move the view after a hold, or after a stall: the page may show the unit read now
  // under an old highlight, or owe the clean of a pause.
  if (!displayHeld && !covered && (readAloudPaintGate.viewOwed() || kickPaint)) {
    if (!moved && pageShown && readAloud.following() && readAloud.shadeOwed() &&
        readAloud.highlightStyle() != readaloud::HighlightStyle::Off) {
      if (highlightWaitsForPagePaint()) {
        readAloud.oweHighlightClean();
        readAloud.settleShade();
      } else {
        moved = requestHighlightPaint(/*waitForSpeech=*/false);
      }
    }
    // Set by a read-aloud clean that waited for memory, or by a manual refresh: either wants this paint.
    if (!moved && forcedRefreshPending) {
      requestUpdate();
      moved = true;
    }
    readAloudPaintGate.viewSettled();
  }
  const uint32_t recoverReadyMs = readAloud.narrated() ? HIGHLIGHT_MIN_READY_MS : HIGHLIGHT_RECOVER_READY_MS;
  if (highlightPaintDeferred && !covered && !displayHeld && !READ_ALOUD.speechBufferBelow(recoverReadyMs)) {
    highlightPaintDeferred = false;
    // With no page shown (end of book, an empty chapter, a failed build) there is nothing to move.
    if (pageShown) {
      // Paused, nothing is spoken: a normal paint, which leaves no fast frame to clean.
      if (!READ_ALOUD.isPaused()) highlightOnlyPending = true;
      requestUpdate();
      moved = true;
    }
  }
  if (moved && paint == audiocore::PaintVerdict::CatchUp) {
    readAloudPaintGate.caughtUp(now);
    LOG_DBG("ERS", "Highlight caught up at low memory: free %lu largest %lu B", static_cast<unsigned long>(freeHeap),
            static_cast<unsigned long>(largestBlock));
  }
  // A pause, once the reader has seen it: nothing is read while the note is up.
  if (!covered && READ_ALOUD.isActive() && READ_ALOUD.isPaused() && READ_ALOUD.lastError() == readaloud::Error::None &&
      !readAloudPopup.isActive()) {
    showVoiceNote();
  }
}

audiocore::SyncVerdict EpubReaderActivity::watchReadAloud(const audiocore::SyncHold hold, const bool covered) {
  // A start's sound held for its first highlight is owed too, also before the reader has a unit: a wait that
  // lasts is a stall, which lets the sound go.
  const bool owed = readAloud.shadeOwed() || READ_ALOUD.waitsForShade();
  return readAloudWatch.feed(millis(), hold, owed, audiocore::shadeExempt(readAloudShadeView(covered)));
}

audiocore::ShadeView EpubReaderActivity::readAloudShadeView(const bool covered) const {
  audiocore::ShadeView view;
  view.covered = covered;
  view.following = readAloud.following();
  view.paused = READ_ALOUD.isPaused();
  view.starting = readAloudStartPhase != StartPhase::None || READ_ALOUD.step() != readaloud::Step::None;
  return view;
}

void EpubReaderActivity::showVoiceNote() {
  static_assert(readaloud::VOICE_COUNT <= audiocore::SkipNotice::MAX_VOICES &&
                    audiobook::PLAYBACK_SPEED_COUNT <= audiocore::SkipNotice::MAX_SPEEDS,
                "a bit for each voice and speed");
  if (!readAloudSkips.take(static_cast<uint8_t>(readAloud.voice()), readAloud.speedIndex())) return;
  LOG_INF("TTS", "Voice note shown: %u sentences without a highlight so far",
          static_cast<unsigned>(readAloudSkips.skipped()));
  showReadAloudMessage(readAloud.voiceNoteText(), true);
  readAloudPopupEndsOnPlay = true;
}

void EpubReaderActivity::logReadAloudWatch() {
  if (!readAloudWatch.hasData()) {
    readAloudSkips.endSession();
    readAloudPaintGate.clear();
    return;
  }
  readAloudWatch.finish();
  using audiocore::SyncHold;
  const auto& lowFree = readAloudWatch.stats(SyncHold::LowFree);
  const auto& lowLargest = readAloudWatch.stats(SyncHold::LowLargest);
  const auto& input = readAloudWatch.stats(SyncHold::InputHeld);
  const auto& render = readAloudWatch.stats(SyncHold::RenderBusy);
  LOG_INF("TTS",
          "Highlight watch: owed up to %lu ms; held for low free %lu times (longest %lu ms), low largest %lu (%lu ms), "
          "input %lu (%lu ms), render %lu (%lu ms); catch-ups at low memory %lu, stalls %lu; sentences skipped for too "
          "little speech %lu",
          static_cast<unsigned long>(readAloudWatch.longestOwedMs()), static_cast<unsigned long>(lowFree.runs),
          static_cast<unsigned long>(lowFree.longestMs), static_cast<unsigned long>(lowLargest.runs),
          static_cast<unsigned long>(lowLargest.longestMs), static_cast<unsigned long>(input.runs),
          static_cast<unsigned long>(input.longestMs), static_cast<unsigned long>(render.runs),
          static_cast<unsigned long>(render.longestMs), static_cast<unsigned long>(readAloudPaintGate.catchUps()),
          static_cast<unsigned long>(readAloudWatch.stalls()), static_cast<unsigned long>(readAloudSkips.skipped()));
  readAloudWatch.clear();
  readAloudSkips.endSession();
  readAloudPaintGate.clear();
}

// What a start or a resume waits for, over the page, and a pause because the output did not come up.
// Loop task, under the render lock. The step popup allocates nothing; the failure message copies a
// short text.
void EpubReaderActivity::showReadAloudStatus(const bool covered) {
  using Step = readaloud::Step;
  const bool outputFailed =
      READ_ALOUD.isActive() && READ_ALOUD.isPaused() && READ_ALOUD.lastError() == readaloud::Error::OutputFailed;
  const audiocore::OutputCause cause = READ_ALOUD.outputCause();
  if (!outputFailed) {
    readAloudOutputFailureShown = audiocore::OutputCause::None;  // a resume cleared it
  } else if (cause != readAloudOutputFailureShown && !covered && !readAloudPopup.isActive() && !OUTPUT_LINK.busy()) {
    // After a running output change or search: the message says how it ended.
    readAloudOutputFailureShown = cause;
    showReadAloudError(readaloud::Error::OutputFailed, true);
    readAloudPopupEndsOnPlay = true;
    return;
  }

  const Step actual = READ_ALOUD.step();
  if (actual == Step::None) readAloudStepDelayMs = RESUME_STEP_DELAY_MS;  // until the next start
  const Step step = covered ? Step::None : actual;
  const unsigned long now = millis();
  if (step != readAloudStepSeen) {
    readAloudStepSeen = step;
    readAloudStepSinceMs = now;
  }
  if (step == Step::None) {
    if (readAloudStepShown == Step::None) return;
    readAloudStepShown = Step::None;
    if (!covered) requestUpdate();  // the page without the popup
    return;
  }
  // The output step's countdown moves with the output's revision; other steps keep their text.
  const uint32_t revision = OUTPUT_LINK.revision();
  if (step == readAloudStepShown && revision == readAloudStepRevision) return;
  char text[64];
  READ_ALOUD.stepText(step, text, sizeof(text));
  if (text[0] == '\0') return;  // nothing to say yet; what is shown stays
  uint32_t hash = 2166136261u;
  for (const char* c = text; *c != '\0'; c++) hash = (hash ^ static_cast<uint8_t>(*c)) * 16777619u;
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto width = static_cast<int16_t>(
      renderer.getTextWidth(UI_12_FONT_ID, text, metrics.popupTextBold ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR));
  if (step == readAloudStepShown) {
    readAloudStepRevision = revision;
    if (hash == readAloudStepHash || readAloudPopup.isActive()) return;
    if (width < readAloudStepWidth) {
      // Drawn over a wider popup, its edges would stay: the page is painted first, then the popup.
      readAloudStepShown = Step::None;
      requestUpdate();
      return;
    }
  } else {
    if (now - readAloudStepSinceMs < readAloudStepDelayMs || readAloudPopup.isActive()) return;
    LOG_INF("TTS", "Showing the step: %s", text);
  }
  readAloudStepShown = step;
  readAloudStepHash = hash;
  readAloudStepRevision = revision;
  readAloudStepWidth = width;
  GUI.drawPopup(renderer, text);
}

// A picture on the page rules out the fast paint, and a full paint for every sentence holds up the voice on
// the 4 Plus panel: the highlight stays put until the next page paint, and a pause paints the sentence being
// read. A start or a paragraph skip still moves it.
bool EpubReaderActivity::highlightWaitsForPagePaint() const {
#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  return lastFullPaint.hasImages && BoardConfig::isMetalioEInk4Plus();
#else
  return false;
#endif
}

// Loop task: the next paint moves the sentence highlight. With too little speech ready it waits for
// readAloudTick(), or for any page paint before that.
bool EpubReaderActivity::requestHighlightPaint(const bool waitForSpeech) {
  if (waitForSpeech && highlightWaitsForPagePaint()) {
    highlightPaintDeferred = false;
    readAloud.oweHighlightClean();
    readAloud.settleShade();
    return false;
  }
  // The sentence before still waited for speech: it is never shaded, whether this one paints or waits.
  if (waitForSpeech && highlightPaintDeferred) {
    LOG_DBG("ERS", "Highlight skipped a sentence: under %lu ms of speech ready",
            static_cast<unsigned long>(HIGHLIGHT_MIN_READY_MS));
    if (!readAloud.narrated()) {
      readAloudSkips.skip(millis(), static_cast<uint8_t>(readAloud.voice()), readAloud.speedIndex());
    }
  }
  const uint32_t readyMs = highlightPaintDeferred && !readAloud.narrated()
                               ? HIGHLIGHT_RECOVER_READY_MS : HIGHLIGHT_MIN_READY_MS;
  if (waitForSpeech && READ_ALOUD.speechBufferBelow(readyMs)) {
    highlightPaintDeferred = true;
    readAloud.settleShade();  // the readiness wait may leave this unit unshaded
    return false;
  }
  highlightPaintDeferred = false;
  highlightOnlyPending = true;
  requestUpdate();
  return true;
}

// Caller holds the render lock. Under another screen (`stacked`) nothing is painted or shown: the
// reader paints the page when it is on top again. Under the toolbar the view does not move either, nor
// while low memory holds it (`displayHeld`): the follower then moves it later, to the unit read by then.
bool EpubReaderActivity::applyReadAloudAction(const readaloud::FeatureReader::Action& action, const bool covered,
                                              const bool stacked, const bool displayHeld) {
  using Show = readaloud::FeatureReader::Action::Show;
  // With the style Off no highlight is drawn: each unit the reader moved to needs none.
  if (readAloud.highlightStyle() == readaloud::HighlightStyle::Off) readAloud.settleShade();
  if (action.clean) {
    oweReadAloudClean();
    if (!covered && !displayHeld) requestUpdate();
  }
  // The toolbar's stored page no longer shows the speech: closing it paints the page again.
  if (overlay != Overlay::None && (action.stopped || action.repaintHighlight || action.show != Show::Keep)) {
    overlaySpeechMoved = true;
  }
  if (action.stopped) {
    if (action.error != readaloud::Error::None) {
      showReadAloudError(action.error, !stacked);
    } else if (!covered) {
      showVoiceNote();
    }
    if (!covered) requestUpdate();  // paints the page without the highlight
    return false;
  }
  if (covered || displayHeld) return false;
  bool moved = false;
  if (action.show != Show::Keep) {
    const uint16_t repaints = readAloud.takeHighlightRepaints();
    LOG_INF("TTS", "Following to %s after %u highlight repaints", action.show == Show::Page ? "a page" : "a chapter",
            static_cast<unsigned>(repaints));
    // Many fast repaints leave ghosts (a shade more than an underline): this turn cleans the panel.
    if (repaints >= HIGHLIGHT_REPAINTS_BEFORE_CLEANUP) pagesUntilFullRefresh = 1;
    if (action.show == Show::Page) {
      if (section) section->currentPage = action.page;
    } else {
      clearDeferredReposition();
      currentSpineIndex = action.spine;
      nextPageNumber = 0;
      pendingOffsetJump = action.offset;
      section.reset();
    }
    requestUpdate();
    moved = true;
  } else if (action.repaintHighlight && readAloud.highlightStyle() != readaloud::HighlightStyle::Off) {
    moved = requestHighlightPaint(/*waitForSpeech=*/!action.jumped);
  }
  // The speech is past the end of a partial cache while the reader is far from it.
  if (action.extendBuild && section && !section->isBuilding() && section->isPartial() && buildViewportWidth > 0 &&
      !partialRebuildStartFailed && !bleturner::holdsHeap()) {
    if (!section->startBuild(SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight))) {
      partialRebuildStartFailed = true;
      LOG_ERR("TTS", "Could not extend the chapter build for read aloud");
    }
  }
  return moved;
}

// Render task, under its lock: the page on screen is the one the last full paint drew, in the same
// layout, with nothing over it. Then only the highlight differs.
bool EpubReaderActivity::canPaintHighlightOnly() const {
  if (!epub || !section || isAtEndOfBook() || overlay != Overlay::None || forcedRefreshPending ||
      pageBufferStale.load() || !renderer.hasFrameBuffer() || lastFullPaint.hasImages || showBookmarkMessage ||
      showDictionaryMessage || showFontDamagedMessage || showClippingMessage || buildPopupPending ||
      pendingScreenshot || pendingSyncSaveError || section->pageCount == 0) {
    return false;
  }
  return lastFullPaint.spine == currentSpineIndex && lastFullPaint.page == section->currentPage &&
         lastFullPaint.inverted == (SETTINGS.screenInverted != 0) &&
         lastFullPaint.layout ==
             readerRenderSpecSignature(SETTINGS.readerRenderSpec(buildViewportWidth, buildViewportHeight));
}

// Marks the words of the sentence being read: an underline under each line it covers, or a shade
// behind them. Called where the clipping highlights are drawn, before the page text.
void EpubReaderActivity::drawReadAloudHighlight(const Page& page, const int fontId, const int orientedMarginTop,
                                                const int orientedMarginLeft) const {
  const auto& mark = readAloud.highlight();
  const auto style = readAloud.highlightStyle();
  if (!mark.valid || style == readaloud::HighlightStyle::Off || mark.spine != currentSpineIndex) return;

  // The gray planes of the EEGO A4 start empty and take set bits for ink, the opposite of B/W.
  const bool grayPlane = BoardConfig::isEegoA4() && renderer.getRenderMode() != GfxRenderer::BW;
  const auto paint = [&](const int x, const int y, const int width, const int height) {
    if (grayPlane) {
      // Black needs both planes; a shade, the MSB plane only.
      const bool black = style == readaloud::HighlightStyle::Underline;
      if (!black && renderer.getRenderMode() != GfxRenderer::GRAYSCALE_MSB) return;
      for (int py = y; py < y + height; ++py) {
        for (int px = x; px < x + width; ++px) renderer.drawPixel(px, py, false);
      }
    } else if (style == readaloud::HighlightStyle::Underline) {
      renderer.fillRect(x, y, width, height, true);
    } else if (style == readaloud::HighlightStyle::ShadeDark) {
      renderer.fillRectDither(x, y, width, height, Color::DarkGray);
    } else {
      renderer.fillRectDither(x, y, width, height, Color::LightGray);
      if (style == readaloud::HighlightStyle::ShadeMedium) addMediumShadeDots(renderer, x, y, width, height);
    }
  };

  // The page shows this unit's highlight, or nothing of it when none of its words are on this page.
  readAloud.noteShown(mark.unit);

  constexpr int UNDERLINE_HEIGHT = 2;
  for (const auto& element : page.elements) {
    if (element->getTag() != TAG_PageLine) continue;
    const auto& line = static_cast<const PageLine&>(*element);
    const TextBlock* block = line.getBlock();
    if (!block || !block->valid()) continue;
    // The sentence's extent on this line, from its first word to its last, gaps included.
    bool covered = false;
    int left = 0;
    int right = 0;
    int top = 0;
    int bottom = 0;
    for (uint16_t i = 0; i < block->wordCount(); ++i) {
      const char* text = block->wordText(i);
      if (!clippingText::hasVisibleText(text)) continue;
      const auto range = block->wordSourceRange(i);
      if (range.start == UINT32_MAX || range.end <= mark.start || range.start >= mark.end) continue;
      const auto wordStyle = static_cast<EpdFontFamily::Style>(block->wordStyle(i) & ~EpdFontFamily::UNDERLINE);
      const int width = renderer.getTextAdvanceX(clippingWordFont(renderer, fontId, *block, i), block->laidOutWord(i),
                                                 wordStyle, block->getBlockStyle().characterSpacing);
      if (width <= 0) continue;
      const Rect rect = clippingWordRect(renderer, fontId, line, i, orientedMarginTop, orientedMarginLeft, width);
      if (rect.width <= 0) continue;
      if (!covered) {
        left = rect.x;
        right = rect.x + rect.width;
        top = rect.y;
        bottom = rect.y + rect.height;
        covered = true;
      } else {
        left = std::min(left, rect.x);
        right = std::max(right, rect.x + rect.width);
        top = std::min(top, rect.y);
        bottom = std::max(bottom, rect.y + rect.height);
      }
    }
    if (!covered) continue;
    if (style == readaloud::HighlightStyle::Underline) {
      paint(left, bottom - UNDERLINE_HEIGHT, right - left, UNDERLINE_HEIGHT);
    } else {
      paint(left, top, right - left, bottom - top);
    }
  }
}
#endif

// ---------------------------------------------------------------------------
// Toolbar reader menu
// ---------------------------------------------------------------------------

namespace {
constexpr StrId kTextRowNames[] = {StrId::STR_FONT, StrId::STR_FONT_SIZE, StrId::STR_LINE_SPACING,
                                   StrId::STR_PARA_ALIGNMENT, StrId::STR_FOCUS_READING};
constexpr int kTextRowCount = static_cast<int>(std::size(kTextRowNames));
}  // namespace

bool EpubReaderActivity::usesToolbarMenu() const {
  // Both board classes drive the same chrome: touch through the FreeInkUI tap
  // targets, buttons through the focused-tool pill and the panel cursor.
  return SETTINGS.readerMenuStyle == CrossPointSettings::READER_MENU_TOOLBAR;
}

std::string EpubReaderActivity::currentChapterTitle() const {
  if (!epub) return "";
  const int tocIndex = epub->getTocIndexForSpineIndex(currentSpineIndex);
  if (tocIndex != -1) {
    return epub->getTocItem(tocIndex).title;
  }
  return tr(STR_UNNAMED);
}

std::string EpubReaderActivity::textRowName(int row) const {
  return row >= 0 && row < kTextRowCount ? I18N.get(kTextRowNames[row]) : "";
}

std::string EpubReaderActivity::textRowValue(int row) const {
  static constexpr StrId kFamily[] = {StrId::STR_NOTO_SANS};
  switch (row) {
    case 0:
      if (SETTINGS.sdFontFamilyName[0] != '\0') return SETTINGS.sdFontFamilyName;
      return I18N.get(kFamily[SETTINGS.fontFamily % CrossPointSettings::FONT_FAMILY_COUNT]);
    case 1:
      return std::to_string(SETTINGS.fontPointSize) + " pt";
    case 2:
      return I18N.get(LINE_SPACING_IDS[SETTINGS.lineSpacing % CrossPointSettings::LINE_COMPRESSION_COUNT]);
    case 3:
      return I18N.get(ALIGNMENT_IDS[SETTINGS.paragraphAlignment % CrossPointSettings::PARAGRAPH_ALIGNMENT_COUNT]);
    default:
      return "";
  }
}

// Live apply: persist, re-paginate, and let renderBook() redraw the page with
// the open panel back on top -- the book itself is the preview.
void EpubReaderActivity::applyTextSettingLive() {
  applyReaderTextSettings();
  discardOverlayPage();  // the stored page is laid out with the old settings
  requestUpdate();
}

// One step through the point sizes the active family ships, clamped at both ends.
void EpubReaderActivity::stepFontSize(const int direction) {
  const auto sizes = readerFontPointSizes(&sdFontSystem.registry(), SETTINGS.sdFontFamilyName);
  if (sizes.empty()) return;
  const uint8_t cur = snapToNearestPointSize(sizes, SETTINGS.fontPointSize);
  const int idx = static_cast<int>(std::find(sizes.begin(), sizes.end(), cur) - sizes.begin());
  const int next = std::clamp(idx + direction, 0, static_cast<int>(sizes.size()) - 1);
  if (next == idx && sizes[next] == SETTINGS.fontPointSize) return;
  SETTINGS.fontPointSize = sizes[next];
  haptic_feedback::touchAction();
  applyTextSettingLive();
}

// Settings-style option pickers for the Text panel's enum rows. Every
// selection applies immediately to the page under the sheet.
void EpubReaderActivity::showTextRowPopup(const int row) {
  switch (row) {
    case 1: {
      // The point sizes the active family actually ships.
      const auto sizes = readerFontPointSizes(&sdFontSystem.registry(), SETTINGS.sdFontFamilyName);
      if (sizes.empty()) return;
      std::vector<std::string> labels;
      labels.reserve(sizes.size());
      for (const uint8_t size : sizes) labels.push_back(std::to_string(size) + " pt");
      const uint8_t cur = snapToNearestPointSize(sizes, SETTINGS.fontPointSize);
      const int curIdx = static_cast<int>(std::find(sizes.begin(), sizes.end(), cur) - sizes.begin());
      overlayPopup.show(StrId::STR_FONT_SIZE, labels, curIdx, [this, sizes](int idx) {
        if (idx < 0 || idx >= static_cast<int>(sizes.size())) return;
        SETTINGS.fontPointSize = sizes[idx];
        applyTextSettingLive();
      });
      break;
    }
    case 2:
      overlayPopup.show(StrId::STR_LINE_SPACING, LINE_SPACING_IDS, static_cast<int>(std::size(LINE_SPACING_IDS)),
                        SETTINGS.lineSpacing % CrossPointSettings::LINE_COMPRESSION_COUNT, [this](int idx) {
                          SETTINGS.lineSpacing = static_cast<uint8_t>(idx);
                          applyTextSettingLive();
                        });
      break;
    case 3:
      overlayPopup.show(StrId::STR_PARA_ALIGNMENT, ALIGNMENT_IDS, static_cast<int>(std::size(ALIGNMENT_IDS)),
                        SETTINGS.paragraphAlignment % CrossPointSettings::PARAGRAPH_ALIGNMENT_COUNT, [this](int idx) {
                          SETTINGS.paragraphAlignment = static_cast<uint8_t>(idx);
                          applyTextSettingLive();
                        });
      break;
    default:
      return;
  }
  paintOverlayPopup();
}

void EpubReaderActivity::discardOverlayPage() {
  if (!overlayPageStored) return;
  renderer.discardStoredBwBuffer();
  overlayPageStored = false;
}

// Push freshly painted overlay chrome. Where the panel supports it the refresh
// is fired deferred: the loop keeps polling input while the waveform runs, so
// the chrome answers taps and buttons the moment it is visible instead of only
// after a blocking displayBuffer() returns. Caller must hold the RenderLock.
void EpubReaderActivity::pushOverlayRefresh() {
  if (overlayGrayFrame) {
    // A gray frame is shown in one blocking call; nothing is left pending.
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    endOverlayGrayFrame();
    return;
  }
  if (renderer.supportsAsyncRefresh()) {
    renderer.displayBufferAsync(HalDisplay::FAST_REFRESH);
    overlayRefreshPending = true;
  } else {
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
  }
}

void EpubReaderActivity::endOverlayGrayFrame() {
#if CROSSPOINT_GRAY_UI
  if (overlayGrayFrame) renderer.endGrayFrame();
#endif
  overlayGrayFrame = false;
}

// Wait out a pending deferred overlay refresh and reseed the panel's
// differential baseline from the framebuffer: the shadow-free async path skips
// the post-refresh resync, so without this the next FAST diff would run
// against the frame from before the chrome and leave stale pixels on the
// glass. Caller must hold the RenderLock.
void EpubReaderActivity::settleOverlayRefresh() {
  if (!overlayRefreshPending) return;
  overlayRefreshPending = false;
  renderer.cleanupGrayscaleWithFrameBuffer();  // waits, then reseeds the baseline
}

void EpubReaderActivity::openOverlay(Overlay target) {
  mappedInput.resetHomeButtonInput();
  const Overlay previous = overlay;
  const uint32_t paintsBefore = overlayPaintsAfterRender.load();
  if (!toolbarUi) toolbarUi = std::make_unique<ReaderToolbarUi>(renderer);
  if (previous == Overlay::None) toolbarUi->begin();
  // Buttons show a cursor from the start; touch boards only once a button moves it.
  panelCursorShown = !mappedInput.hasTouch();
  switch (target) {
    case Overlay::Toolbar:
      focusedTool = 0;
      break;
    case Overlay::Contents: {
      RenderLock lock;
      panelIndex = currentTocIndex();
      // Fresh viewport opening on the current chapter, cursor shown or not.
      toolbarUi->nav().reset(panelIndex);
      toolbarUi->nav().top = panelIndex;
      break;
    }
    case Overlay::Text:
      panelIndex = 0;
      toolbarUi->nav().reset();
      break;
    case Overlay::More:
      panelIndex = 0;
      buildMoreActions();
      toolbarUi->nav().reset();
      break;
    default:
      break;
  }
  panelHoldJumped = false;
  // Publish the overlay only now that its state is set up: the render task
  // paints it as soon as it sees it open, and the early return below trusts
  // that paint.
  overlay = target;

  // The page is already on screen and still in the framebuffer, so paint the
  // chrome straight onto it and push one refresh. requestUpdate() would
  // re-render the whole page first: slow, and visibly wrong, since that repaint
  // lands before the overlay does.
  //
  // Refresh mode: FAST for every overlay paint, first open included. The AA
  // pass only grays glyph edges, and residue a FAST differential leaves under
  // the sheet has not shown in practice; it also self-heals on the
  // Xteink-class panels, whose close path re-renders the page. If text or
  // images ever visibly ghost through the chrome, restore a HALF cleanup on
  // the first open (see #2190 for the mechanism).
  if (section && !pageBufferStale) {
    // Serialize against the render task: renderBook may be mid-page (status
    // bar included) in the shared framebuffer, and painting the chrome from
    // the loop task at the same time interleaves the two frames.
    RenderLock lock;
    settleOverlayRefresh();
    if (previous == Overlay::None && overlayPaintsAfterRender.load() != paintsBefore) {
      // A page render was in flight: renderBook() finished it while this waited
      // for the lock, saw the overlay open, snapshotted the clean page and
      // painted the chrome. Doing it again here would snapshot the page with
      // the chrome on it and push a second refresh.
      return;
    }
    if (previous == Overlay::None) {
      // Snapshot the clean page so stepping back from a panel to the toolbar
      // (and closing, where supported) can restore it without a re-render.
      overlayPageStored = renderer.storeBwBuffer();
    } else if (overlayPageStored) {
      // Overlay -> overlay: wipe the previous chrome (toolbar header, sheet,
      // progress row) back to the clean page so none of it shows around or
      // through the new sheet; re-store for the next transition. No baseline
      // resync: the glass still shows the old chrome, and the differential
      // must keep diffing against it to erase it.
      renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
      overlayPageStored = renderer.storeBwBuffer();
    }
    renderOverlay();
    pushOverlayRefresh();
  } else {
    requestUpdate();  // no page in the framebuffer: renderBook() draws the overlay once it is
  }
}

// Xteink-class panels, and any page shown with grays, re-render to restore
// them; otherwise the B/W snapshot is restored.
void EpubReaderActivity::closeOverlayToPage() {
  mappedInput.resetHomeButtonInput();
  overlay = Overlay::None;
  overlayPopup.dismiss();  // an option picker cannot outlive its panel
  toolbarUi.reset();       // ~1 KB of interaction table + props, only needed while open
  if (BoardConfig::isEegoA4()) pagesUntilFullRefresh = 1;
  bool storedPageCurrent = true;
#if CROSSPOINT_TTS
  // Reading went on under the panel: the stored page may show an old highlight, or owe a clean.
  storedPageCurrent = !overlaySpeechMoved && !forcedRefreshPending;
  overlaySpeechMoved = false;
#endif
  // The snapshot is black and white only, so a page shown with grays (images,
  // anti-aliased text) is re-rendered to get them back.
  {
    RenderLock lock;  // the render task shares the framebuffer and the snapshot
    if (!xteinkClassPanel() && overlayPageStored && storedPageCurrent && !pageShownWithGrays) {
    settleOverlayRefresh();
    // No baseline resync: the glass shows the chrome, and erasing it needs
    // the differential to keep diffing against the last pushed frame.
    renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
      overlayPageStored = false;
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
      return;
    }
    discardOverlayPage();
  }
  requestUpdate();  // redraw the clean page
}

void EpubReaderActivity::renderOverlay() {
  if (!epub || !section || !toolbarUi) return;
#if CROSSPOINT_GRAY_UI
  // The page under the chrome stays as the framebuffer has it; only what is
  // drawn from here on has its levels recorded.
  if (!overlayGrayFrame) overlayGrayFrame = renderer.beginGrayFrame();
#endif

  ReaderToolbarUi::Model model;
  // The toolbar's tool pill is the button-navigation cursor: tap-first (same
  // convention as the panel lists), it only shows once a button has moved it.
  // Panels override below: there the pill marks the open panel on every board.
  model.activeTool = (overlay == Overlay::Toolbar && !panelCursorShown) ? -1 : focusedTool;
  // Strings the model points at live here until render() returns.
  std::string chapterTitle, pageInfo;

  if (overlay == Overlay::Toolbar) {
    chapterTitle = currentChapterTitle();
    const int pageCount = section->estimatedTotalPages();
    const int percent = pageEndPercent();
    pageInfo = std::to_string(section->currentPage + 1) + "/" + std::to_string(pageCount) + "   " +
               std::to_string(percent) + "%";
    model.chapterTitle = chapterTitle.c_str();
    model.pageInfo = pageInfo.c_str();
    model.progressPermille = percent * 10;
    toolbarUi->setModel(model);
    toolbarUi->render();
    return;
  }

  // Panels (Contents / Text / More): a bottom sheet over the page.
  model.panel = true;
  if (!mappedInput.hasTouch()) {
    model.denseRows = true;
  }
  // Tap-first: the cursor is only drawn once a button has moved it, so a
  // tapped row does not stay inverted after its action.
  model.selectedIndex = panelCursorShown ? panelIndex : -1;
  if (overlay == Overlay::Contents) {
    model.panelTitle = tr(STR_TOOL_CONTENTS);
    model.itemCount = epub->getTocItemsCount();
    model.rowText = [this](int i) {
      const auto item = epub->getTocItem(i);
      const int depth = item.level > 1 ? (item.level - 1) * 2 : 0;
      return std::string(depth, ' ') + item.title;
    };
  } else if (overlay == Overlay::Text) {
    model.panelTitle = tr(STR_TOOL_TEXT);
    model.itemCount = kTextRowCount;
    model.rowText = [this](int i) { return textRowName(i); };
    model.rowValue = [this](int i) { return textRowValue(i); };
    model.rowCheckbox = [](void*, int i, freeink::ui::ListItem& item) {
      if (i == 4) GUI.setCheckboxRow(item, SETTINGS.focusReadingEnabled);
    };
  } else {
    model.panelTitle = tr(STR_TOOL_MORE);
    model.itemCount = static_cast<int>(moreItems.size());
    model.rowText = [this](int i) { return moreRowName(i); };
    model.rowValue = [this](int i) { return moreRowValue(i); };
    model.rowCheckboxContext = this;
    model.rowCheckbox = [](void* ctx, int i, freeink::ui::ListItem& item) {
      const auto* self = static_cast<EpubReaderActivity*>(ctx);
      using MA = EpubReaderMenuActivity::MenuAction;
      const auto action = self->moreItems[i].action;
      if (action == MA::NIGHT_MODE) GUI.setCheckboxRow(item, SETTINGS.screenInverted);
      if (action == MA::STATUS_BAR_TOGGLE) GUI.setCheckboxRow(item, SETTINGS.readerStatusBar.enabled);
      if (action == MA::BLUETOOTH) GUI.setCheckboxRow(item, SETTINGS.ble.enabled);
      if (action == MA::FRONTLIGHT) GUI.setCheckboxRow(item, Frontlight.isOn());
    };
  }
  toolbarUi->setModel(model);
  toolbarUi->render();
}

void EpubReaderActivity::handleOverlayInput() {
  if (!toolbarUi) return;

  // A modal option picker over the panel owns all input while open.
  if (overlayPopup.isActive()) {
    overlayPopup.handleInput(mappedInput, [this] {
      if (overlayPopup.isActive()) {
        paintOverlayPopup();  // highlight moved
        return;
      }
      // Dismissed or selected: erase the dialog -- clean page back, then the
      // panel over it (the dialog can overhang the sheet onto the page).
      RenderLock lock;
      settleOverlayRefresh();
      if (overlayPageStored) {
        renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
        overlayPageStored = renderer.storeBwBuffer();
        renderOverlay();
        pushOverlayRefresh();
      } else {
        requestUpdate();
      }
    });
    return;
  }
  const auto fastRedraw = [this] {
    RenderLock lock;  // the render task shares the framebuffer
    settleOverlayRefresh();
    renderOverlay();
    pushOverlayRefresh();
  };

  // Jump to another spine item (chapter scrub). The overlay stays up and is
  // re-drawn over the new page by renderBook().
  const auto gotoSpine = [this](int target) {
    const int spineCount = epub->getSpineItemsCount();
    target = std::clamp(target, 0, spineCount - 1);
    if (target != currentSpineIndex) {
      RenderLock lock;
      clearDeferredReposition();
      nextPageNumber = 0;
      currentSpineIndex = target;
      section.reset();
    }
    requestUpdate();
  };
  const auto toolOverlay = [](int tool) {
    return tool == 0 ? Overlay::Contents : (tool == 1 ? Overlay::Text : Overlay::More);
  };

  // Touch first: FreeInkUI routes the frame against the tap targets the last
  // render registered and hands back the action it mapped to.
  const auto routed = toolbarUi->route(mappedInput);

  // --- Toolbar ---
  if (overlay == Overlay::Toolbar) {
    switch (routed.event) {
      case ReaderToolbarUi::Event::Dismiss:
        closeOverlayToPage();
        return;
      case ReaderToolbarUi::Event::Tool:
        focusedTool = routed.value;
        openOverlay(toolOverlay(focusedTool));
        return;
      case ReaderToolbarUi::Event::PrevChapter:
        gotoSpine(currentSpineIndex - 1);
        return;
      case ReaderToolbarUi::Event::NextChapter:
        gotoSpine(currentSpineIndex + 1);
        return;
      case ReaderToolbarUi::Event::Scrub:
        gotoSpine(static_cast<int>((static_cast<float>(routed.permille) / 1000.0f) *
                                       static_cast<float>(epub->getSpineItemsCount() - 1) +
                                   0.5f));
        return;
      default:
        break;
    }
    if (routed.routed) return;  // a touch frame the chrome consumed (or dead space)

    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      closeOverlayToPage();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
      focusedTool = (focusedTool + 2) % 3;
      panelCursorShown = true;
      fastRedraw();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
      focusedTool = (focusedTool + 1) % 3;
      panelCursorShown = true;
      fastRedraw();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      openOverlay(toolOverlay(focusedTool));
      return;
    }
    const bool prev = mappedInput.wasReleased(MappedInputManager::Button::Up);
    const bool next = mappedInput.wasReleased(MappedInputManager::Button::Down);
    if (prev || next) {
      gotoSpine(currentSpineIndex + (next ? 1 : -1));
    }
    return;
  }

  // --- Panels (Contents / Text / More) ---
  const int count = overlay == Overlay::Contents ? epub->getTocItemsCount()
                    : overlay == Overlay::Text   ? kTextRowCount
                                                 : static_cast<int>(moreItems.size());
  const int pageRows = std::max(1, toolbarUi->visibleRows());

  // Activate the highlighted row: change a value / jump to a chapter / run an
  // action. Shared by the Confirm button and a row tap.
  const auto activateRow = [this, count, &fastRedraw] {
    if (panelIndex < 0 || panelIndex >= count) return;
    if (overlay == Overlay::Text) {
      if (panelIndex == 0) {
        // Full font picker (built-in + SD fonts, live preview) -- the same
        // screen Settings uses; a popup cannot scroll a long font list.
        overlay = Overlay::None;
        overlayPopup.dismiss();
        discardOverlayPage();
        {
          RenderLock lock;  // the picker paints the framebuffer next
          settleOverlayRefresh();
        }
        startActivityForResult(std::make_unique<TextSettingsActivity>(renderer, mappedInput, &sdFontSystem.registry(),
                                                                      TextSettingsActivity::Tab::Family),
                               [this](const ActivityResult&) {
                                 applyReaderTextSettings();
                                 overlay = Overlay::Text;  // back to the Text panel
                                 panelIndex = 0;
                                 if (toolbarUi) toolbarUi->begin();  // the picker drew its own FUI screen
                                 requestUpdate();                    // re-render page + Text panel
                               });
      } else if (panelIndex == 4) {
        // Focus Reading is a genuine on/off: a tap toggles and applies live.
        SETTINGS.focusReadingEnabled = SETTINGS.focusReadingEnabled ? 0 : 1;
        applyTextSettingLive();
      } else {
        // Enum rows open the Settings-style option picker.
        showTextRowPopup(panelIndex);
      }
    } else if (overlay == Overlay::Contents) {
      const auto item = epub->getTocItem(panelIndex);
      if (item.spineIndex != -1) {
        RenderLock lock;
        clearDeferredReposition();
        currentSpineIndex = item.spineIndex;
        pendingAnchor = item.anchor;
        nextPageNumber = 0;
        section.reset();
      }
      overlay = Overlay::None;
      discardOverlayPage();
      requestUpdate();
    } else if (overlay == Overlay::More) {
      activateMoreRow(panelIndex);
    }
  };

  // Steps up to the toolbar -- the Back button and a tap on the page above
  // the sheet.
  const auto dismissPanel = [this, &fastRedraw] {
    overlay = Overlay::Toolbar;
    // Restore the snapshotted page under the toolbar instead of re-rendering
    // it (2+ refreshes -> one FAST). Re-store right away so another panel
    // round-trip can restore again.
    if (overlayPageStored) {
      {
        RenderLock lock;  // the render task shares the framebuffer
        settleOverlayRefresh();
        // No baseline resync: the glass shows the panel, and erasing it needs
        // the differential to keep diffing against the last pushed frame.
        renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
        overlayPageStored = renderer.storeBwBuffer();
      }
      fastRedraw();  // takes its own RenderLock
      return;
    }
    requestUpdate();
  };

  // Pages the list by one screen of rows through the nav (measured page size,
  // no-op at the ends). A shown cursor rides along so the buttons continue
  // from what is visible; on touch boards only the viewport moves.
  const auto pageList = [this, count, pageRows, &fastRedraw](int direction) {
    if (count <= 0) return;
    const bool moved = toolbarUi->nav().scrollBy(direction * pageRows, count);
    if (panelCursorShown) {
      panelIndex = std::clamp(panelIndex + direction * pageRows, 0, count - 1);
      fastRedraw();
      return;
    }
    if (moved) fastRedraw();
  };

  switch (routed.event) {
    case ReaderToolbarUi::Event::Dismiss:
      dismissPanel();
      return;
    case ReaderToolbarUi::Event::Tool: {
      // Sheet-bottom tool switcher: hop straight to another panel.
      const Overlay target = toolOverlay(routed.value);
      if (target != overlay) {
        focusedTool = routed.value;
        openOverlay(target);
      }
      return;
    }
    case ReaderToolbarUi::Event::Row:
      // A tap on the right-edge strip pages the sheet instead (upper half =
      // previous page, lower half = next): swipes are unreliable on etched
      // glass, and a long contents list needs a fast way through.
      if (routed.x >= renderer.getScreenWidth() - 44) {
        pageList(routed.y >= renderer.getScreenHeight() - (renderer.getScreenHeight() * 62) / 200 ? 1 : -1);
        return;
      }
      panelIndex = routed.value;
      panelCursorShown = false;
      activateRow();
      return;
    default:
      break;
  }
  // Swipe up/down pages the list. Checked before the routed-frame return:
  // FUI routes every touch frame over the sheet, so a swipe's frames count as
  // routed (without dispatching -- too much travel for a tap) and the gesture
  // would otherwise never be seen.
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up || swipe == MappedInputManager::SwipeDir::Down) {
    pageList(swipe == MappedInputManager::SwipeDir::Up ? 1 : -1);
    return;
  }
  if (routed.routed) return;  // consumed by the chrome (title band, dead space)

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    dismissPanel();
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateRow();
    return;
  }

  // Up/Down (side) and Left/Right (front) move the cursor: a tap steps one
  // row, holding past PANEL_HOLD_MS jumps PANEL_HOLD_STEP rows in one go, which
  // is how you cross a hundreds-of-chapters contents list without a press per
  // row. The jump fires once on the hold and swallows the release that ends it,
  // so it never doubles up with the tap step.
  if (count > 0) {
    const bool up = mappedInput.isPressed(MappedInputManager::Button::Up) ||
                    mappedInput.isPressed(MappedInputManager::Button::Left);
    const bool down = mappedInput.isPressed(MappedInputManager::Button::Down) ||
                      mappedInput.isPressed(MappedInputManager::Button::Right);
    if (!panelHoldJumped && (up || down) && mappedInput.getHeldTime() >= PANEL_HOLD_MS) {
      const int step = down ? PANEL_HOLD_STEP : -PANEL_HOLD_STEP;
      panelIndex = std::clamp(panelIndex + step, 0, count - 1);
      panelHoldJumped = true;
      panelCursorShown = true;
      fastRedraw();
      return;
    }

    const bool releasedUp = mappedInput.wasReleased(MappedInputManager::Button::Up) ||
                            mappedInput.wasReleased(MappedInputManager::Button::Left);
    const bool releasedDown = mappedInput.wasReleased(MappedInputManager::Button::Down) ||
                              mappedInput.wasReleased(MappedInputManager::Button::Right);
    if (releasedUp || releasedDown) {
      if (!panelHoldJumped) {
        panelIndex = releasedUp ? ButtonNavigator::previousIndex(panelIndex, count)
                                : ButtonNavigator::nextIndex(panelIndex, count);
        panelCursorShown = true;
        fastRedraw();
      }
      panelHoldJumped = false;
    }
  }
}

// First paint of the option picker over the panel (and highlight repaints).
// The dialog draws over the current framebuffer without clearing; erasing it
// on dismissal is the popup gate's restore in handleOverlayInput().
void EpubReaderActivity::paintOverlayPopup() {
  RenderLock lock;
  settleOverlayRefresh();
#if CROSSPOINT_GRAY_UI
  if (!overlayGrayFrame) overlayGrayFrame = renderer.beginGrayFrame();
#endif
  overlayPopup.render(renderer);
  pushOverlayRefresh();
}

void EpubReaderActivity::applyReaderTextSettings() {
  {
    RenderLock lock;
    if (section) {
      rememberCurrentContentOffset();
      cachedSpineIndex = currentSpineIndex;
      cachedChapterTotalPageCount = section->pageCount;
      nextPageNumber = section->currentPage;
    }
    // Release the old parser and page table before settings serialization needs heap.
    section.reset();  // force re-pagination with the new settings
  }
  SETTINGS.saveToFile();
  // (Re)load or unload the selected SD-card font for the current family/size.
  // The reader otherwise only loads SD fonts on book open, so without this an
  // in-reader font change wouldn't take effect until re-opening the book.
  // Locked because the render task can load or unload SD font variants too.
  RenderLock lock;
  sdFontSystem.ensureLoaded(renderer);
}

// The More panel carries everything the classic list menu offers except the
// two entries that have their own tool (chapters -> Contents, text -> Text).
void EpubReaderActivity::buildMoreActions() {
  using MA = EpubReaderMenuActivity::MenuAction;
#if CROSSPOINT_TTS
  moreReadAloudKey = EpubReaderMenuActivity::readAloudRowsKey();
#endif
  EpubReaderMenuActivity::buildMenuItems(moreItems, !currentPageFootnotes.empty(), !cachedBookmarks.empty(),
                                         CLIPPINGS.hasClippings()
#if CROSSPOINT_TTS
                                             ,
                                         readAloudMenuState()
#endif
  );
  moreItems.erase(std::remove_if(moreItems.begin(), moreItems.end(),
                                 [](const auto& item) {
                                   return item.action == MA::SELECT_CHAPTER || item.action == MA::TEXT_SETTINGS;
                                 }),
                  moreItems.end());
}

std::string EpubReaderActivity::moreRowName(int row) const {
  return row >= 0 && row < static_cast<int>(moreItems.size()) ? I18N.get(moreItems[row].labelId) : "";
}

std::string EpubReaderActivity::moreRowValue(int row) const {
  using MA = EpubReaderMenuActivity::MenuAction;
  if (row < 0 || row >= static_cast<int>(moreItems.size())) return "";
  switch (moreItems[row].action) {
    case MA::ROTATE_SCREEN:
      return SETTINGS.autoRotate && halTiltSensor.isAvailable()
                 ? I18N.get(StrId::STR_AUTO_ROTATION)
                 : I18N.get(ORIENTATION_IDS[SETTINGS.orientation % CrossPointSettings::ORIENTATION_COUNT]);
    case MA::AUTO_PAGE_TURN:
      return (autoTurnOption == 0 || autoTurnOption >= static_cast<int>(std::size(PAGE_TURN_RATES)))
                 ? std::string(tr(STR_STATE_OFF))
                 : std::to_string(PAGE_TURN_RATES[autoTurnOption]);
#if CROSSPOINT_TTS
    case MA::READ_ALOUD_PANEL:
    case MA::READ_ALONG_PANEL:
      return EpubReaderMenuActivity::readAloudRowValue(moreItems[row].action, moreReadAloudKey.load());
#endif
    default:
      return "";
  }
}

void EpubReaderActivity::activateMoreRow(int row) {
  using MA = EpubReaderMenuActivity::MenuAction;
  if (row < 0 || row >= static_cast<int>(moreItems.size())) return;
  {
    RenderLock lock;  // several actions launch screens that paint the framebuffer
    settleOverlayRefresh();
  }
  const auto action = moreItems[row].action;
  // In-place toggles keep the panel open and re-render the page beneath it.
  switch (action) {
    case MA::ROTATE_SCREEN: {
      static constexpr StrId kOrientIds[] = {StrId::STR_PORTRAIT, StrId::STR_LANDSCAPE_CW,
                                             StrId::STR_ORIENTATION_INVERTED, StrId::STR_LANDSCAPE_CCW,
                                             StrId::STR_AUTO_ROTATION};
      static_assert(std::size(kOrientIds) == CrossPointSettings::ORIENTATION_COUNT + 1, "orientation options");
      overlayPopup.show(StrId::STR_ORIENTATION, kOrientIds,
                        static_cast<int>(std::size(kOrientIds)) - (halTiltSensor.isAvailable() ? 0 : 1),
                        SETTINGS.autoRotate && halTiltSensor.isAvailable()
                            ? CrossPointSettings::ORIENTATION_COUNT
                            : SETTINGS.orientation % CrossPointSettings::ORIENTATION_COUNT,
                        [this](int idx) {
                          if (idx == CrossPointSettings::ORIENTATION_COUNT) {
                            if (!SETTINGS.autoRotate) {
                              SETTINGS.autoRotate = 1;
                              SETTINGS.saveToFile();
                            }
                            return;
                          }
                          if (idx == SETTINGS.orientation && !SETTINGS.autoRotate) return;
                          applyOrientation(static_cast<uint8_t>(idx));
                          // The stored page is laid out for the old orientation.
                          discardOverlayPage();
                          requestUpdate();
                        });
      paintOverlayPopup();
      return;
    }
    case MA::AUTO_PAGE_TURN: {
      std::vector<std::string> labels;
      labels.reserve(std::size(PAGE_TURN_RATES));
      labels.emplace_back(tr(STR_STATE_OFF));
      for (size_t i = 1; i < std::size(PAGE_TURN_RATES); ++i) labels.push_back(std::to_string(PAGE_TURN_RATES[i]));
      overlayPopup.show(StrId::STR_AUTO_TURN_PAGES_PER_MIN, labels, autoTurnOption, [this](int idx) {
        autoTurnOption = idx;
        toggleAutoPageTurn(static_cast<uint8_t>(idx));
      });
      paintOverlayPopup();
      return;
    }
    case MA::BLUETOOTH:
      EpubReaderMenuActivity::toggleBluetooth();
      {
        RenderLock lock;
        renderOverlay();
        pushOverlayRefresh();
      }
      return;
    case MA::STATUS_BAR_TOGGLE:
      SETTINGS.readerStatusBar.enabled = !SETTINGS.readerStatusBar.enabled;
      SETTINGS.saveToFile();
      discardOverlayPage();
      requestUpdate();
      return;
    case MA::NIGHT_MODE:
      SETTINGS.screenInverted = SETTINGS.screenInverted == 0 ? 1 : 0;
      SETTINGS.saveToFile();
      discardOverlayPage();
      requestUpdate();
      return;
    case MA::FRONTLIGHT: {
      const bool lightOn = !Frontlight.isOn();
      Frontlight.setOn(lightOn);
      SETTINGS.frontlightOn = lightOn ? 1 : 0;
      SETTINGS.saveToFile();
      {
        RenderLock lock;  // the render task shares the framebuffer
        renderOverlay();
        renderer.displayBuffer(HalDisplay::FAST_REFRESH);
        endOverlayGrayFrame();
      }
      return;
    }
    default:
      break;
  }
  // Leaf actions open their own screen / perform the action; close the overlay first.
  overlay = Overlay::None;
  if (action == MA::GO_TO_PERCENT && overlayPageStored) {
    // The percent dialog is a popup over the current frame: wipe the toolbar
    // chrome back to the clean page first so the dialog draws over the page,
    // not the sheet. No refresh push — the dialog's first frame carries it.
    RenderLock lock;
    settleOverlayRefresh();
    renderer.restoreBwBuffer(/*resyncPanelBaseline=*/false);
    overlayPageStored = false;
  } else {
    discardOverlayPage();
  }
  onReaderMenuConfirm(action);
  // Child screens re-render the reader on Pop; GO_HOME/DELETE_CACHE leave the
  // reader entirely. In-place actions would otherwise leave the closed panel
  // on screen.
  if (action != MA::GO_HOME && action != MA::DELETE_CACHE) requestUpdate();
}

void EpubReaderActivity::navigateToHref(const std::string& hrefStr, const bool savePosition) {
  if (!epub) return;

  std::string anchor;
  const auto hashPos = hrefStr.find('#');
  if (hashPos != std::string::npos && hashPos + 1 < hrefStr.size()) {
    anchor = hrefStr.substr(hashPos + 1);
  }

  bool sameFile = !hrefStr.empty() && hrefStr[0] == '#';
  int targetSpineIndex = sameFile ? currentSpineIndex : epub->resolveHrefToSpineIndex(hrefStr);

  if (targetSpineIndex < 0) {
    LOG_DBG("ERS", "Could not resolve href: %s", hrefStr.c_str());
    return;
  }

  if (savePosition) {
    // Full: drop the oldest entry so Back always returns from the newest jump.
    if (footnoteDepth == MAX_FOOTNOTE_DEPTH) {
      std::copy(savedPositions + 1, savedPositions + MAX_FOOTNOTE_DEPTH, savedPositions);
      footnoteDepth--;
    }
    // A child screen (menu, footnote list) may have released the section;
    // nextPageNumber then holds the page it was on.
    const int page = section ? section->currentPage : nextPageNumber;
    savedPositions[footnoteDepth] = {currentSpineIndex, page};
    footnoteDepth++;
    LOG_DBG("ERS", "Saved position [%d]: spine %d, page %d", footnoteDepth, currentSpineIndex, page);
  }

  {
    RenderLock lock;
    clearDeferredReposition();
    pendingAnchor = std::move(anchor);
    currentSpineIndex = targetSpineIndex;
    nextPageNumber = 0;
    section.reset();
  }
  requestUpdate();
  LOG_DBG("ERS", "Navigated to spine %d for href: %s", targetSpineIndex, hrefStr.c_str());
}

void EpubReaderActivity::saveLinkStack() const {
  // [depth] then depth x (spine u16 LE, page u16 LE)
  uint8_t data[1 + MAX_FOOTNOTE_DEPTH * 4];
  size_t size = 0;
  data[size++] = static_cast<uint8_t>(footnoteDepth);
  for (int i = 0; i < footnoteDepth; i++) {
    const SavedPosition& pos = savedPositions[i];
    data[size++] = pos.spineIndex & 0xFF;
    data[size++] = (pos.spineIndex >> 8) & 0xFF;
    data[size++] = pos.pageNumber & 0xFF;
    data[size++] = (pos.pageNumber >> 8) & 0xFF;
  }
  HalFile f;
  if (!Storage.openFileForWrite("ERS", epub->getCachePath() + "/links.bin", f)) return;
  if (f.write(data, size) != size) LOG_ERR("ERS", "Failed to write link stack");
}

void EpubReaderActivity::loadLinkStack() {
  const std::string path = epub->getCachePath() + "/links.bin";
  if (!Storage.exists(path.c_str())) return;
  {
    HalFile f;
    uint8_t data[1 + MAX_FOOTNOTE_DEPTH * 4];
    if (Storage.openFileForRead("ERS", path, f)) {
      const int size = f.read(data, sizeof(data));
      const int depth = size > 0 ? data[0] : 0;
      if (depth >= 1 && depth <= MAX_FOOTNOTE_DEPTH && size == 1 + depth * 4) {
        const int spineCount = epub->getSpineItemsCount();
        bool valid = true;
        for (int i = 0; i < depth; i++) {
          const uint8_t* p = data + 1 + i * 4;
          savedPositions[i] = {p[0] | (p[1] << 8), p[2] | (p[3] << 8)};
          valid = valid && savedPositions[i].spineIndex < spineCount;
        }
        if (valid) {
          footnoteDepth = depth;
          LOG_DBG("ERS", "Loaded link stack, depth %d", depth);
        }
      }
    }
  }
  // Consumed once: a later exit rewrites it, and an unclean shutdown must not
  // resurrect a stale stack.
  Storage.remove(path.c_str());
}

void EpubReaderActivity::restoreSavedPosition() {
  if (footnoteDepth <= 0) return;
  footnoteDepth--;
  const auto& pos = savedPositions[footnoteDepth];
  LOG_DBG("ERS", "Restoring position [%d]: spine %d, page %d", footnoteDepth, pos.spineIndex, pos.pageNumber);

  {
    RenderLock lock;
    clearDeferredReposition();
    currentSpineIndex = pos.spineIndex;
    nextPageNumber = pos.pageNumber;
    section.reset();
  }
  requestUpdate();
}

void EpubReaderActivity::loadCachedBookmarks() {
  cachedBookmarks.clear();
  if (!epub) {
    currentPageBookmarked = false;
    return;
  }

  BookmarkFile::load(epub->getPath(), cachedBookmarks);
  updateBookmarkFlag();
}

void EpubReaderActivity::addBookmark() {
  if (!epub) return;
  int currentPage;
  int pageCount;
  CrossPointPosition position;
  bool removing;
  std::string pageText;
  std::optional<uint32_t> offset;
  {
    // The render task can reset section, so check it and read it under one lock.
    RenderLock lock;
    if (!section) return;
    pageCount = section->estimatedTotalPages();
    currentPage = section->currentPage;
    position = getCurrentPosition();
    const ProgressRange pageRange = getPageProgressRange(epub, currentSpineIndex, currentPage, pageCount);
    const size_t bookmarkCountBeforeToggle = cachedBookmarks.size();
    cachedBookmarks.erase(std::remove_if(cachedBookmarks.begin(), cachedBookmarks.end(),
                                         [&](const BookmarkEntry& b) {
                                           return bookmarkMatchesProgress(b, currentSpineIndex, currentPage, pageCount,
                                                                          pageRange);
                                         }),
                          cachedBookmarks.end());
    removing = cachedBookmarks.size() != bookmarkCountBeforeToggle;
    if (!removing) {
      if (currentPage >= 0 && currentPage < pageCount) {
        pageText = section->getTextFromSectionFile();
      }
      offset = currentPageVisibleOffset.has_value() ? currentPageVisibleOffset
               : (currentPage >= 0 && currentPage < section->pageCount)
                   ? section->getVisibleTextOffsetForPage(static_cast<uint16_t>(currentPage))
                   : std::nullopt;
    }
  }
  LOG_DBG("ERS", "Toggle bookmark at spine %d, page %d", currentSpineIndex, currentPage);

  if (removing) {
    bookmarkRemoved = true;
    currentPageBookmarked = false;
  } else {
    const SavedProgressPosition progress = ProgressMapper::toSavedProgress(epub, position);
    BookmarkEntry entry;
    entry.percentage = progress.percentage;
    entry.xpath = progress.xpath;
    entry.summary = BookmarkUtil::sanitizeBookmarkSummary(pageText);
    entry.computedSpineIndex = currentSpineIndex;
    entry.computedChapterPageCount = pageCount;
    entry.computedChapterProgress = currentPage;
    if (offset.has_value()) {
      entry.visibleTextOffset = *offset;
      entry.hasVisibleTextOffset = true;
    }
    {
      RenderLock lock;  // the render task reads cachedBookmarks
      cachedBookmarks.insert(cachedBookmarks.begin(), std::move(entry));
    }
    bookmarkRemoved = false;
    currentPageBookmarked = true;
  }

  if (!BookmarkFile::save(epub->getPath(), cachedBookmarks)) {
    LOG_ERR("ERS", "Failed to save bookmarks");
  }
  showBookmarkMessage = true;
  bookmarkMessageTime = millis();
  requestUpdate();
}

void EpubReaderActivity::updateBookmarkFlag() {
  if (!section || !epub || cachedBookmarks.empty()) {
    currentPageBookmarked = false;
    return;
  }
  const int pageCount = section->estimatedTotalPages();
  const ProgressRange pageRange = getPageProgressRange(epub, currentSpineIndex, section->currentPage, pageCount);
  currentPageBookmarked = std::any_of(cachedBookmarks.begin(), cachedBookmarks.end(), [&](const BookmarkEntry& b) {
    return bookmarkMatchesProgress(b, currentSpineIndex, section->currentPage, pageCount, pageRange);
  });
}

ScreenshotInfo EpubReaderActivity::getScreenshotInfo() const {
  ScreenshotInfo info;
  info.readerType = ScreenshotInfo::ReaderType::Epub;
  if (epub) {
    snprintf(info.title, sizeof(info.title), "%s", epub->getTitle().c_str());
    info.spineIndex = currentSpineIndex;
  }
  // With the section released (reader left from the chapter list), the saved position stands in.
  const ChapterPosition position = chapterPosition();
  if (section || position.hasTotal()) {
    info.currentPage = position.displayPage();
    info.totalPages = position.totalPages;
    if (epub && epub->getBookSize() > 0 && position.hasTotal()) {
      info.progressPercent = bookPercentFor(position);
      // 100 only on the last page of a fully laid-out chapter: rounding must not
      // report a long book finished early. Without the section that is unknown.
      const bool lastPage = section && currentSpineIndex == epub->getSpineItemsCount() - 1 && !section->isBuilding() &&
                            !section->isPartial() && position.displayPage() >= position.totalPages;
      const float chapterEnd = static_cast<float>(position.displayPage()) / static_cast<float>(position.totalPages);
      const int endPct = static_cast<int>(epub->calculateProgress(currentSpineIndex, chapterEnd) * 100.0f);
      info.endProgressPercent = lastPage ? 100 : std::clamp(endPct, 0, 99);
    }
  }
  if (isAtEndOfBook()) info.endProgressPercent = 100;
  return info;
}

bool EpubReaderActivity::onLastPageOfBook() const {
  if (!epub || !section || section->isBuilding() || section->isPartial()) return false;
  const int total = section->estimatedTotalPages();
  return currentSpineIndex == epub->getSpineItemsCount() - 1 && total > 0 && section->currentPage >= total - 1;
}

int EpubReaderActivity::pageEndPercent() const {
  if (!epub || !section) return 0;
  const int total = section->estimatedTotalPages();
  const float chapterEnd =
      total > 0 ? std::clamp(static_cast<float>(section->currentPage + 1) / static_cast<float>(total), 0.0f, 1.0f)
                : 0.0f;
  // Rounding must not report a book finished before its last page.
  if (onLastPageOfBook()) return 100;
  return std::clamp(static_cast<int>(epub->calculateProgress(currentSpineIndex, chapterEnd) * 100.0f + 0.5f), 0, 99);
}

int EpubReaderActivity::getProgressBasisPoints() const {
  if (isAtEndOfBook()) return 10000;
  if (!epub || !section || epub->getBookSize() == 0) return getProgressPercent() * 100;
  const int totalPages = section->estimatedTotalPages();
  if (totalPages <= 0) return getProgressPercent() * 100;
  if (onLastPageOfBook()) return 10000;
  const float chapterProgress = static_cast<float>(section->currentPage) / static_cast<float>(totalPages);
  const int basisPoints =
      static_cast<int>(epub->calculateProgress(currentSpineIndex, chapterProgress) * 10000.0f + 0.5f);
  return std::clamp(basisPoints, 0, 9999);
}

CrossPointPosition EpubReaderActivity::getCurrentPosition() const {
  const int currentPage = section ? section->currentPage : nextPageNumber;
  const int totalPages = section ? section->estimatedTotalPages() : cachedChapterTotalPageCount;
  std::optional<uint16_t> paragraphIndex;
  if (section && currentPage >= 0 && currentPage < section->pageCount) {
    const uint16_t paragraphPage =
        currentPage > 0 ? static_cast<uint16_t>(currentPage - 1) : static_cast<uint16_t>(currentPage);
    if (const auto pIdx = section->getParagraphIndexForPage(paragraphPage)) {
      paragraphIndex = *pIdx;
    }
  }

  CrossPointPosition localPos = {currentSpineIndex, currentPage, totalPages};
  localPos.hasResolvedSpineIndex = true;
  localPos.hasMappedPage = true;
  if (section && currentPage >= 0 && currentPage < section->pageCount) {
    if (const auto offset = section->getVisibleTextOffsetForPage(static_cast<uint16_t>(currentPage))) {
      localPos.visibleTextOffset = *offset;
      localPos.hasVisibleTextOffset = true;
    }
  }
  if (paragraphIndex.has_value()) {
    localPos.paragraphIndex = *paragraphIndex;
    localPos.hasParagraphIndex = true;
  }
  return localPos;
}
