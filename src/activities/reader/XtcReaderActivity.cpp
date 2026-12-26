#include "XtcReaderActivity.h"

#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalMemory.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Memory.h>
#include <Xtc/XtcPageRaster.h>

#include <algorithm>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "ReaderActivity.h"
#include "ReaderUtils.h"
#include "SilentRestart.h"
#include "XtcReaderChapterSelectionActivity.h"
#include "activities/RenderLock.h"
#include "components/UITheme.h"
#include "fontIds.h"

bool XtcReaderActivity::loadBook() {
  auto loadedXtc = makeUniqueNoThrow<Xtc>(bookPath, "/.crosspoint");
  if (!loadedXtc) {
    LOG_ERR("XTR", "Failed to allocate XTC object");
    return false;
  }
  if (!loadedXtc->load()) {
    LOG_ERR("XTR", "Failed to load XTC");
    return false;
  }
  xtc = std::move(loadedXtc);
  xtc->setupCacheDir();
  loadProgress();
  return true;
}

void XtcReaderActivity::openChapterSelection() {
  if (xtc && xtc->hasChapters() && !xtc->getChapters().empty()) {
    startActivityForResult(std::make_unique<XtcReaderChapterSelectionActivity>(renderer, mappedInput, xtc, currentPage),
                           [this](const ActivityResult& result) {
                             if (!result.isCancelled) {
                               currentPage = std::get<PageResult>(result.data).page;
                               requestUpdate();
                             }
                           });
  }
}

bool XtcReaderActivity::handleFormatInput() {
  if (!xtc) {
    return false;
  }

  // Enter chapter selection activity on Confirm release or touch menu gesture
  const bool touchMenu = ReaderUtils::isTouchMenuGesture(renderer, mappedInput);
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) || touchMenu) {
    if (touchMenu && xtc->hasChapters() && !xtc->getChapters().empty()) haptic_feedback::touchAction();
    openChapterSelection();
    return true;
  }
  return false;
}

void XtcReaderActivity::applyInitialOrientation() { renderer.setOrientation(GfxRenderer::Orientation::Portrait); }

void XtcReaderActivity::renderBook() {
  if (!xtc) {
    return;
  }

  renderPage();
  // Retain the requested page for checkpoints and immediate recovery.
  saveProgress(false);
}

void XtcReaderActivity::loop() {
  if (!memoryRecovery.pending()) {
    ReaderActivity::loop();
    return;
  }

  // The display task must not restart or wait for its own render lock.
  // Persist the requested page and destination on the main activity task.
  bool saved = false;
  {
    RenderLock lock(*this);
    if (saveProgress()) {
      auto previousPath = std::move(APP_STATE.openEpubPath);
      APP_STATE.openEpubPath = bookPath;
      saved = APP_STATE.saveToFile();
      if (!saved) APP_STATE.openEpubPath = std::move(previousPath);
      if (saved) flushReaderSession();
    }
    if (saved) {
      LOG_INF("XTR", "Page memory recovery: restarting once at page %lu", currentPage + 1);
      silentRestartToXtcReader();
    } else {
      LOG_ERR("XTR", "Cannot persist reader recovery; using streaming fallback");
    }

    // A failed save or sleep superseding the restart must not retry again.
    memoryRecovery.finish();
  }
  requestUpdate();
}

