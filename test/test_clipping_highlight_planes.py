"""Run with python3 test/test_clipping_highlight_planes.py (requires a host C++ compiler)."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
source = (ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text()
fill = "const auto fillHighlight =" + source.split("const auto fillHighlight =", 1)[1].split("\n  uint16_t pageWordIndex", 1)[0]
weighted = "const auto renderWeightedPage =" + source.split("const auto renderWeightedPage =", 1)[1].split("\n  };", 1)[0] + "\n  };"
render = "auto renderGrayscalePass =" + source.split("auto renderGrayscalePass =", 1)[1].split("\n\n  if (pageHasImagesNeedingDecode)", 1)[0]
pair_condition = "grayPlanes && " + source.split("if (grayPlanes && ", 1)[1].split(") {", 1)[0]
harness = r"""
#include <cassert>
#include <memory>
struct BoardConfig {
  static inline bool a4 = false;
  static bool isEegoA4() { return a4; }
};
enum class Color { LightGray };
struct GfxRenderer {
  enum RenderMode { BW, GRAYSCALE_LSB, GRAYSCALE_MSB };
  RenderMode mode = BW;
  int textWeight = 0;
  struct TextWeightScope {
    GfxRenderer& renderer;
    int previous;
    TextWeightScope(GfxRenderer& r, int weight) : renderer(r), previous(r.textWeight) {
      r.textWeight = weight;
    }
    ~TextWeightScope() { renderer.textWeight = previous; }
  };
  struct GrayTextBackgroundScope {
    GrayTextBackgroundScope(GfxRenderer&, bool, bool) {}
  };
  unsigned dots = 0, ditherRects = 0;
  RenderMode getRenderMode() const { return mode; }
  void drawPixel(int x, int y, bool state) {
    assert((x & 1) == 0 && (y & 1) == 0 && !state);
    ++dots;
  }
  void fillRectDither(int, int, int, int, Color) { ++ditherRects; }
};
namespace EpubReaderUtils {
void renderPage(GfxRenderer& renderer, auto& page, int fontId, int x, int y) { page.render(renderer, fontId, x, y); }
}
int main() {
  GfxRenderer renderer;
""" + fill + r"""
  for (bool a4 : {false, true}) {
    BoardConfig::a4 = a4;
    for (auto mode : {GfxRenderer::BW, GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
      renderer.mode = mode;
      renderer.dots = renderer.ditherRects = 0;
      fillHighlight(1, 1, 4, 4);
      // A4 highlights are light gray: dots go in the MSB plane only.
      assert(renderer.dots == (a4 && mode == GfxRenderer::GRAYSCALE_MSB ? 4u : 0u));
      assert(renderer.ditherRects == (a4 && mode != GfxRenderer::BW ? 0u : 1u));
    }
  }
  int order = 0;
  struct Page {
    int& order;
    bool images = false;
    bool hasImages() const { return images; }
    void render(GfxRenderer& r, int, int, int) { assert(++order == 2 && r.textWeight == 2); }
    void renderWithImagePlaceholders(GfxRenderer& r, int f, int x, int y) { render(r, f, x, y); }
    void renderImages(GfxRenderer&, int, int, int) { assert(++order == 2); }
  };
  auto page = std::make_unique<Page>(order);
  bool grayPlanes = true;
  bool nativeGuides = false;
  [[maybe_unused]] bool drewClippingHighlights = true;
  auto usePairedPass = [&] { return """ + pair_condition + r"""; };
  BoardConfig::a4 = true;
  assert(!usePairedPass());
  drewClippingHighlights = false;
  assert(usePairedPass());
  nativeGuides = true;
  assert(!usePairedPass());
  nativeGuides = false;
  BoardConfig::a4 = false;
  drewClippingHighlights = true;
  assert(usePairedPass());
  page->images = true;
  assert(!usePairedPass());
  page->images = false;
  grayPlanes = false;
  assert(!usePairedPass());
  const int fontId = 0, orientedMarginTop = 0, orientedMarginLeft = 0;
  const bool absoluteImageGrayscale = false;
  bool needsTextGrayscale = true;
  auto drawClippingHighlights = [&](Page&, int, int, int) { assert(++order == 1); };
  auto renderStatusBar = [&] { assert(++order == 3 && renderer.textWeight == 0); };
  auto clearGuideImages = [] {};
  auto drawPaperGuides = [&](int stripTop, int stripBottom) {
    assert(stripTop == 0 && stripBottom == 100);
  };
  const struct { int textWeight = 2; } SETTINGS;
""" + weighted + "\n" + render + r"""
  BoardConfig::a4 = true;
  renderGrayscalePass(0, 100);
  assert(order == 3);
  order = 0;
  needsTextGrayscale = false;
  renderGrayscalePass(0, 100);
  assert(order == 3);
}
"""
with tempfile.TemporaryDirectory() as directory:
    cpp = Path(directory) / "highlight.cpp"
    executable = Path(directory) / "highlight"
    cpp.write_text(harness)
    subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", str(cpp), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
print("Clipping highlight plane regression checks passed")
