#pragma once


#include <BoardConfig.h>
#include <Epub.h>
#include <Epub/FootnoteEntry.h>
#include <Epub/PageLink.h>
#include <Epub/Section.h>
#include <HalMemory.h>

#include <atomic>
#include <memory>
#include <optional>
#include <vector>

#include "BookmarkEntry.h"
#include "ChapterPosition.h"
#include "ClipSelectionActivity.h"
#include "EpubReaderMenuActivity.h"
#include "LinkNoteTitle.h"
#include "ProgressMapper.h"
#include "ReaderActivity.h"
#include "ReaderToolbarUi.h"
#include "components/OptionPopup.h"
#include "components/ReaderStatusBar.h"
#if CROSSPOINT_TTS
#include <PaintGate.h>
#include <ShadeOwed.h>
#include <SyncWatch.h>

#include "FeatureReader.h"
#endif

class EpubReaderActivity final : public ReaderActivity {
#ifdef BOARD_HAS_PSRAM
  // Reused for this reader's lifetime; never consumes internal RAM.
  HalMemory::PsramBuffer grayPlanes;
  size_t grayPlaneCapacity = 0;
#endif
  std::shared_ptr<Epub> epub;
  std::unique_ptr<Epub::SyncMetadata> vocabularyMetadata;
  std::unique_ptr<Section> section = nullptr;
  int currentSpineIndex = 0;
  int nextPageNumber = 0;
  std::optional<uint16_t> pendingPageJump;
  std::string pendingAnchor;
  int cachedSpineIndex = 0;
  int cachedChapterTotalPageCount = 0;
  std::optional<uint32_t> cachedVisibleTextOffset;
  std::optional<uint32_t> currentPageVisibleOffset;
  std::optional<uint32_t> pendingOffsetJump;
  unsigned long lastPageTurnTime = 0UL;
  unsigned long pageTurnDuration = 0UL;
  int8_t pendingManualTurn = 0;
  bool pendingManualTurnTouch = false;
  bool pendingPercentJump = false;
  float pendingSpineProgress = 0.0f;
  bool pendingScreenshot = false;
  bool pendingSyncSaveError = false;
  uint8_t pageLoadRetryCount = 0;
  static constexpr uint8_t MAX_PAGE_LOAD_RETRIES = 3;
  bool automaticPageTurnActive = false;
  bool showBookmarkMessage = false;
  bool showDictionaryMessage = false;
  unsigned long dictionaryMessageTime = 0UL;
  bool showFontDamagedMessage = false;
  unsigned long fontDamagedMessageTime = 0UL;
  bool showClippingMessage = false;
  StrId clippingMessage = StrId::STR_CLIPPING_SAVED;
  unsigned long clippingMessageTime = 0UL;
  bool currentPageBookmarked = false;
  int idlePrewarmSpine = -1;
  int idlePrewarmPage = -1;
  int idlePrewarmOffset = 0;
  bool idlePrewarmBackward = false;
  unsigned long lastRenderCompleteMs = 0;

  // The page a turn is most likely to land on, rendered into PSRAM
  // while the panel runs the current turn's waveform. Trusted only by the
  // render that directly follows a page turn, so anything else that repaints
  // the page (menus, clippings, settings) drops it.
  struct PagePrerender {
    HalMemory::PsramBuffer bw;
    size_t planeBytes = 0;
    bool valid = false;
    int page = -1;
    uint16_t pageCount = 0;  // highlights saved without text offsets match on the chapter's page count
  };
  PagePrerender pagePrerender;
  // Boards with a panel driver that can leave the waveform time free; false
  // folds the prerender code out of the build.
  static constexpr bool PRERENDER_BUILT = FREEINK_DEVICE_EEGO_A4 || FREEINK_DEVICE_X4PRO || FREEINK_DEVICE_X4CLASSIC;
  // Direction (+1 or -1) of the page turn that the next render follows; 0 for
  // any other repaint, such as a jump. A turn into another chapter reloads the
  // chapter, so only a turn inside the chapter can use the prerendered page.
  int8_t pendingTurnDirection = 0;
  bool ensurePrerenderBuffer(size_t planeBytes);
  void prerenderAdjacentPage(int fontId, int marginLeft, int marginTop, int direction, uint8_t* lsb, uint8_t* msb);
  bool bookmarkRemoved = false;
  std::vector<BookmarkEntry> cachedBookmarks;
  bool recentsEntryRemoved = false;
  unsigned long bookmarkMessageTime = 0UL;
  bool pendingReadFolderMove = false;
  // Latched when a plugin replaced the end-of-book screen: the handoff steps back
  // off the end state, so this keeps the finished-book handling committed instead
  // of letting the step-back undo it.
  bool bookFinished = false;