void XtcReaderActivity::renderStatusBarOverlay(GfxRenderer& renderer) const {
  using namespace reader_status_bar;
  const auto mode = SETTINGS.xtcStatusBarMode;
  if (mode == CrossPointSettings::XTC_STATUS_BAR_HIDE) return;
  auto config = SETTINGS.readerStatusBar;
  if (!config.enabled) return;
  if (mode != CrossPointSettings::XTC_STATUS_BAR_BOTH) {
    const auto edge = mode == CrossPointSettings::XTC_STATUS_BAR_TOP ? Edge::Top : Edge::Bottom;
    for (auto& pos : config.positions) {
      if ((!config.topText && onEdge(pos, Edge::Top)) || (!config.bottomText && onEdge(pos, Edge::Bottom))) {
        pos = Position::Off;
      }
      if (pos != Position::Off) {
        const auto column = (static_cast<int>(pos) - 1) % 3;
        pos = static_cast<Position>(column + (edge == Edge::Top ? 1 : 4));
      }
    }
    config.topText = edge == Edge::Top;
    config.bottomText = edge == Edge::Bottom;
    if (config.bookProgress.edge != Edge::Off) config.bookProgress.edge = edge;
    if (config.chapterProgress.edge != Edge::Off) config.chapterProgress.edge = edge;
  }
  Data data;
  const auto title = xtc->getTitle();
  data.bookTitle = title.c_str();
  data.pages = static_cast<int>(xtc->getPageCount());
  data.page = static_cast<int>(currentPage) + 1;
  data.bookPercent = data.pages > 0 ? static_cast<int>(100LL * data.page / data.pages) : 0;
  data.hasChapters = false;
  uint16_t marks[64]{};
  if (xtc->hasChapters()) {
    const auto& chapters = xtc->getChapters();
    const auto it = std::find_if(chapters.begin(), chapters.end(), [this](const xtc::ChapterInfo& chapter) {
      return currentPage >= chapter.startPage && currentPage <= chapter.endPage;
    });
    if (it != chapters.end()) {
      data.hasChapters = true;
      data.chapterTitle = it->name.empty() ? tr(STR_UNNAMED) : it->name.c_str();
      data.chapterNumber = static_cast<int>(it - chapters.begin()) + 1;
      data.chapterCount = static_cast<int>(chapters.size());
      data.page = static_cast<int>(currentPage - it->startPage) + 1;
      data.pages = static_cast<int>(it->endPage - it->startPage) + 1;
      data.chapterPercent = static_cast<int>(100LL * data.page / data.pages);
      data.chapterMinutes = estimateChapterMinutes(readerSession.trackedSeconds(), readerSession.qualifiedTurns(),
                                                   data.pages - data.page);
    }
    if (config.chapterMarkers && chapters.size() <= 64 && xtc->getPageCount() > 0) {
      for (const auto& chapter : chapters) {
        if (chapter.startPage > 0 && chapter.startPage < xtc->getPageCount()) {
          marks[data.chapterMarkCount++] = static_cast<uint16_t>(1000ULL * chapter.startPage / xtc->getPageCount());
        }
      }
      data.chapterMarks = marks;
    }
  }
  data.sessionPages = static_cast<int>(readerSession.forwardPages());
  if (readerSession.qualifiedTurns() >= 5) {
    data.bookMinutes = estimateBookMinutes(readerSession.trackedSeconds(), readerSession.localStartProgressBp(),
                                           readerSession.localEndProgressBp(),
                                           static_cast<uint16_t>(std::clamp(data.bookPercent, 0, 100) * 100));
  }
  GUI.drawReaderStatusBar(renderer, config, data, UITheme::getContentArea(renderer), true, true);
}
void XtcReaderActivity::renderPage() {
  if (memoryRecovery.pending()) return;
  const ReaderUtils::ReaderRefreshScope readerRefresh;
  const auto showError = [&](bool grayStarted) {
    if (grayStarted) renderer.abortGrayscale();
    renderer.clearScreen();
    renderer.drawCenteredText(UI_12_FONT_ID, 300, tr(STR_PAGE_LOAD_ERROR), true, EpdFontFamily::BOLD);
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
  };

  xtc::PageInfo page{};
  if (!xtc->getPageInfo(currentPage, page) || !page.width || !page.height) {
    LOG_ERR("XTR", "Invalid page info for page %lu", currentPage);
    showError(false);
    return;
  }

  const bool gray = page.bitDepth == 2;
  const size_t planeSize = gray ? static_cast<size_t>(page.width) * ((static_cast<size_t>(page.height) + 7) / 8)
                                : ((static_cast<size_t>(page.width) + 7) / 8) * page.height;
  const size_t pageBufferSize = gray ? planeSize * 2 : planeSize;
  auto pageBuffer = makeUniqueNoThrow<uint8_t[]>(pageBufferSize);
  if (pageBuffer) {
    if (xtc->loadPage(currentPage, pageBuffer.get(), pageBufferSize) != pageBufferSize) {
      LOG_ERR("XTR", "Failed to load page %lu: %s", currentPage, xtc::errorToString(xtc->getLastError()));
      pageBuffer.reset();
      showError(false);
      return;
    }
  } else if (memoryRecovery.request(HalMemory::getPsramHeap().totalBytes > 0)) {
    LOG_INF("XTR", "Page buffer allocation failed (%lu bytes); requesting memory recovery",
            static_cast<unsigned long>(pageBufferSize));
    return;
  } else {
    LOG_INF("XTR", "Using streaming page fallback (%lu bytes)", static_cast<unsigned long>(pageBufferSize));
  }

  struct PaintContext {
    GfxRenderer& renderer;
    uint16_t width;
    uint16_t height;
    xtc::PageMask mask;
  };
  const auto paintChunk = [](void* context, const uint8_t* first, const uint8_t* second, size_t count, size_t offset) {
    auto& ctx = *static_cast<PaintContext*>(context);
    xtc::paintPageChunk(ctx.width, ctx.height, first, second, count, offset, ctx.mask,
                        [&](uint16_t x, uint16_t y) { ctx.renderer.drawPixel(x, y, ctx.mask == xtc::PageMask::Base); });
  };

  const auto paint = [&](xtc::PageMask mask) {
    const GfxRenderer::PhysicalScope physical(renderer);
    if (mask == xtc::PageMask::Base) {
      renderer.clearScreen();
    } else {
      renderer.clearScreen(0x00);
    }
    PaintContext context{renderer, page.width, page.height, mask};
    if (pageBuffer) {
      paintChunk(&context, pageBuffer.get(), gray ? pageBuffer.get() + planeSize : nullptr, planeSize, 0);
      return true;
    }
    const auto result = xtc->loadPageStreaming(currentPage, &context, paintChunk);
    if (result != xtc::XtcError::OK) {
      LOG_ERR("XTR", "Streaming page %lu failed: %s", currentPage, xtc::errorToString(result));
      return false;
    }
    return true;
  };

  if (!paint(xtc::PageMask::Base)) {
    showError(false);
    return;
  }
  if (gray) {
    // Preserve the same refresh sequence for buffered and streamed grayscale.
    if (pagesUntilFullRefresh <= 1) {
      if (renderer.grayscaleCapabilities().base == HalDisplay::GrayscaleBase::Combined) {
        renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
      } else {
        renderer.displayBuffer(HalDisplay::HALF_REFRESH);
        renderer.preconditionGrayscale();
      }
      pagesUntilFullRefresh = SETTINGS.getRefreshFrequency();
    } else {
      renderer.displayGrayscaleBase(HalDisplay::FAST_REFRESH);
      pagesUntilFullRefresh--;
    }

    if (!paint(xtc::PageMask::Lsb)) {
      showError(true);
      return;
    }
    renderer.copyGrayscaleLsbBuffers();
    if (!paint(xtc::PageMask::Msb)) {
      showError(true);
      return;
    }
    renderer.copyGrayscaleMsbBuffers();
    renderer.displayGrayBuffer();

    if (!paint(xtc::PageMask::Base)) {
      showError(true);
      return;
    }
    renderer.cleanupGrayscaleWithFrameBuffer();
    pageBuffer.reset();
  } else {
    pageBuffer.reset();
    renderStatusBarOverlay(renderer);
    ReaderUtils::displayWithRefreshCycle(renderer, pagesUntilFullRefresh);
  }

  LOG_DBG("XTR", "Rendered page %lu/%lu (%u-bit)", currentPage + 1, xtc->getPageCount(), page.bitDepth);
  markPageRendered();
}

