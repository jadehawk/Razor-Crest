#!/usr/bin/env python3
"""Render the EEGO logical panel and inset variants in the desktop VM."""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

from test_sync import fixture, run, CODE, PAIR_CODE, TOKEN


def build_host(sdk, out):
    source = (sdk / "host/main.cpp").read_text()
    marker = "  if (getenv(\"DESSEN_TEST_TOUCH\")) screen.hasTouch = true;"
    assert source.count(marker) == 1
    source = source.replace(marker, marker + """
  if (getenv("DESSEN_TEST_EEGO_PORTRAIT")) {
    screen.width = 552; screen.height = 768; screen.safeArea = {8, 24, 8, 16};
    screen.hasTouch = true;
  }
  if (getenv("DESSEN_TEST_EEGO_LANDSCAPE")) {
    screen.width = 768; screen.height = 552; screen.safeArea = {24, 8, 16, 8};
    screen.hasTouch = true;
  }
""")
    # The stock desktop service has no QR encoder. Supply only its bitmap
    # geometry contract; this test checks placement, not QR encoding.
    marker = "  using DesktopServices::DesktopServices;"
    assert source.count(marker) == 1
    source = source.replace(marker, marker + """
  int qrBitmap(const char*, uint32_t, uint8_t* out, uint32_t cap) override {
    if (cap < 169) return -1;
    for (unsigned i = 0; i < 169; ++i) out[i] = 0x55;
    out[0] = out[2] = 33; out[1] = out[3] = 0;
    return 169;
  }
""")
    src = out.parent / "eego.cpp"
    src.write_text(source)
    subprocess.run(["c++", "-std=c++17", "-O2",
                    *["-I" + str(sdk / x) for x in ("vm", "sdk", "freeink", "host")],
                    "-I" + str(sdk.parent / "freeink-sdk/libs/ui/FreeInkUI/include"),
                    str(src), str(sdk / "freeink/DessenFreeInk.cpp"),
                    str(sdk / "host/DesktopServices.cpp"), str(sdk / "build/dessen_vm.o"),
                    "-lcrypto", "-o", str(out)], check=True)


def intersects(a, b):
    x, y, w, h = a
    X, Y, W, H = b
    return x < X + W and X < x + w and y < Y + H and Y < y + h


def check_qr(trace, bounds, label):
    frames = [f for f in trace.split("\nrefresh\n") if label in f and "src 33x33" in f]
    assert frames, trace[-5000:]
    for frame in frames:
        qr = re.search(r"bitmap (\d+),(\d+) (\d+)x(\d+) src 33x33", frame)
        assert qr, frame
        x, y, w, h = map(int, qr.groups())
        assert w == h and w % 33 == 0 and w >= 66, qr.group()
        pad = 4 * (w // 33)
        quiet = (x - pad, y - pad, w + 2 * pad, h + 2 * pad)
        assert f"fill {quiet[0]},{quiet[1]} {quiet[2]}x{quiet[3]} c1" in frame, frame
        left, top, right, bottom = bounds
        assert left <= quiet[0] and top <= quiet[1]
        assert quiet[0] + quiet[2] <= right and quiet[1] + quiet[3] <= bottom
        for m in re.finditer(r"(?:stroke|layout) (\d+),(\d+) (\d+)x(\d+)", frame):
            rect = tuple(map(int, m.groups()))
            # The containing card is intentionally around the QR.
            if m.group().startswith("stroke") and rect[0] <= quiet[0] and rect[1] <= quiet[1] and rect[0]+rect[2] >= quiet[0]+quiet[2] and rect[1]+rect[3] >= quiet[1]+quiet[3]:
                continue
            assert not intersects(quiet, rect), (quiet, m.group(), frame)
        assert PAIR_CODE in frame, frame


def main(sdk, app):
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        host = root / "host"
        build_host(Path(sdk).resolve(), host)
        net = root / "network"
        fixture(net, "code", {"device_code": CODE, "user_code": PAIR_CODE,
                               "interval": 5, "expires_in": 600})
        fixture(net, "token", {"access_token": TOKEN, "token_type": "Bearer"})
        import time
        fixture(net, "login-code", {"user_code": PAIR_CODE, "expires_in": 86400,
                                     "expires_at": int(time.time()) + 86400})
        for orientation, bounds in [("PORTRAIT", (16, 8, 528, 760)),
                                    ("LANDSCAPE", (8, 24, 760, 536))]:
            flag = "DESSEN_TEST_EEGO_" + orientation
            os.environ[flag] = "1"
            os.environ["DESSEN_TEST_LAYOUT"] = "1"
            try:
                for large in (False, True):
                    if large:
                        os.environ["DESSEN_TEST_LARGE_FONT"] = "1"
                    sd = root / f"{orientation}-{large}"
                    (sd / "app").mkdir(parents=True)
                    (sd / ".crosspoint").mkdir()
                    trace = run(str(host), app, sd, net, keys=b"ucc", touch=True)
                    check_qr(trace, bounds, "Check Pairing")
                    pages = run(str(host), app, sd, net, keys=b"dddddddd", touch=True)
                    assert "Device Statistics" in pages and "Settings" in pages
                    assert " CLIPPED " not in pages, pages
                    print(f"EEGO {orientation} large={large}: QR quiet zone and screen navigation OK")
            finally:
                for key in (flag, "DESSEN_TEST_LAYOUT", "DESSEN_TEST_LARGE_FONT"):
                    os.environ.pop(key, None)


if __name__ == "__main__":
    main(*sys.argv[1:])
