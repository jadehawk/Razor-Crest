#include "ReaderActivity.h"

#include <FontCacheManager.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <KOReaderCredentialStore.h>
#include <KOReaderDocumentId.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "EpubReaderActivity.h"
#include "ProgressFile.h"
#include "ReaderUtils.h"
#include "RecentBooksStore.h"
#include "SdCardFontSystem.h"
#include "XtcReaderActivity.h"
#include "activities/ActivityManager.h"
#include "activities/RenderLock.h"
#include "sync/ReadingSessionLog.h"
#include "util/PluginEvents.h"
#include "util/ReadingHistoryMigration.h"
#include "util/ReadingStatsStore.h"

ReaderActivity::ReaderActivity(const char* name, GfxRenderer& renderer, MappedInputManager& mappedInput,
                               std::string bookPath, const bool allowFastInitialRefresh)
    : Activity(name, renderer, mappedInput), bookPath(std::move(bookPath)) {
  if (allowFastInitialRefresh) {
    const int refreshFrequency = SETTINGS.getRefreshFrequency();
    pagesUntilFullRefresh = refreshFrequency > 1 ? refreshFrequency : 2;
  }
}

std::unique_ptr<ReaderActivity> ReaderActivity::create(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                                       std::string path, const bool allowFastInitialRefresh,
                                                       const bool xtcRecoveryRetry) {
  // ActivityManager requires heap ownership; each branch allocates exactly one screen-lifetime object.
  std::unique_ptr<ReaderActivity> activity;
  if (FsHelpers::hasXtcExtension(path)) {
    activity = makeUniqueNoThrow<XtcReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh, xtcRecoveryRetry);
  } else {
    activity = makeUniqueNoThrow<EpubReaderActivity>(renderer, mappedInput, std::move(path), allowFastInitialRefresh);
  }

  if (!activity) {
    LOG_ERR("READER", "OOM: reader activity");
  }
  return activity;
}

void ReaderActivity::applyInitialOrientation() { ReaderUtils::applyOrientation(renderer, SETTINGS.orientation); }

void ReaderActivity::disableFastInitialRefresh() { pagesUntilFullRefresh = 0; }

void ReaderActivity::notePageTurn(const bool forward, const bool succeeded) {
  RenderLock lock(*this);
  readerSession.noteTurn(forward, succeeded);
}

void ReaderActivity::onEnter() {
  Activity::onEnter();
  if (!readingHistory::migrationReady() && readingHistory::migrationPending()) {
    LOG_ERR("RMIG", "Reader blocked while publication requires recovery");
    activityManager.goToFullScreenMessage("Reading history recovery required. Restart with the original SD card.");
    return;
  }

  // Heap ledger for field crash reports: free vs largest block distinguishes a
  // leak (free falls) from fragmentation (free stable, largest collapses).
  LOG_INF("MEM", "reader enter: free=%u max_block=%u", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());

  if (!Storage.exists(bookPath.c_str())) {
    LOG_ERR("READER", "File does not exist: %s", bookPath.c_str());
    finish();
    return;
  }

  // Clear remembered book after opening it
  if (!APP_STATE.openEpubPath.empty()) {
    APP_STATE.openEpubPath.clear();
    APP_STATE.saveToFile();
  }

  {
    RenderLock lock;
    sdFontSystem.ensureLoaded(renderer);
  }
  applyInitialOrientation();

  if (!loadBook()) {
    if (!handleLoadFailure()) finish();
    return;
  }

  requestUpdate();
}

