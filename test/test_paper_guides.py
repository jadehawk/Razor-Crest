#!/usr/bin/env python3
"""Host-side structural regressions for the paper guide feature."""

from pathlib import Path
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
settings_h = (root / "src/CrossPointSettings.h").read_text(encoding="utf-8")
settings_list = (root / "src/SettingsList.cpp").read_text(encoding="utf-8")
settings_screen = (root / "src/activities/settings/SettingsActivity.cpp").read_text(encoding="utf-8")
settings_actions = (root / "src/activities/settings/SettingsActivity.h").read_text(encoding="utf-8")
guides_h = (root / "src/activities/settings/PaperGuidesActivity.h").read_text(encoding="utf-8")
guides_ui = (root / "src/activities/settings/PaperGuidesActivity.cpp").read_text(encoding="utf-8")
menu_h = (root / "src/activities/reader/EpubReaderMenuActivity.h").read_text(encoding="utf-8")
menu_cpp = (root / "src/activities/reader/EpubReaderMenuActivity.cpp").read_text(encoding="utf-8")
reader = (root / "src/activities/reader/EpubReaderActivity.cpp").read_text(encoding="utf-8")
english = (root / "lib/I18n/translations/english.yaml").read_text(encoding="utf-8")

fields = (
    ("paperGuidesMode", "STR_PAPER_GUIDES"),
    ("paperGuidesDarkness", "STR_RULE_DARKNESS"),
    ("paperGuidesThickness", "STR_RULE_THICKNESS"),
    ("paperGuidesOffset", "STR_RULE_POSITION"),
    ("paperGuidesInset", "STR_RULE_INSET"),
    ("paperGuidesDotted", "STR_DOTTED_RULES"),
    ("paperGuidesDashLength", "STR_RULE_DASH_LENGTH"),
    ("paperGuidesGap", "STR_RULE_DASH_GAP"),
    ("paperGuidesGridSize", "STR_GRAPH_GRID_SIZE"),
)
for field, label in fields:
    assert f"uint8_t {field} =" in settings_h, field
    assert settings_list.count(f'"{field}"') == 1, field
    assert f"&CrossPointSettings::{field}" in settings_list, field
    assert f"{label}:" in english, label

# Generic persistence uses the shared visitor; no new JSON store or SD file.
storage = (root / "src/CrossPointSettings.cpp").read_text(encoding="utf-8")
assert storage.count("forEachBaseSetting(visit);") == 2
assert all(".withWebHidden()" in settings_list[settings_list.index(f'"{field}"'):settings_list.index(f'"{field}"') + 80] for field in ("paperGuidesMode", "paperGuidesDotted"))

# The reader has one Decorators entry, with an independent Paper Guides child.
assert "Decorators," in settings_actions
assert "SettingsSection::Reader, StrId::STR_DECORATORS, SettingAction::Decorators" in settings_screen
assert "makeUniqueNoThrow<PaperGuidesActivity>" in settings_screen
assert "enum class Page : uint8_t { Decorators, Guides }" in guides_h
assert "startActivityForResult(std::move(child)" in guides_ui

# Off has no secondary options; the mode-specific row is exclusive.
assert "if (SETTINGS.paperGuidesMode != 0)" in guides_ui
assert "if (SETTINGS.paperGuidesMode == 1)" in guides_ui
assert "Row::Position" in guides_ui and "Row::GridSize" in guides_ui
assert "if (SETTINGS.paperGuidesDotted)" in guides_ui
assert "Row::Thickness" in guides_ui
assert "showPixels(StrId::STR_RULE_THICKNESS, &CrossPointSettings::paperGuidesThickness, 1, 4, 1)" in guides_ui
assert "popup_.handleInput(mappedInput" in guides_ui
assert "UiListActivity::render(std::move(lock))" in guides_ui