  // Toolbar reader menu (SETTINGS.readerMenuStyle == READER_MENU_TOOLBAR): drawn
  // over the page instead of pushing the full-screen list menu. Select opens the
  // Toolbar; its tools open the Contents/Text/More bottom-sheet panels.
  enum class Overlay { None, Toolbar, Contents, Text, More };
  // Written by the loop task and read by the render task, which paints the
  // overlay as soon as it sees it open.
  std::atomic<Overlay> overlay{Overlay::None};
  int focusedTool = 0;  // toolbar tool focus: 0=Contents, 1=Text, 2=More
  int panelIndex = 0;   // selected row within the active panel
  // Panel list navigation: a tap steps one row, a hold jumps PANEL_HOLD_STEP rows in one go
  // (a contents list runs to hundreds of chapters). One jump per hold, not a repeat -- every
  // step repaints the panel, so repeating is bounded by the e-ink refresh anyway and reads as
  // sluggish. True once a hold has jumped, so the release that ends it is swallowed.
  static constexpr unsigned long PANEL_HOLD_MS = 1500;
  static constexpr int PANEL_HOLD_STEP = 10;
  bool panelHoldJumped = false;
  // Whether the panel draws its cursor row. Button boards always do; touch
  // boards only once a button has moved it, so a tapped row is not left inverted.
  bool panelCursorShown = false;
  // FreeInkUI chrome + tap targets for the overlay; created when it opens,
  // released when it closes.
  std::unique_ptr<ReaderToolbarUi> toolbarUi;
  // Modal option picker over the panel (same component the Settings screens
  // use), for enum rows: font size / line spacing / alignment / orientation /
  // auto page turn. Toggle rows stay one-tap toggles, as in Settings.
  OptionPopup overlayPopup;
  // True while a clean-page snapshot (renderer.storeBwBuffer) backs the open
  // overlay, letting panel->toolbar steps restore the page without a full
  // re-render. Discarded on close / whenever the page under the overlay changes.
  bool overlayPageStored = false;
  // Counts the overlay paints renderBook() makes after rendering a page. It
  // tells openOverlay() that the render task painted the overlay it was
  // opening while it waited for the RenderLock.
  std::atomic<uint32_t> overlayPaintsAfterRender{0};
  // A background build step lent the framebuffer: it came back white while the panel still shows the
  // page. Until renderBook() redraws, nothing may be painted straight onto it. Set by the loop task,
  // cleared by the render task.
  std::atomic<bool> pageBufferStale{false};
  // True while a deferred overlay chrome refresh (pushOverlayRefresh) may still
  // be running on the panel. settleOverlayRefresh() must run before the
  // framebuffer is touched or another differential refresh is pushed.
  bool overlayRefreshPending = false;
  void pushOverlayRefresh();
  void settleOverlayRefresh();
  int autoTurnOption = 0;  // current auto page-turn rate index (More panel)
  std::vector<EpubReaderMenuActivity::MenuItem> moreItems;
  EpubReaderMenuActivity::MenuAction selectedMenuAction = EpubReaderMenuActivity::MenuAction::SELECT_CHAPTER;