void ReaderActivity::rememberBookOnceRendered() {
  if (bookRemembered || !pageRendered.load(std::memory_order_acquire)) return;
  bookRemembered = true;
  APP_STATE.openEpubPath = bookPath;
  APP_STATE.saveToFile();
  const std::string title = getBookTitle();
  const std::string author = getBookAuthor();
  RECENT_BOOKS.addBook(bookPath, title, author, getBookThumbBmpPath());
  // Pre-cutover recovery is the only remaining legacy recorder path.
  if (!readingHistory::migrationReady() && !readingHistory::migrationPending() &&
      !readingstats::rememberOpenedBook(bookPath.c_str(), title.c_str(), author.c_str()))
    LOG_ERR("RST", "Could not index opened book before cutover: %s", bookPath.c_str());
  const pluginevents::Var openVars[] = {{"book", bookPath.c_str()}};
  pluginevents::emit(pluginevents::Event::ReaderOpen, openVars, 1);
}

void ReaderActivity::onExit() {
  Activity::onExit();

  // ActivityManager already holds the render lock during exit.
  flushProgressCheckpoint(true);
  logProgressCheckpointSummary("exit");

  // The first page can finish rendering after the last reader loop.
  rememberBookOnceRendered();

  // Keep rebuildable font buffers from pinning the heap between reading sessions.
  if (auto* fontCache = renderer.getFontCacheManager()) {
    fontCache->releaseSdFontCaches();
  }

  LOG_INF("MEM", "reader exit: free=%u max_block=%u", (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMaxAllocHeap());

  // Flush BEFORE the ReaderExit event: the session's final progress must be
  // durable before a subscriber can act on the exit notification.
  flushReaderSession();

  if (pluginevents::anySubscriber(pluginevents::Event::ReaderExit)) {
    const ScreenshotInfo info = getScreenshotInfo();
    char percent[8];
    char endPercent[8];
    snprintf(percent, sizeof(percent), "%d", info.progressPercent);
    snprintf(endPercent, sizeof(endPercent), "%d", info.endProgressPercent);
    const pluginevents::Var vars[] = {{"book", bookPath.c_str()}, {"percent", percent}, {"end_percent", endPercent}};
    pluginevents::emit(pluginevents::Event::ReaderExit, vars, 3);
  }

  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  APP_STATE.readerActivityLoadCount = 0;
  APP_STATE.saveToFile();

  endOfBookOptions.reset();
  endOfBookOptionsReady.store(false, std::memory_order_release);
}

void ReaderActivity::prepareForSleep() {
  // ActivityManager holds the render lock, including for stacked readers.
  flushProgressCheckpoint(true);
  logProgressCheckpointSummary("sleep");
  flushReaderSession();
}

void ReaderActivity::observeProgress(const ProgressCheckpoint::Record& record, bool urgent) {
  if (!record.valid()) return;
  ++progressSaveRequests;
  if (progressCheckpoint.observe(record, millis(), urgent)) ++progressPositionChanges;
}

void ReaderActivity::logProgressCheckpointSummary(const char* reason) const {
  const uint32_t avoided =
      progressSaveRequests > progressWriteAttempts ? progressSaveRequests - progressWriteAttempts : 0;
  const unsigned reduction = progressSaveRequests ? static_cast<unsigned>(100ULL * avoided / progressSaveRequests) : 0;
  LOG_INF("PRG",
          "Checkpoint summary (%s, cumulative): requests=%lu changes=%lu attempts=%lu saved=%lu failed=%lu "
          "avoided=%lu (%u%%) pending=%u",
          reason, static_cast<unsigned long>(progressSaveRequests), static_cast<unsigned long>(progressPositionChanges),
          static_cast<unsigned long>(progressWriteAttempts), static_cast<unsigned long>(progressWrites),
          static_cast<unsigned long>(progressWriteAttempts - progressWrites), static_cast<unsigned long>(avoided),
          reduction, static_cast<unsigned>(progressCheckpoint.dirty()));
}

bool ReaderActivity::flushProgressCheckpoint(bool force) {
  return progressCheckpoint.flush(millis(), force, [this](const ProgressCheckpoint::Record& record) {
    const auto* path = progressCachePath();
    if (!path) return false;
    ++progressWriteAttempts;
    if (!ProgressFile::writeAtomic(*path, record.bytes.data(), record.size)) return false;
    ++progressWrites;
    LOG_DBG("PRG", "Progress checkpoint saved (%u bytes)", static_cast<unsigned>(record.size));
    return true;
  });
}

void ReaderActivity::tickProgressCheckpoint() {
  RenderLock lock(RenderLock::Mode::Try);
  if (lock.ownsLock()) flushProgressCheckpoint(false);
}

void ReaderActivity::flushReaderSession() {
  const bool tracked = readerSession.isTrackWorthy();
  const bool dated = readerSession.isEmitWorthy();
  if (!tracked && !dated) {
    readerSession.reset();
    return;
  }
  // A failed pre-commit conversion leaves the existing recorder untouched.
  // Never append into an interrupted rename transaction or mutate its inputs.
  const bool jsonOnly = readingHistory::migrationReady();
  const bool publicationPending = !jsonOnly && readingHistory::migrationPending();
  if (!jsonOnly && !publicationPending && tracked) {
    if (!readingstats::record(bookPath.c_str(), readerSession.trackedSeconds(), readerSession.qualifiedTurns(),
                              readerSession.startTime(), getBookTitle().c_str(), getBookAuthor().c_str()))
      LOG_ERR("RST", "Pre-cutover session write failed");
  }
  const bool subscribed = dated && pluginevents::anySubscriber(pluginevents::Event::ReaderSession);
  const bool binaryMatch = KOREADER_STORE.getMatchMethod() == DocumentMatchMethod::BINARY;
  const std::string document = (subscribed || binaryMatch) ? KOReaderDocumentId::calculate(bookPath) : std::string();
  const auto syncId = binaryMatch ? document : KOReaderDocumentId::calculateFromFilename(bookPath);
  if (publicationPending) {
    LOG_ERR("RMIG", "Session not persisted: interrupted migration requires recovery");
  } else if (jsonOnly && tracked) {
    readingSessionLog::LocalDetails local{
        readerSession.trackedSeconds(), readerSession.qualifiedTurns(), getBookAuthor(), {}, {}};
    getBookSeries(local.series, local.seriesIndex);
    if (!readingSessionLog::append(syncId, bookPath, getBookTitle(), dated ? readerSession.startTime() : 0,
                                   dated && readerSession.startFromChip(),
                                   dated ? readerSession.durationSeconds() : readerSession.trackedSeconds(),
                                   dated ? readerSession.startProgressBp() : readerSession.localStartProgressBp(),
                                   dated ? readerSession.endProgressBp() : readerSession.localEndProgressBp(), &local))
      LOG_ERR("RSL", "Local reading session write failed");
  } else if (dated) {
    readingSessionLog::append(syncId, bookPath, getBookTitle(), readerSession.startTime(),
                              readerSession.startFromChip(), readerSession.durationSeconds(),
                              readerSession.startProgressBp(), readerSession.endProgressBp());
  }

  const bool validDocument =
      document.size() == 32 && std::all_of(document.begin(), document.end(), [](const unsigned char c) {
        return std::isdigit(c) || (c >= 'a' && c <= 'f');
      });
  if (subscribed && validDocument) {
    char startTime[24];
    char endTime[24];
    char duration[16];
    char startProgress[8];
    char endProgress[8];
    snprintf(startTime, sizeof(startTime), "%lld", static_cast<long long>(readerSession.startTime()));
    snprintf(endTime, sizeof(endTime), "%lld", static_cast<long long>(readerSession.endTime()));
    snprintf(duration, sizeof(duration), "%lu", static_cast<unsigned long>(readerSession.durationSeconds()));
    snprintf(startProgress, sizeof(startProgress), "%u", readerSession.startProgressBp());
    snprintf(endProgress, sizeof(endProgress), "%u", readerSession.endProgressBp());
    const pluginevents::Var vars[] = {{"book", bookPath.c_str()},       {"document", document.c_str()},
                                      {"start_time", startTime},        {"end_time", endTime},
                                      {"duration_seconds", duration},   {"start_progress_bp", startProgress},
                                      {"end_progress_bp", endProgress}, {"progress_scale", "10000"}};
    pluginevents::emit(pluginevents::Event::ReaderSession, vars, 8);
  }
  readerSession.reset();
}

bool ReaderActivity::handleBackNavigation() {
  return ReaderUtils::handleBackNavigation(mappedInput, activityManager, bookPath.c_str(),
                                           {this, [](void* ctx) { static_cast<ReaderActivity*>(ctx)->onGoHome(); }});
}

bool ReaderActivity::handleEndOfBookReached() {
  if (!isAtEndOfBook()) {
    readerEndEmitted = false;
    return false;
  }
  if (readerEndEmitted) return false;
  readerEndEmitted = true;

  bool replacementArmed = false;
  if (pluginevents::anySubscriber(pluginevents::Event::ReaderEnd)) {
    const ScreenshotInfo info = getScreenshotInfo();
    char percent[8];
    char endPercent[8];
    snprintf(percent, sizeof(percent), "%d", info.progressPercent);
    snprintf(endPercent, sizeof(endPercent), "%d", info.endProgressPercent);
    const pluginevents::Var vars[] = {{"book", bookPath.c_str()}, {"percent", percent}, {"end_percent", endPercent}};
    replacementArmed = pluginevents::emit(pluginevents::Event::ReaderEnd, vars, 3);
  }

  // Full takeover: only when a "replaces: end of book" handler actually armed
  // (passed metadata filtering), not merely because one is subscribed. If
  // filtering left no replacement, fall through so the firmware menu still draws.
  if (replacementArmed) {
    onEndOfBookReplaced();    // the book is finished; commit finished-book handling (subclass)
    onReturnFromEndOfBook();  // no redraw: the app covers the screen, and the reader repaints when it closes
    return true;
  }
  return false;
}

#if FREEINK_CAP_TOUCH
bool ReaderActivity::handleTapZone(const bool rtlBook) {
  const auto action = ReaderUtils::tappedZoneAction(renderer, mappedInput, rtlBook);
  if (action == tap_zones::Action::None || action == tap_zones::Action::Prev || action == tap_zones::Action::Next ||
      action == tap_zones::Action::Menu) {
    return false;
  }
  return onTapZoneAction(action);
}

bool ReaderActivity::onTapZoneAction(const tap_zones::Action action) {
  switch (action) {
    case tap_zones::Action::Back:
      haptic_feedback::touchAction();
      if (SETTINGS.backShortToFileBrowser) {
        activityManager.goToFileBrowser(bookPath);
      } else {
        onGoHome();
      }
      return true;
    case tap_zones::Action::FullRefresh:
      haptic_feedback::touchAction();
      handleForcedRefresh();
      return true;
    default:
      return false;
  }
}
#endif

void ReaderActivity::clearEndOfBookOptionsIfNeeded() {
  if (isAtEndOfBook() || !endOfBookOptionsReady.load(std::memory_order_acquire)) return;

  RenderLock lock(*this);
  endOfBookOptionsReady.store(false, std::memory_order_release);
  endOfBookOptions.reset();
}

bool ReaderActivity::endOfBookMenuActive() const {
  return isAtEndOfBook() && endOfBookOptionsReady.load(std::memory_order_acquire) && endOfBookOptions->menuActive();
}

bool ReaderActivity::handleEndOfBookMenu(const bool suppressConfirmRelease) {
  if (suppressConfirmRelease || !endOfBookMenuActive()) {
    return false;
  }

  std::string openPath;
  switch (endOfBookOptions->handleMenuInput(mappedInput, &openPath)) {
    case EndOfBookOptions::Action::OpenBook:
      activityManager.goToReader(openPath);
      return true;
    case EndOfBookOptions::Action::GoHome:
      onGoHome();
      return true;
    case EndOfBookOptions::Action::LastPage:
      onReturnFromEndOfBook();
      requestUpdate();
      return true;
    case EndOfBookOptions::Action::Redraw:
      requestUpdate();
      return true;
    case EndOfBookOptions::Action::None:
      return false;
  }

  return false;
}

bool ReaderActivity::handleEndOfBookPageTurn(const bool prevTriggered, const bool nextTriggered) {
  if (!isAtEndOfBook()) return false;

  if (endOfBookOptionsReady.load(std::memory_order_acquire) && endOfBookOptions->menuActive()) {
    return true;
  }
  if (nextTriggered) {
    onGoHome();
  } else if (prevTriggered) {
    onReturnFromEndOfBook();
    requestUpdate();
  }
  return true;
}

void ReaderActivity::loop() {
  tickProgressCheckpoint();
  rememberBookOnceRendered();
  clearEndOfBookOptionsIfNeeded();
  if (handleEndOfBookReached()) return;
  if (handleEndOfBookMenu()) return;
  if (handleFormatInput()) return;
  if (handleBackNavigation()) return;
#if FREEINK_CAP_TOUCH
  if (!isAtEndOfBook() && handleTapZone()) return;
#endif

  const auto touch = ReaderUtils::detectTouchPageTurn(renderer, mappedInput);
  auto [prevTriggered, nextTriggered, fromTilt] = ReaderUtils::detectPageTurn(mappedInput);
  prevTriggered = prevTriggered || touch.prev;
  nextTriggered = nextTriggered || touch.next;
  if (!prevTriggered && !nextTriggered) return;
  if (handleEndOfBookPageTurn(prevTriggered, nextTriggered)) return;

  const unsigned long heldMs = (touch.prev || touch.next) ? touch.heldMs : mappedInput.getHeldTime();
  const bool skip =
      !fromTilt && SETTINGS.longPressButtonBehavior == SETTINGS.CHAPTER_SKIP && heldMs >= ReaderUtils::SKIP_HOLD_MS;

  const bool changed = skip ? skipPages(prevTriggered ? -10 : 10) : pageTurn(!prevTriggered);
  // A skip is navigation, not reading: it never counts toward session dwell.
  notePageTurn(!skip && !prevTriggered, changed);
  if (changed && (touch.prev || touch.next)) haptic_feedback::touchAction(skip);
  requestUpdate();
}

void ReaderActivity::render(RenderLock&&) {
  if (isAtEndOfBook()) {
    flushProgressCheckpoint(true);
    if (!endOfBookOptions) {
      endOfBookOptions = makeUniqueNoThrow<EndOfBookOptions>(renderer);
      if (!endOfBookOptions) LOG_ERR("READER", "OOM: EndOfBookOptions");
    }
    renderer.clearScreen();
    if (endOfBookOptions) {
      endOfBookOptions->loadOnce(bookPath);
      // Release-publish AFTER loadOnce() so the main task's acquire load can't
      // observe an object whose names/selector are still being populated.
      endOfBookOptionsReady.store(true, std::memory_order_release);
      endOfBookOptions->render(renderer, mappedInput);
    }
    renderer.displayBuffer();
    onEndOfBookRendered();
    markPageRendered();
    bool fromChip = false;
    const int64_t epoch = readingSessionLog::clockNow(&fromChip);
    readerSession.onRenderComplete(millis(), epoch, fromChip, getProgressBasisPoints());
    return;
  }

  renderBook();
  bool fromChip = false;
  const int64_t epoch = readingSessionLog::clockNow(&fromChip);
  readerSession.onRenderComplete(millis(), epoch, fromChip, getProgressBasisPoints());
}

bool ReaderActivity::handleForcedRefresh() {
  {
    RenderLock lock(*this);
    pagesUntilFullRefresh = 1;
    forcedRefreshPending = true;
  }
  requestUpdate();
  return true;
}
