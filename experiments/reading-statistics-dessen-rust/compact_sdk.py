"""Generate app-local out-of-line SDK wrappers; preserve the SDK ABI."""
import re
import sys
from pathlib import Path
source=Path(sys.argv[1]).read_text()
source=re.sub(r"#\[inline\]\n(pub fn dsn_)",r"#[inline(never)]\n\1",source)
# Route the three font-bearing calls through one app-local capability mapping.
# Keep the SDK itself unchanged.
for name in ("dsn_text_box", "dsn_measure_text", "dsn_line_height"):
    pattern = r"(pub fn " + name + r"\([^\n]+)"
    source, count = re.subn(pattern, lambda m: m[0].replace("font as u32", "app_font(font) as u32"), source)
    assert count == 1, name
    # The Full app intercepts font calls only for its optional panel-specific renderer.
    source = source.replace("pub fn " + name + "(", "pub fn native_" + name + "(")
Path(sys.argv[2]).write_text(source)