# Drawing is part of the existing EPUB renderer, before foreground text, and
# repeats for grayscale planes (including strip uploads on constrained panels).
paint = reader.split("void EpubReaderActivity::renderContents(", 1)[1]
bw_guides = paint.index("drawPaperGuides(0, renderer.getDisplayHeight());")
bw_clippings = paint.index("drawClippingHighlights(*page", bw_guides)
bw_text = paint.index("renderWeightedPage();", bw_clippings)
assert "page->render(renderer, fontId" in paint.split("const auto renderWeightedPage =", 1)[1].split("};", 1)[0]
assert bw_guides < bw_clippings < bw_text
assert "auto renderGrayscalePass = [&](const int stripTop, const int stripBottom)" in paint
assert "drawPaperGuides(stripTop, stripBottom);" in paint
assert paint.count("renderGrayscalePass(y, y + rows)") == 3
assert paint.count("renderGrayscalePass(0, renderer.getDisplayHeight())") == 2
assert "renderGrayscalePass(0, gh)" in paint
assert "case GfxRenderer::PortraitInverted:" in paint
assert "case GfxRenderer::LandscapeClockwise:" in paint
assert "case GfxRenderer::LandscapeCounterClockwise:" in paint
assert "TAG_PageLine" in paint and "CssTextAlign::Center" in paint
assert "originY + grid" in paint and "originX + grid" in paint
assert "const int thickness = std::clamp<int>(SETTINGS.paperGuidesThickness, 1, 4)" in paint
assert "y + thickness <= y0" in paint and "x + thickness <= x0" in paint
assert "std::min(y + thickness, y1) - top" in paint
assert "x0 - (x0 - originX) % period" in paint
assert "y0 - (y0 - originY) % period" in paint
assert "makeUniqueNoThrow" not in paint.split("const auto drawPaperGuides =", 1)[1].split("ImageBlock::clearRenderFailures()", 1)[0]

# Dash phase is anchored to the page origin, even when rendering adjacent strips.
def rendered_dashes(origin, begin, end, dash=4, gap=4):
    period = dash + gap
    start = begin - (begin - origin) % period
    result = []
    for start_pos in range(start, end, period):
        result.extend(range(max(start_pos, begin), min(start_pos + dash, end)))
    return result

whole = rendered_dashes(5, 5, 132)
stripped = rendered_dashes(5, 5, 80) + rendered_dashes(5, 80, 132)
assert whole == stripped

# A thick horizontal guide crossing a strip boundary must be contiguous.
def clipped_rule(y, thickness, start, end):
    if y >= end or y + thickness <= start:
        return []
    return list(range(max(y, start), min(y + thickness, end)))

for thickness in range(1, 5):
    for y in range(76, 83):
        assert clipped_rule(y, thickness, 0, 160) == (
            clipped_rule(y, thickness, 0, 80) + clipped_rule(y, thickness, 80, 160)
        )

# The list and toolbar More panels share this menu builder. Both can open the
# same decorators subpage; existing Text Settings remains a distinct shortcut.
assert "DECORATORS," in menu_h
assert "MAX_MENU_ITEMS = 22" in menu_h
assert "items.push_back({MenuAction::DECORATORS, StrId::STR_DECORATORS})" in menu_cpp
assert "case EpubReaderMenuActivity::MenuAction::DECORATORS:" in reader
assert "makeUniqueNoThrow<PaperGuidesActivity>" in reader
assert "rememberCurrentContentOffset();" in reader
assert "startActivityForResult(std::move(decorators)" in reader
more = reader.split("void EpubReaderActivity::buildMoreActions()", 1)[1].split("void EpubReaderActivity::moreRowName", 1)[0] if "void EpubReaderActivity::moreRowName" in reader else reader.split("void EpubReaderActivity::buildMoreActions()", 1)[1].split("std::string EpubReaderActivity::moreRowName", 1)[0]
assert "EpubReaderMenuActivity::buildMenuItems(moreItems" in more
assert "MA::SELECT_CHAPTER || item.action == MA::TEXT_SETTINGS" in more

print("Paper Guides: persistent settings, navigation, render passes, strip dash phase PASS")

