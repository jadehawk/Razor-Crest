"""Guard the Metalio Plus display/storage handoff without building firmware."""
from contextlib import redirect_stdout
from io import StringIO
from pathlib import Path
import sys
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / "src/activities/network/UsbDriveActivity.cpp").read_text()
enter = source.split("void UsbDriveActivity::onEnter()", 1)[1].split("void UsbDriveActivity::onExit()", 1)[0]
loop = source.split("void UsbDriveActivity::loop()", 1)[1].split("void UsbDriveActivity::render(", 1)[0]
render = source.split("void UsbDriveActivity::render(", 1)[1].split("void UsbDriveActivity::driveScreen(", 1)[0]
layout = source.split("void UsbDriveActivity::buildDriveScreen(", 1)[1].split("void UsbDriveActivity::restartToHome()", 1)[0]

# A synchronous frame must finish before the USB host receives raw storage.
assert enter.index("requestUpdateAndWait();") < enter.index("Storage.beginUsbDrive()")
assert enter.index("startFailed = true;") < enter.index("requestUpdate();") < enter.index("if (usbFramePainted) return;")
assert render.index("if (usbFramePainted && !startFailed) return;") < render.index("renderUi();")
assert """#if FREEINK_DEVICE_METALIO_EINK4_PLUS
  // Complete the clean refresh""" in render
assert """if (preparing && !startFailed) {
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
    usbFramePainted = true;
    return;
  }""" in render
assert "#if FREEINK_DEVICE_METALIO_EINK4_PLUS\n      if (!usbFramePainted) requestUpdate();\n#else\n      requestUpdate();" in loop
assert "if (state == State::Ejected || state == State::Disconnected || state == State::Unsupported)" in loop
assert "Storage.disconnectUsbDriveHost()" in loop
assert "STR_METALIO_PLUS_USB_SAFE_EJECT" in layout
assert layout.index("STR_METALIO_PLUS_USB_MODE") < layout.index("STR_USB_DRIVE_WAITING")
assert "STR_USB_DRIVE_START_ERROR" in layout

# New translation strings must be present only on the Plus.
sys.path.insert(0, str(root))
from scripts import gen_i18n

with tempfile.TemporaryDirectory(prefix="metalio-usb-i18n-") as directory:
    for enabled in (False, True):
        generated = Path(directory) / str(enabled)
        generated.mkdir()
        with redirect_stdout(StringIO()):
            gen_i18n.main(str(root / "lib/I18n/translations"), str(generated),
                          src_dirs=[str(root / "src"), str(root / "lib")],
                          strip_unused=True,
                          build_flags=("-DFREEINK_DEVICE_METALIO_EINK4_PLUS=1 -DCROSSPOINT_AUDIOBOOK=1 -DCROSSPOINT_TTS=1"
                                       if enabled else "-DFREEINK_DEVICE_X4=1"))
        keys = (generated / "I18nKeys.h").read_text()
        for key in ("STR_METALIO_PLUS_USB_MODE", "STR_METALIO_PLUS_USB_SAFE_EJECT"):
            assert (key in keys) == enabled, key

print("Metalio Plus USB pre-handoff refresh, frozen frame, eject/error paths and device-gated strings: PASS")
