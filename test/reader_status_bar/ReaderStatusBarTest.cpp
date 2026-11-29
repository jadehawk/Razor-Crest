#include <gtest/gtest.h>

#include "ReaderStatusBar.h"

using namespace reader_status_bar;

TEST(ReaderStatusBar, PresetsAndIndependentBars) {
  auto config = presetConfig(Preset::Detailed);
  EXPECT_TRUE(hasText(config, Edge::Top, true, true));
  EXPECT_TRUE(hasText(config, Edge::Bottom, true, true));
  EXPECT_GT(progressHeight(config, Edge::Top, true), 0);
  EXPECT_GT(progressHeight(config, Edge::Bottom, true), 0);
  config.topText = config.bottomText = false;
  EXPECT_EQ(bandHeight(config, Edge::Top, true, true, 16, 4), config.chapterProgress.slotPixels());
  EXPECT_EQ(bandHeight(config, Edge::Bottom, true, true, 16, 4), config.bookProgress.slotPixels());
  EXPECT_EQ(bandHeight(presetConfig(Preset::Immersive), Edge::Bottom, true, true, 16, 4), 0);
}

TEST(ReaderStatusBar, MasterSwitchPreservesPresetAndReclaimsBothBands) {
  auto config = presetConfig(Preset::Detailed);
  config.bookProgress.offset = -3;
  config.chapterProgress.offset = 4;
  const auto top = bandHeight(config, Edge::Top, true, true, 16, 4);
  const auto bottom = bandHeight(config, Edge::Bottom, true, true, 16, 4);
  config.enabled = false;
  EXPECT_EQ(bandHeight(config, Edge::Top, true, true, 16, 4), 0);
  EXPECT_EQ(bandHeight(config, Edge::Bottom, true, true, 16, 4), 0);
  EXPECT_EQ(config.preset, Preset::Detailed);
  EXPECT_EQ(config.bookProgress.offset, -3);
  EXPECT_EQ(config.chapterProgress.offset, 4);
  config.enabled = true;
  EXPECT_EQ(bandHeight(config, Edge::Top, true, true, 16, 4), top);
  EXPECT_EQ(bandHeight(config, Edge::Bottom, true, true, 16, 4), bottom);
}

TEST(ReaderStatusBar, OffsetSlotsKeepBothBarsWithinBoundsAndStableHeight) {
  for (auto edge : {Edge::Top, Edge::Bottom}) {
    Config config;
    config.bookProgress.edge = config.chapterProgress.edge = edge;
    for (int bookThickness = 0; bookThickness < 3; ++bookThickness) {
      for (int chapterThickness = 0; chapterThickness < 3; ++chapterThickness) {
        config.bookProgress.thickness = bookThickness;
        config.chapterProgress.thickness = chapterThickness;
        const int total = config.bookProgress.slotPixels() + config.chapterProgress.slotPixels();
        for (int book = -5; book <= 5; ++book) {
          for (int chapter = -5; chapter <= 5; ++chapter) {
            config.bookProgress.offset = book;
            config.chapterProgress.offset = chapter;
            const int bookStart =
                (edge == Edge::Top ? 0 : config.chapterProgress.slotPixels()) + config.bookProgress.offsetInSlot();
            const int chapterStart =
                (edge == Edge::Top ? config.bookProgress.slotPixels() : 0) + config.chapterProgress.offsetInSlot();
            EXPECT_EQ(progressHeight(config, edge, true), total);
            EXPECT_GE(bookStart, 0);
            EXPECT_GE(chapterStart, 0);
            EXPECT_LE(bookStart + config.bookProgress.pixels(), total);
            EXPECT_LE(chapterStart + config.chapterProgress.pixels(), total);
            if (edge == Edge::Top)
              EXPECT_LE(bookStart + config.bookProgress.pixels(), chapterStart);
            else
              EXPECT_LE(chapterStart + config.chapterProgress.pixels(), bookStart);
          }
        }
      }
    }
  }
}