# Compile the actual guide rectangle and dash code against the same two-plane
# encoding used by the renderer. A solid gray guide must have no missing pixels.
ink_code = "const auto ink =" + paint.split("const auto ink =", 1)[1].split(
    "\n\n    const bool dotted", 1
)[0]
geometry = "const auto horizontal =" + paint.split("const auto horizontal =", 1)[1].split(
    "\n\n    if (mode == 2)", 1
)[0]
harness = r"""
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include "lib/GfxRenderer/BitmapHelpers.h"
#include "lib/GfxRenderer/GlyphBitmap.h"

enum class Color { DarkGray, Black };
struct GfxRenderer {
  enum RenderMode { BW, GRAYSCALE_LSB, GRAYSCALE_MSB };
  RenderMode mode = BW;
  bool absolute = false;
  bool bits[12][16]{};
  RenderMode getRenderMode() const { return mode; }
  bool grayPlanesAreAbsolute() const { return absolute; }
  void drawPixel(int x, int y, bool black) { bits[y][x] = !black; }
  void fillRect(int x, int y, int w, int h, bool black) {
    for (int yy = y; yy < y + h; ++yy)
      for (int xx = x; xx < x + w; ++xx) drawPixel(xx, yy, black);
  }
  void fillRectDither(int x, int y, int w, int h, Color color) {
    for (int yy = y; yy < y + h; ++yy)
      for (int xx = x; xx < x + w; ++xx)
        if (color == Color::Black || ((xx + yy) & 1) == 0) drawPixel(xx, yy, true);
  }
  void clear() {
    for (auto& row : bits)
      std::fill(std::begin(row), std::end(row), mode == BW || absolute);
  }
};

int main() {
  GfxRenderer renderer;
  bool nativeGuides = true;
  int darkness = 0;
  bool dotted = false;
  const int originX = 1, originY = 1, x0 = 1, x1 = 15, y0 = 1, y1 = 11;
  const int thickness = 2, dash = 3, period = 5;
""" + ink_code + geometry + r"""
  for (bool absolute : {false, true}) {
    renderer.absolute = absolute;
    for (darkness = 0; darkness < 3; ++darkness) {
      for (auto mode : {GfxRenderer::BW, GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
        renderer.mode = mode;
        const bool expected = mode == GfxRenderer::BW ? false
          : absolute ? (darkness == 2 ? mode == GfxRenderer::GRAYSCALE_LSB
                                       : mode == GfxRenderer::GRAYSCALE_MSB)
                     : (darkness == 2 || mode == GfxRenderer::GRAYSCALE_MSB);
        for (bool dashed : {false, true}) {
          dotted = dashed;
          renderer.clear();
          horizontal(3);
          for (int y = 0; y < 12; ++y)
            for (int x = 0; x < 16; ++x) {
              const bool inked = y >= 3 && y < 5 && x >= x0 && x < x1 &&
                                 (!dotted || (x - originX) % period < dash);
              assert(renderer.bits[y][x] == (inked ? expected : (mode == GfxRenderer::BW || absolute)));
            }
          renderer.clear();
          vertical(5);
          for (int y = 0; y < 12; ++y)
            for (int x = 0; x < 16; ++x) {
              const bool inked = x >= 5 && x < 7 && y >= y0 && y < y1 &&
                                 (!dotted || (y - originY) % period < dash);
              assert(renderer.bits[y][x] == (inked ? expected : (mode == GfxRenderer::BW || absolute)));
            }
        }
      }
    }
  }

  // The old dither remains available on BW-only panels. Full black stays solid.
  nativeGuides = false;
  renderer.absolute = false;
  renderer.mode = GfxRenderer::BW;
  dotted = false;
  darkness = 2;
  renderer.clear();
  horizontal(3);
  int black = 0;
  for (int x = x0; x < x1; ++x)
    for (int y = 3; y < 5; ++y) black += !renderer.bits[y][x];
  assert(black == 21);
  darkness = 3;
  renderer.clear();
  horizontal(3);
  for (int x = x0; x < x1; ++x)
    for (int y = 3; y < 5; ++y) assert(!renderer.bits[y][x]);

  // Gray guides behind glyphs: full-black strokes clear both overlay masks;
  // AA-off text erases the masks for every inked pixel.
  const uint8_t glyph = 0x1b; // white, light, dark, black
  uint8_t bytes[2] = {0xff, 0xff};
  const glyphBitmap::Target target{bytes, 8, 1, 0, 2, {0, 0, 1, 0, 0, 1}};
  for (auto plane : {glyphBitmap::Plane::GrayLSB, glyphBitmap::Plane::GrayMSB}) {
    bytes[0] = bytes[1] = 0xff;
    glyphBitmap::draw(&glyph, 4, 1, true, plane, true, target, {0, 0, 4, 1}, true);
    assert(bytes[0] == 0xef && bytes[1] == 0xff);
    bytes[0] = bytes[1] = 0xff;
    glyphBitmap::drawWeighted(&glyph, 4, 1, true, plane, true, target, {0, 0, 5, 2}, 1, nullptr, true);
    assert(bytes[0] == 0xe7 && bytes[1] == 0xef);
    bytes[0] = bytes[1] = 0xff;
    glyphBitmap::draw(&glyph, 4, 1, true, plane, true, target, {0, 0, 4, 1});
    assert(bytes[0] == 0xff); // ordinary AA path unchanged
  }
  bytes[0] = 0xff;
  glyphBitmap::draw(&glyph, 4, 1, true, glyphBitmap::Plane::BW, true, target, {0, 0, 4, 1}, true);
  assert(bytes[0] == 0x8f);
}
"""
with tempfile.TemporaryDirectory() as directory:
    cpp = Path(directory) / "paper_guides.cpp"
    executable = Path(directory) / "paper_guides"
    cpp.write_text(harness)
    subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-I", str(root),
                    str(cpp), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
print("Native gray paper guide plane checks passed")