  // Footnote support
  std::vector<FootnoteEntry> currentPageFootnotes;
  PageLinkList currentPageLinks;
  int currentPageLinkMarginLeft = 0;
  int currentPageLinkMarginTop = 0;
  struct SavedPosition {
    int spineIndex;
    int pageNumber;
  };
  static constexpr int MAX_FOOTNOTE_DEPTH = 3;
  SavedPosition savedPositions[MAX_FOOTNOTE_DEPTH] = {};
  int footnoteDepth = 0;
  // The back-stack outlives the reader (sleep, home) in links.bin so Back
  // still returns to where a followed link was tapped.
  void saveLinkStack() const;
  void loadLinkStack();

  uint16_t buildViewportWidth = 0;
  uint16_t buildViewportHeight = 0;
  bool partialRebuildStartFailed = false;

  int fallbackSpineIndex = -1; // Keep unreadable saved progress until the reader moves.
  int lastObservedSpineIndex = -1;
  int lastObservedPage = -1;
  int lastObservedPageCount = -1;
  bool lastObservedAtEnd = false; // last checkpoint observation was confirmed book end
  // Chapter title shown in the status bar, cached per spine item.
  mutable int statusTitleSpine = -1;
  mutable std::string statusTitle;
  mutable int statusChapterNumber = 0;
  mutable int statusChapterCount = 0;
  mutable int statusParagraphSpine = -1;
  mutable int statusParagraphPage = -1;
  mutable int statusParagraphPages = -1;
  mutable int statusParagraphTotalPages = -1;
  mutable bool statusMarksLoaded = false;
  mutable uint8_t statusMarkCount = 0;
  mutable uint16_t statusChapterMarks[64]{};
  reader_status_bar::Config activeStatusBar() const;
  void ensureStatusMarks(const reader_status_bar::Config& config);

