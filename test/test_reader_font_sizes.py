"""Exercise production reader font size selection with host-side board/registry stubs."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

with tempfile.TemporaryDirectory(prefix="reader-font-sizes-") as directory:
    work = Path(directory)
    (work / "BoardConfig.h").write_text("""
#pragma once
namespace BoardConfig {
struct BoardProfile { float uiScale; };
inline constexpr BoardProfile DEFAULT_DEVICE{TEST_UI_SCALE};
}
""")
    (work / "SdCardFontRegistry.h").write_text("""
#pragma once
#include <cstdint>
#include <string_view>
#include <vector>
struct TestFamily {
  bool vector;
  std::vector<uint8_t> availableSizes() const { return {12, 24, 36}; }
};
struct SdCardFontRegistry {
  TestFamily ttf{true}, cpfont{false};
  const TestFamily* findFamily(std::string_view name) const {
    return name == "ttf" ? &ttf : name == "cpfont" ? &cpfont : nullptr;
  }
};
""")
    harness = work / "test.cpp"
    harness.write_text("""
#include "BoardFontSizes.h"
#include "ReaderFontSizes.h"
#include <cassert>

int main() {
  static_assert(MIN_VECTOR_READER_POINT_SIZE == 8);
  static_assert(MAX_VECTOR_READER_POINT_SIZE == EXPECTED_MAX);
  SdCardFontRegistry registry;
  const auto sizes = readerFontPointSizes(&registry, "ttf");
  assert(sizes.size() == EXPECTED_MAX - 7);
  for (size_t i = 0; i < sizes.size(); ++i) assert(sizes[i] == i + 8);
  assert(snapToNearestPointSize(sizes, 0) == 8);
  assert(snapToNearestPointSize(sizes, 255) == EXPECTED_MAX);
  assert(snapToNearestPointSize(sizes, EXPECTED_MAX) == EXPECTED_MAX);
  assert((readerFontPointSizes(&registry, "cpfont") == std::vector<uint8_t>{12, 24, 36}));
  const std::vector<uint8_t> builtin{12, 14, 16, 18};
  assert(readerFontPointSizes(&registry, "missing") == builtin);
  assert(readerFontPointSizes(&registry, "") == builtin);
  assert(readerFontPointSizes(nullptr, "ttf") == builtin);
}
""")
    for psram, scale, maximum in (
        (False, 1.0, 22),
        (False, 1.5, 33),
        (True, 1.0, 48),
        (True, 1.5, 72),
        (True, 2.0, 72),
    ):
        executable = work / "reader-font-sizes.exe"
        subprocess.run([
            os.environ.get("CXX", "c++"), "-std=c++20", "-Wall", "-Wextra", "-Werror",
            "-UNDEBUG", f"-DTEST_UI_SCALE={scale}f", f"-DEXPECTED_MAX={maximum}",
            *(["-DBOARD_HAS_PSRAM"] if psram else []),
            "-I", str(work), "-I", str(ROOT / "src"),
            str(harness), str(ROOT / "src/ReaderFontSizes.cpp"), "-o", str(executable),
        ], check=True)
        subprocess.run([str(executable)], check=True)
        print(f"PASS: PSRAM={psram}, scale={scale}, max={maximum} pt")
