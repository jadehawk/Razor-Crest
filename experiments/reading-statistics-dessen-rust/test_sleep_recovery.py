"""Real guest regression of persistent wallpaper recovery in both variants."""
import os
import re
import struct
import sys
import tempfile
from pathlib import Path
from test_sync import run, TOKEN
import json

def digest(data):
    h=14695981039346656037
    for b in data:
        h=((h^b)*1099511628211)&0xffffffffffffffff
    return h

def main(host,app):
    with tempfile.TemporaryDirectory() as td:
        sd=Path(td)
        folder=sd/"app"
        folder.mkdir()
        (sd/".crosspoint").mkdir()
        (sd/".crosspoint/reading-statistics-token.json").write_text(json.dumps({"token":TOKEN}))
        os.environ["DESSEN_TEST_SCREENSHOT"]="1"
        live=sd/"sleep.bmp"
        backup=sd/"rs-sleep-backup.bmp"
        journal=sd/"rs-sleep-owner"
        legacy=sd/"sleep-backup.bmp"
        oldjournal=folder/"sleep-owner"
        page=folder/"sleep-page"
        overlay=sd/"sleep-overlay.png"
        overlay.write_bytes(b"untouched overlay")
        original=b"user wallpaper"
        live.write_bytes(original)
        legacy.write_bytes(b"unidentified legacy wallpaper")
        # Select a statistics page on an otherwise fresh install.
        trace=run(host,app,sd,keys=b"uncnc")
        assert page.read_bytes()==b"\1",trace[-3000:]
        assert backup.read_bytes()==original and journal.stat().st_size==32
        assert legacy.read_bytes()==b"unidentified legacy wallpaper"
        assert live.read_bytes().startswith(b"BM-test-frame")
        if struct.unpack_from("<I",Path(app).read_bytes(),4)[0]<128*1024:
            assert "Reading Statistics WebUI" in trace
            assert "Configure Sleep Overlay" not in trace
        else:
            assert "Configure Sleep Overlay" in trace
            # The configuration action is a separate section, not a sleep
            # page choice. Check actual drawing coordinates in both layouts.
            for portrait in (False, True):
                for touch in (False, True):
                    picker=run(host,app,sd,keys=b"unc",portrait=portrait,touch=touch).split("refresh")[-2]
                    def label_y(label):
                        return int(re.search(r"(?m)^text \d+,(\d+) "+re.escape(label)+r"$",picker)[1])
                    assert label_y("Reading Calendar") < label_y("Sleep Overlay") < label_y("Configure Sleep Overlay"),picker
                    assert label_y(">")==label_y("Configure Sleep Overlay"),picker
                    assert label_y("Configure Sleep Overlay") < (800 if portrait else 480)
                    if touch:
                        os.environ["DESSEN_TEST_SETTINGS_TAP_Y"]=str(label_y("Configure Sleep Overlay")+2)
                        try:
                            opened=run(host,app,sd,keys=b"uncS",portrait=portrait,touch=True)
                        finally:
                            os.environ.pop("DESSEN_TEST_SETTINGS_TAP_Y",None)
                    else:
                        opened=run(host,app,sd,keys=b"uncppc",portrait=portrait)
                    assert "Sleep Overlay Stats" in opened,opened[-3500:]
                    assert page.read_bytes()==b"\1"
        # Simulate the plugin directory being removed and recreated. Root journal
        # survives. Selecting Off (default first item) must restore the wallpaper.
        for p in folder.iterdir():
            if p.is_file():p.unlink()
        trace=run(host,app,sd,keys=b"uncc")
        assert page.read_bytes()==b"\0",trace[-3000:]
        assert live.read_bytes()==original and not backup.exists() and not journal.exists()
        assert legacy.read_bytes()==b"unidentified legacy wallpaper"
        # A verified legacy journal can migrate the backup, and Off restores it.
        active=b"old statistics image"
        live.write_bytes(active)
        legacy.write_bytes(original)
        oldjournal.write_bytes(struct.pack("<4Q",digest(active),0,digest(original),0))
        page.write_bytes(b"\6")  # launch reconciliation, independent of UI focus
        run(host,app,sd,keys=b"")
        assert page.read_bytes()==b"\0"
        assert live.read_bytes()==original
        assert not oldjournal.exists() and not legacy.exists() and not backup.exists()
        # Unknown new-format backup: disable without touching either image.
        backup.write_bytes(b"orphaned namespaced backup")
        live.write_bytes(b"manual replacement")
        page.write_bytes(b"\6")
        run(host,app,sd,keys=b"")
        assert page.read_bytes()==b"\0"
        assert live.read_bytes()==b"manual replacement"
        assert backup.read_bytes()==b"orphaned namespaced backup"
        assert overlay.read_bytes()==b"untouched overlay"
        print("Persistent sleep owner, reinstall, verified migration, orphan preservation, overlay and picker: PASS")

if __name__=="__main__":
    main(*sys.argv[1:3])