  static constexpr int BUILD_PAGES_PER_CHUNK = 8;
  static constexpr int BACKGROUND_BUILD_PAGES_PER_TICK = 2;
  static constexpr size_t BACKGROUND_BUILD_MIN_FREE_HEAP = 32 * 1024;
  static constexpr size_t BACKGROUND_BUILD_MIN_MAX_ALLOC = 16 * 1024;
  // Requires the render lock; heap admission is checked separately by the build tick.
  bool backgroundBuildWanted() const;
  bool buildTickHeapGate();
  bool buildHeapPaused = false;
  // One bounded build step on the loop task, in a frame whose input did nothing. Lays out about
  // BACKGROUND_BUILD_PAGES_PER_TICK pages (one 1 KB parse step may add more) and hands the loop
  // back as soon as a button is down, so a short press is seen before more pages are built.
  // Returns true if a repaint was requested (caller should skip idle prewarm for this frame).
  bool backgroundBuildTick();
  void idlePrewarmTick();
  bool anyButtonPressed() const;
  // A background build failed in this spine. The error would likely recur, so from then on the
  // spine is built only as far as the reader goes; pages from earlier build steps stay readable.
  int backgroundBuildFailedSpine = -1;
  // Bluetooth page turner: every chapter build stops the radio until the chapter is built and its
  // page is shown. False: the radio still holds or is taking the heap, and the build must not run.
  std::atomic<bool> radioReleasedForBuild{false};
  bool makeRoomForChapterBuild();
  static constexpr uint32_t BUILD_ROOM_WAIT_MS = 5000;
  static constexpr uint32_t BUILD_ROOM_STEP_MS = 50;
  bool inputOverPage() const override { return overlay != Overlay::None || ReaderActivity::inputOverPage(); }
  // "Connecting Bluetooth…" or "Bluetooth failed" in place of the status bar title.
  mutable LinkNoteTitle linkNoteTitle;
  static constexpr size_t RENDER_MIN_FREE_HEAP = 24 * 1024;
  static constexpr int PARTIAL_REBUILD_START_MARGIN = 15;
  static constexpr int BUILD_POPUP_PAGE_THRESHOLD = 20;
  static constexpr size_t BUILD_POPUP_BYTE_THRESHOLD = 96 * 1024;
  static constexpr unsigned long BUILD_POPUP_DEADLINE_MS = 1000;
  bool buildPopupPending = false;
  void showBuildPopup(GfxRenderer& renderer, int& pagesUntilFullRefresh);
  bool applyDeferredReposition();
  void clearDeferredReposition();
  bool pageTurnLocked(bool isForward);  // Caller holds RenderLock.
  void rememberCurrentContentOffset();
  bool saveProgress(int spineIndex, int currentPage, int pageCount, bool force = true);
  const std::string* progressCachePath() const override { return epub ? &epub->getCachePath() : nullptr; }
  void jumpToPercent(int percent);
  void onReaderMenuConfirm(EpubReaderMenuActivity::MenuAction action);
  int currentTocIndex() const;
  // Live section position, or the values cached before a child screen
  // released the section.
  ChapterPosition chapterPosition() const;
  int bookPercentFor(const ChapterPosition& position) const;
  void openReaderMenu();
  // reopenMenu: return to the reader menu on exit, else repaint the page.
  void openTextSettings(bool reopenMenu);
  void openBookmarks(bool reopenMenuOnCancel);
#if FREEINK_CAP_TOUCH
  bool onTapZoneAction(tap_zones::Action action) override;
#endif
  // Toolbar reader menu (see Overlay above).
  bool usesToolbarMenu() const;
  // The toolbar and its panels are UI drawn over the page: on a gray-UI panel
  // their frames go out as 16-level images like any other screen's. Begun when
  // the chrome is painted, ended once that paint has been pushed.
  bool overlayGrayFrame = false;
  // The page on screen went out with a grayscale pass (images or AA text).
  bool pageShownWithGrays = false;
  void endOverlayGrayFrame();
  void openOverlay(Overlay target);
  void closeOverlayToPage();
  void discardOverlayPage();
  void handleOverlayInput();
  void renderOverlay();
  std::string currentChapterTitle() const;
  // Text panel rows (font, size, line spacing, alignment, focus reading).
  std::string textRowName(int row) const;
  std::string textRowValue(int row) const;
  void showTextRowPopup(int row);
  // Persist + re-paginate + re-render under the open panel (live preview).
  void applyTextSettingLive();
  void stepFontSize(int direction);
  void paintOverlayPopup();
  // Persist the reader text settings, (re)load the selected SD font, and
  // re-paginate the current chapter so changes apply without re-opening the book.
  void applyReaderTextSettings();
  // More panel rows.
  void buildMoreActions();
  std::string moreRowName(int row) const;
  std::string moreRowValue(int row) const;
  void activateMoreRow(int row);
  void openFootnoteSelect(bool reopenMenuOnCancel);
  void openDictionaryWordSelect();
  void startClipSelection(int initialX = -1, int initialY = -1,
                          ClipSelectionActivity::Mode mode = ClipSelectionActivity::Mode::Clip,
                          ClipSelectionActivity::Selection selection = {});
  int clippingAtPoint(const Page& page, int x, int y) const;
  void openClippings();
  void applyProgressChange(const ProgressChangeResult& progress);
  bool launchKOReaderSync(bool automatic = false);
  unsigned long confirmLongPressThreshold() const;
  void toggleAutoPageTurn(uint8_t selectedPageTurnOption);
  void loadCachedBookmarks();
  void addBookmark();
  void updateBookmarkFlag();

  void navigateToHref(const std::string& href, bool savePosition = false);
  void restoreSavedPosition();