bool XtcReaderActivity::pageTurn(bool isForward) {
  if (!xtc) return false;
  if (isForward) {
    if (currentPage < xtc->getPageCount()) {
      currentPage++;
      return true;
    }
  } else {
    if (currentPage > 0) {
      currentPage--;
      return true;
    }
  }
  return false;
}

bool XtcReaderActivity::skipPages(int amount) {
  if (!xtc) return false;
  int newPage = static_cast<int>(currentPage) + amount;
  if (newPage < 0) newPage = 0;
  if (newPage > static_cast<int>(xtc->getPageCount())) newPage = static_cast<int>(xtc->getPageCount());
  if (newPage != static_cast<int>(currentPage)) {
    currentPage = static_cast<uint32_t>(newPage);
    return true;
  }
  return false;
}

bool XtcReaderActivity::isAtEndOfBook() const { return xtc && currentPage >= xtc->getPageCount(); }

void XtcReaderActivity::onReturnFromEndOfBook() {
  if (xtc && xtc->getPageCount() > 0) {
    currentPage = xtc->getPageCount() - 1;
  } else {
    currentPage = 0;
  }
}

bool XtcReaderActivity::saveProgress(bool force) {
  if (!xtc) return false;
  if (!progressKnown && !progressCheckpoint.hasSavedRecord() && currentPage == 0 && Storage.exists((xtc->getCachePath() + "/progress.bin").c_str())) {
    progressCheckpoint.seed({});
    LOG_ERR("XTC", "Saved page could not be read; keeping it");
    return true;
  }
  uint8_t data[4];
  data[0] = currentPage & 0xFF;
  data[1] = (currentPage >> 8) & 0xFF;
  data[2] = (currentPage >> 16) & 0xFF;
  data[3] = (currentPage >> 24) & 0xFF;
  const uint32_t distance =
      currentPage >= lastObservedPage ? currentPage - lastObservedPage : lastObservedPage - currentPage;
  observeProgress(ProgressCheckpoint::Record::fromBytes(data, sizeof(data)), distance > 1);
  lastObservedPage = currentPage;
  const bool saved = flushProgressCheckpoint(force);
  if (progressCheckpoint.hasSavedRecord()) progressKnown = true;
  return saved;
}

