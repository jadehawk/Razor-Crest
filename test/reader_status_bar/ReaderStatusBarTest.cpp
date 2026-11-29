#include <gtest/gtest.h>

#include "ReaderStatusBar.h"

using namespace reader_status_bar;

TEST(ReaderStatusBar, TextOffsetsReclaimSpaceWithoutCollidingWithProgress) {
  for (int i = 0; i <= 10; ++i) {
    EXPECT_EQ(textOffsetFromIndex(i), -15 + i * 3);
    EXPECT_EQ(textOffsetIndex(textOffsetFromIndex(i)), i);
  }
  EXPECT_EQ(normalizeTextOffset(-100), -15);
  EXPECT_EQ(normalizeTextOffset(100), 15);
  EXPECT_EQ(normalizeTextOffset(-4), -3);
  EXPECT_EQ(normalizeTextOffset(5), 6);
  for (const auto edge : {Edge::Top, Edge::Bottom}) {
    const bool top = edge == Edge::Top;
    for (int safe : {0, 3, 9, 20}) {
      for (int bars = 0; bars <= 2; ++bars) {
        for (int a = -5; a <= 5; ++a) {
          for (int b = -5; b <= 5; ++b) {
            Config config;
            config.set(Item::BookTitle, top ? Position::TopCenter : Position::BottomCenter);
            config.titleOverflow = TitleOverflow::Wrap;
            if (bars >= 1) config.bookProgress.edge = edge;
            if (bars >= 2) config.chapterProgress.edge = edge;
            config.bookProgress.offset = a;
            config.chapterProgress.offset = b;
            const int lineHeight = 24;
            const int gap = 4;
            const auto baseline = bandLayout(config, edge, true, true, lineHeight, gap, safe);
            EXPECT_EQ(baseline.height, progressHeight(config, edge, true) + 2 * lineHeight + gap);
            int previousHeight = 0;
            int extent = 0;
            int used = 0;
            for (const auto* progress : {&config.bookProgress, &config.chapterProgress}) {
              if (progress->edge != edge) continue;
              const int y = progressBarY(edge, top ? 0 : 800, used, *progress);
              const int inner = top ? y + progress->pixels() : 800 - y;
              extent = std::max(extent, inner);
              used += progress->slotPixels();
            }
            EXPECT_EQ(progressExtent(config, edge, true), extent);
            for (int inward = -15; inward <= 15; inward += 3) {
              (top ? config.topTextOffset : config.bottomTextOffset) = top ? inward : -inward;
              const auto layout = bandLayout(config, edge, true, true, lineHeight, gap, safe);
              EXPECT_GE(layout.textStart, safe);
              if (extent) {
                EXPECT_GE(layout.textStart, extent + gap / 2);
              }
              EXPECT_GE(safe + layout.height, layout.textStart + 2 * lineHeight);
              EXPECT_GE(layout.height, previousHeight);
              EXPECT_EQ(layout.height, bandHeight(config, edge, true, true, lineHeight, gap, safe));
              if (inward < 0) {
                EXPECT_LE(layout.height, baseline.height);
              }
              if (inward > 0) {
                EXPECT_EQ(layout.height, baseline.height + inward);
              }
              previousHeight = layout.height;
            }
          }
        }
      }
    }
  }
  Config picco;
  picco.set(Item::Clock, Position::TopLeft);
  picco.chapterProgress.edge = Edge::Top;
  picco.chapterProgress.offset = -5;
  const auto before = bandLayout(picco, Edge::Top, true, true, 24, 4, 9);
  picco.topTextOffset = -15;
  const auto after = bandLayout(picco, Edge::Top, true, true, 24, 4, 9);
  EXPECT_EQ(before.height - after.height, 15);
  picco.topText = false;
  EXPECT_EQ(bandHeight(picco, Edge::Top, true, true, 24, 4, 9), picco.chapterProgress.slotPixels());
  picco.enabled = false;
  EXPECT_EQ(bandHeight(picco, Edge::Top, true, true, 24, 4, 9), 0);
}