  void renderContents(std::unique_ptr<Page> page, int orientedMarginTop, int orientedMarginRight,
                      int orientedMarginBottom, int orientedMarginLeft);
  bool drawClippingHighlights(const Page& page, int fontId, int orientedMarginTop, int orientedMarginLeft,
                              int pageIndex = -1) const;
  void renderStatusBar() const;
#if CROSSPOINT_TTS
  // --- Read aloud: the session state and the sentence logic are in FeatureReader and its parts. ---
  readaloud::FeatureReader readAloud;
  // A failed start or an unexpected stop, over the page until dismissed.
  OptionPopup readAloudPopup;
  // The message is about a pause: it closes when reading goes on, since the reader does not feed the speech
  // while it is up.
  bool readAloudPopupEndsOnPlay = false;
  // The settings changed the voice or speed: start again from the sentence being read.
  bool pendingReadAloudRestart = false;
  uint16_t readAloudRestartSpine = 0;
  uint32_t readAloudRestartOffset = 0;
  // Read aloud was enabled or its voice changed: check the voice files once the page is shown.
  bool pendingReadAloudCheck = false;
  // A start asked for under another screen that has to wait for the page (the word-list import
  // draws on it).
  bool pendingReadAloudStart = false;
  // The highlight or the view moved under the toolbar: its stored page is out of date.
  bool overlaySpeechMoved = false;
  // The step of a start or resume drawn over the page (under the render lock; a paint clears it,
  // so the next tick draws it again), the step seen last and since when.
  readaloud::Step readAloudStepShown = readaloud::Step::None;
  readaloud::Step readAloudStepSeen = readaloud::Step::None;
  unsigned long readAloudStepSinceMs = 0;
  // The shown step's text, as an FNV-1a hash and a pixel width, and the output revision it was read
  // at: its countdown is drawn again when the output moves on, and a narrower text first repaints the page.
  uint32_t readAloudStepHash = 0;
  uint32_t readAloudStepRevision = 0;
  int16_t readAloudStepWidth = 0;
  // A control-center start: the next tick claims the speaker without the render lock, the one after
  // starts the session under it.
  enum class StartPhase : uint8_t { None, Claim, Finish };
  StartPhase readAloudStartPhase = StartPhase::None;
  // A start shows its steps at once; a resume only once one takes this long.
  uint32_t readAloudStepDelayMs = 0;
  // The output reason a message last reported for the paused session; a newer reason is reported too.
  audiocore::OutputCause readAloudOutputFailureShown = audiocore::OutputCause::None;
  // The read-aloud rows' state the toolbar's More panel draws (loop writes, render task reads): the panel is
  // drawn again when reading changes under it.
  std::atomic<uint8_t> moreReadAloudKey{0};
  // The next paint only moves the sentence highlight (loop task sets, render task takes).
  std::atomic<bool> highlightOnlyPending{false};
  // True while the render task paints for the highlight only: fast refresh, no refresh count used.
  bool highlightOnlyPaint = false;
  // The highlight moved while too little speech was ready and waits for a paint (loop task sets,
  // the next page paint clears).
  std::atomic<bool> highlightPaintDeferred{false};
  // A low-memory hold of the read-aloud view was logged.
  bool readAloudHeldLogged = false;
  // Whether the read-aloud view may move on this pass; the speech never waits for it.
  audiocore::PaintGate readAloudPaintGate;
  // Whether the highlight keeps up with the speech, for the log; a stall kicks a repaint.
  audiocore::SyncWatch readAloudWatch;
  // The page the last full paint showed. A highlight-only paint is allowed only on the same page.
  struct FullPaint {
    int spine = -1;
    int page = -1;
    uint32_t layout = 0;
    uint8_t paragraphIndent = 0;  // not in the layout signature, but a section cache checks it
    bool inverted = false;
    bool hasImages = false;
  } lastFullPaint;
  readaloud::FeatureReader::Context readAloudView(bool covered, bool displayHeld = false) const;
  EpubReaderMenuActivity::ReadAloudState readAloudMenuState() const;
  void readAloudTick(bool stacked);
  // Feeds the highlight watch one pass; Stalled asks for a repaint.
  audiocore::SyncVerdict watchReadAloud(audiocore::SyncHold hold, bool covered);
  // What the page shows, for whether a highlight can be owed on it.
  audiocore::ShadeView readAloudShadeView(bool covered) const;
  // The watch's figures for the session that ended, once.
  void logReadAloudWatch();
  // Shows the note that the voice could not keep up, once for each voice and speed until a restart. Only while
  // nothing is read: at a pause, or when the session ends with the page shown.
  void showVoiceNote();
  void showReadAloudStatus(bool covered);
  // True when it moved the view or asked for a highlight paint.
  bool applyReadAloudAction(const readaloud::FeatureReader::Action& action, bool covered, bool stacked,
                            bool displayHeld);
  // True when a paint was asked for; false when the highlight waits.
  bool requestHighlightPaint(bool waitForSpeech);
  // The page's highlight moves only with the next page paint (a picture on the 4 Plus).
  bool highlightWaitsForPagePaint() const;
  bool prepareReadAloudStart(bool stacked, readaloud::Feature feature);
  void finishReadAloudStart(bool stacked);
  void startReadAloud(readaloud::Feature feature);
  void pauseOrResumeReadAloud();
  void restartReadAloud();
  void checkReadAloud();
  void stopReadAloud();
  void oweReadAloudClean();
  void goToReadingPosition();
  void openReadAloudPanel(readaloud::Feature feature);
  void showReadAloudMessage(const std::string& text, bool repaint);
  void showReadAloudError(readaloud::Error error, bool repaint);
  void refreshMoreReadAloudRows();
  bool canPaintHighlightOnly() const;
  void drawReadAloudHighlight(const Page& page, int fontId, int orientedMarginTop, int orientedMarginLeft) const;
#endif
  void applyOrientation(uint8_t orientation, bool manual = true);
  void applyInitialOrientation() override;
  // The orientation the current layout was built for. The control center's
  // orientation tile can move SETTINGS.orientation while this reader sits on
  // the activity stack, and Pop restores it without onEnter(), so the drift has
  // to be noticed here rather than assumed away.
  uint8_t appliedOrientation = 0;
  bool supportsAutomaticOrientation() const override { return true; }