TEST(ReaderStatusBar, ChapterMarkerWidthIsBoundedAndDoesNotChangeLayout) {
  auto config = presetConfig(Preset::Detailed);
  const int height = bandHeight(config, Edge::Bottom, true, true, 16, 4);
  EXPECT_EQ(config.chapterMarkerWidth, 1);
  for (int width = 1; width <= maxChapterMarkerWidth; ++width) {
    config.chapterMarkerWidth = width;
    EXPECT_EQ(bandHeight(config, Edge::Bottom, true, true, 16, 4), height);
    const auto middle = chapterMarkerSpan(10, 20, width);
    EXPECT_EQ(middle.end - middle.start, width);
    for (int x = 1; x < 20; ++x) {
      const auto span = chapterMarkerSpan(x, 20, width);
      EXPECT_GE(span.start, 0);
      EXPECT_LE(span.end, 20);
      EXPECT_LE(span.start, x);
      EXPECT_GT(span.end, x);
    }
  }
  config.chapterMarkerWidth = 0;
  sanitize(config);
  EXPECT_EQ(config.chapterMarkerWidth, 1);
  config.chapterMarkerWidth = 255;
  sanitize(config);
  EXPECT_EQ(config.chapterMarkerWidth, maxChapterMarkerWidth);
}

TEST(ReaderStatusBar, HardwareAndChapterAvailability) {
  Config config;
  config.set(Item::Clock, Position::TopLeft);
  config.set(Item::ChapterTitle, Position::BottomCenter);
  EXPECT_FALSE(hasText(config, Edge::Top, true, false));
  EXPECT_FALSE(hasText(config, Edge::Bottom, false, true));
  config.titleOverflow = TitleOverflow::Wrap;
  EXPECT_EQ(bandHeight(config, Edge::Bottom, true, true, 16, 4), 36);
  config.bottomText = false;
  EXPECT_EQ(bandHeight(config, Edge::Bottom, true, true, 16, 4), 0);
}

TEST(ReaderStatusBar, InvalidStoredValuesAreBounded) {
  Config config;
  config.positions.fill(static_cast<Position>(255));
  config.bookProgress.edge = static_cast<Edge>(255);
  config.chapterProgress.thickness = 255;
  config.bookProgress.offset = -100;
  config.chapterProgress.offset = 100;
  config.fontSize = 255;
  config.separator = static_cast<Separator>(255);
  config.titleOverflow = static_cast<TitleOverflow>(255);
  config.preset = static_cast<Preset>(255);
  sanitize(config);
  for (auto pos : config.positions) EXPECT_EQ(pos, Position::Off);
  EXPECT_EQ(config.bookProgress.edge, Edge::Off);
  EXPECT_EQ(config.chapterProgress.thickness, 1);
  EXPECT_EQ(config.bookProgress.offset, -5);
  EXPECT_EQ(config.chapterProgress.offset, 5);
  EXPECT_EQ(config.fontSize, 0);
  EXPECT_EQ(config.separator, Separator::Line);
  EXPECT_EQ(config.titleOverflow, TitleOverflow::Truncate);
  EXPECT_EQ(config.preset, Preset::Custom);
}

TEST(ReaderStatusBar, ColumnsNeverOverlapOrEscapeViewport) {
  for (int width : {0, 1, 10, 80, 320, 480, 800}) {
    for (int left : {0, 1, 20, 150, 900}) {
      for (int center : {0, 1, 20, 150, 900}) {
        for (int right : {0, 1, 20, 150, 900}) {
          const auto columns = allocateColumns(width, {left, center, right}, 8);
          int end = 0;
          for (const auto& column : columns) {
            if (!column.width) continue;
            ASSERT_GE(column.x, end);
            ASSERT_LE(column.x + column.width, width);
            end = column.x + column.width;
          }
        }
      }
    }
  }
  const auto center = allocateColumns(480, {0, 1000, 0}, 8);
  EXPECT_EQ(center[1].width, 480);
  const auto balanced = allocateColumns(480, {40, 100, 40}, 8);
  EXPECT_EQ(balanced[1].x, 190);
}

TEST(ReaderStatusBar, EstimatesRequireEnoughReadingAndRoundUp) {
  EXPECT_EQ(estimateChapterMinutes(60, 4, 10), -1);
  EXPECT_EQ(estimateChapterMinutes(300, 10, 12), 6);
  EXPECT_EQ(estimateChapterMinutes(5, 5, 1), 1);
  EXPECT_EQ(estimateChapterMinutes(300, 10, 0), 0);
  EXPECT_EQ(estimateBookMinutes(300, 1000, 1000, 1000), -1);
  EXPECT_EQ(estimateBookMinutes(300, 1000, 2000, 5000), 25);
  EXPECT_EQ(estimateBookMinutes(300, 1000, 2000, 10000), 0);
}