TEST(ReaderStatusBar, FontSizesAndBatteryGeometryIncreaseTogether) {
  EXPECT_EQ(fontPointSize(0), 8);
  EXPECT_EQ(fontPointSize(1), 10);
  EXPECT_EQ(fontPointSize(2), 12);
  EXPECT_EQ(fontPointSize(255), 8);
  for (int baseWidth : {15, 16}) {
    auto previous = batterySize(0, baseWidth, 12);
    EXPECT_EQ(previous.width, baseWidth);
    EXPECT_EQ(previous.height, 12);
    EXPECT_EQ(previous.footprint(), baseWidth + 1);
    for (uint8_t size = 1; size <= 2; ++size) {
      const auto icon = batterySize(size, baseWidth, 12);
      EXPECT_GT(icon.width, previous.width);
      EXPECT_GT(icon.height, previous.height);
      EXPECT_EQ(icon.footprint(), icon.width + 1);
      for (int inkTop : {-5, 0, 5, 10, 20}) {
        for (int inkHeight : {8, 12, 16, 24}) {
          const int lineHeight = icon.height + 4;
          const int y = batteryVerticalOffset(inkTop, inkHeight, icon.height, lineHeight);
          EXPECT_GE(y, 0);
          EXPECT_LE(y + icon.height, lineHeight);
        }
      }
      previous = icon;
    }
  }
  EXPECT_EQ(batteryVerticalOffset(5, 12, 12, 24), 5);
}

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

TEST(ReaderStatusBar, PhysicalProgressEdgesRespectSafeTextAndPreviewBounds) {
  constexpr int screenHeight = 800;
  constexpr int safeTop = 9;
  constexpr int safeBottom = screenHeight - 3;
  for (const Edge edge : {Edge::Top, Edge::Bottom}) {
    const bool top = edge == Edge::Top;
    const int outer = top ? 0 : screenHeight;
    const int safe = top ? safeTop : safeBottom;
    for (uint8_t firstThickness = 0; firstThickness < 3; ++firstThickness) {
      for (uint8_t secondThickness = 0; secondThickness < 3; ++secondThickness) {
        Progress first, second;
        first.edge = second.edge = edge;
        first.thickness = firstThickness;
        second.thickness = secondThickness;
        const int total = first.slotPixels() + second.slotPixels();
        for (int a = -maxProgressOffset; a <= maxProgressOffset; ++a) {
          for (int b = -maxProgressOffset; b <= maxProgressOffset; ++b) {
            first.offset = a;
            second.offset = b;
            const int y1 = progressBarY(edge, outer, 0, first);
            const int y2 = progressBarY(edge, outer, first.slotPixels(), second);
            EXPECT_GE(y1, 0);
            EXPECT_GE(y2, 0);
            EXPECT_LE(y1 + first.pixels(), screenHeight);
            EXPECT_LE(y2 + second.pixels(), screenHeight);
            if (top) {
              EXPECT_LE(y1 + first.pixels(), y2);
              EXPECT_LE(y2 + second.pixels(), safe + total);
              if (a == -maxProgressOffset) {
                EXPECT_EQ(y1, 0);
              }
            } else {
              EXPECT_LE(y2 + second.pixels(), y1);
              EXPECT_GE(y2, safe - total);
              if (a == maxProgressOffset) {
                EXPECT_EQ(y1 + first.pixels(), screenHeight);
              }
            }
            const int previewY = progressBarY(edge, safe, 0, first);
            EXPECT_GE(previewY, safeTop);
            EXPECT_LE(previewY + first.pixels(), safeBottom);
            // The actual bar shifts by exactly the safe inset; its offset
            // remains a one-pixel movement and the reserved text band is unchanged.
            EXPECT_EQ(y1 - previewY, outer - safe);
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