  // Modal shown when a protected book refuses to open (loan expired /
  // date unverified); OK exits, "Sync time" (when offered) verifies the
  // clock over Wi-Fi and reopens the book.
  OptionPopup loadFailurePopup;
  // Protection error captured by loadBook() for handleLoadFailure(); the
  // failed Epub itself does not outlive loadBook().
  std::string loadProtectionError;

  // Triggered on first library open of an EPUB with a valid embedded LCPL.
  std::string pendingLcpJson;
  std::string pendingLcpProvider;
  std::string pendingLcpHint;
  void startLcpOpen();
  void promptLcpOpen(bool retry);
  void completeLcpOpen(const std::string& userKeyHash);
  void showLcpOpenFailure(StrId message);

  bool loadBook() override;
  bool handleLoadFailure() override;
  // Wi-Fi join + SNTP for a loan whose date could not be verified, then a
  // clean re-open of the book.
  void beginLoanTimeSync();
  std::string getBookTitle() const override { return epub ? epub->getTitle() : ""; }
  std::string getBookAuthor() const override { return epub ? epub->getAuthor() : ""; }
  void getBookSeries(std::string& name, std::string& index) override;
  std::string getBookThumbBmpPath() const override { return epub ? epub->getThumbBmpPath() : ""; }
  int getProgressBasisPoints() const override;
  // On the book's last page, with its chapter fully laid out (a partial layout's page total is an estimate).
  bool onLastPageOfBook() const;
  // The book percent at the end of the current page: as the status bar and toolbar show it.
  int pageEndPercent() const;
  void renderBook() override;
  void onEndOfBookRendered() override;

 public:
  explicit EpubReaderActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string bookPath,
                              bool allowFastInitialRefresh)
      : ReaderActivity("EpubReader", renderer, mappedInput, std::move(bookPath), allowFastInitialRefresh) {}
  ~EpubReaderActivity() override;

#if CROSSPOINT_TTS
  void onEnter() override;
  void onExit() override;
  void coveredLoop() override;
#endif
  void loop() override;
  void render(RenderLock&& lock) override;

  bool pageTurn(bool isForward) override;
  bool skipPages(int amount) override;
  bool remoteShortcut(bool readerMenu) override;
  bool isAtEndOfBook() const override;
  void onReturnFromEndOfBook() override;
  void onEndOfBookReplaced() override;

  bool skipLoopDelay() override;
  // Auto page turn is reading without input, so it must not trip the sleep timeout.
  bool preventAutoSleep() override { return automaticPageTurnActive; }

  ScreenshotInfo getScreenshotInfo() const override;
  CrossPointPosition getCurrentPosition() const;
  bool captureSleepSyncProgress(CrossPointPosition& local, SavedProgressPosition& saved, KOReaderMetadata& metadata);
};