void XtcReaderActivity::loadProgress() {
  if (!xtc) return;
  HalFile f;
  if (Storage.openFileForRead("XTC", xtc->getCachePath() + "/progress.bin", f)) {
    uint8_t data[4];
    if (f.read(data, 4) == 4) {
      progressCheckpoint.seed(ProgressCheckpoint::Record::fromBytes(data, sizeof(data)));
      currentPage =
          uint32_t(data[0]) | (uint32_t(data[1]) << 8) | (uint32_t(data[2]) << 16) | (uint32_t(data[3]) << 24);
      lastObservedPage = currentPage;
      progressKnown = true;
      if (currentPage >= xtc->getPageCount() && xtc->getPageCount() > 0) {
        currentPage = xtc->getPageCount() - 1;
      }
      LOG_DBG("XTC", "Loaded progress: page %lu/%lu", currentPage + 1, xtc->getPageCount());
    }
  }
}

ScreenshotInfo XtcReaderActivity::getScreenshotInfo() const {
  ScreenshotInfo info;
  info.readerType = ScreenshotInfo::ReaderType::Xtc;
  if (xtc) {
    const std::string t = xtc->getTitle();
    snprintf(info.title, sizeof(info.title), "%s", t.c_str());
    const uint32_t pageCount = xtc->getPageCount();
    info.totalPages = pageCount;
    uint32_t clampedPage = (pageCount > 0 && currentPage >= pageCount) ? pageCount - 1 : currentPage;
    info.progressPercent = pageCount > 0 ? xtc->calculateProgress(clampedPage) : 0;
    // XTC progress already counts the visible page as read.
    info.endProgressPercent = info.progressPercent;
    info.currentPage = static_cast<int>(clampedPage) + 1;
  } else {
    info.currentPage = currentPage + 1;
  }
  return info;
}
