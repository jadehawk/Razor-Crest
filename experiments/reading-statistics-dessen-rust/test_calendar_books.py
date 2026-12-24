#!/usr/bin/env python3
"""Exercise new wire contracts against the desktop VM without changing the SDK."""
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
from datetime import date, timedelta
from pathlib import Path

from test_sync import fixture, run, TOKEN
from test_sync_state import overview
from test_history_upload import digest, SOURCE

def build_host(sdk, out):
    source = (sdk / "host/main.cpp").read_text()
    marker = "    if (kind == 0) return 1;"
    assert source.count(marker) == 1
    source = source.replace(marker, marker + """
    if (kind == 9 && first == 0 && cap == 0) return 1;
    if (kind == 9 && ready && cap == 364)
      return fsReadAt("/.crosspoint/test-native-rich-books.bin", first * 364, out, cap);
""")
    marker = "  using DesktopServices::DesktopServices;"
    assert source.count(marker) == 1
    source = source.replace(marker, marker + """
  int validateBookOpen(const char* path) override { return std::string_view(path)=="/books/removed.epub"?DSN_ERR_UNAVAILABLE:0; }
  int bookCover(const char* path, uint32_t height, uint8_t* out, uint32_t cap) override {
    if (std::string_view(path) != "/books/dune.epub" || height < 24) return 0;
    const unsigned width=height*2/3, bytes=4+((width+7)/8)*height;
    if (cap<bytes) return 0;
    out[0]=width; out[1]=width>>8; out[2]=height; out[3]=height>>8;
    for (unsigned i=4;i<bytes;++i) out[i]=0x55;
    return bytes;
  }
""")
    source = source.replace("input.touchY = (c == 'L' || c == 'R') ? 380 : 150;",
                            "input.touchY = (c == 'L' || c == 'R') ? screen.height-30 : 150;")
    source = source.replace("c == 'm' ? 85", "c == 'm' ? 13+2*target.lineHeight(4)+target.lineHeight(5)+5+target.lineHeight(4)/2")
    src = out.parent / "fixture.cpp"
    src.write_text(source)
    subprocess.run(["c++","-std=c++17","-O2", "-I"+str(sdk/"vm"),
                    "-I"+str(sdk/"sdk"), "-I"+str(sdk/"freeink"), "-I"+str(sdk/"host"),
                    "-I"+str(sdk.parent/"freeink-sdk/libs/ui/FreeInkUI/include"),
                    str(src),str(sdk/"freeink/DessenFreeInk.cpp"),
                    str(sdk/"host/DesktopServices.cpp"),str(sdk/"build/dessen_vm.o"),
                    "-lcrypto","-o",str(out)],check=True)

def record(title,path,series,seconds,progress):
    title=title.encode()
    return (struct.pack("<QHBB",seconds,progress,len(title),0) +
            title.ljust(80,b"\0") + path.encode().ljust(176,b"\0") +
            series.encode().ljust(96,b"\0"))

def main(sdk,app):
    with tempfile.TemporaryDirectory() as td:
        root=Path(td)
        host=root/"host"
        build_host(Path(sdk).resolve(),host)
        sd=root/".crosspoint"
        folder=sd/"plugins/reading-statistics"
        folder.mkdir(parents=True)
        (sd/"reading-statistics-token.json").write_text(json.dumps(dict(token=TOKEN)))
        (folder/"stats-settings").write_bytes(b"\1")
        today=(date.today()-date(1970,1,1)).days
        raw=b'{"doc":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","path":"/books/dune.epub","secs":1200}\n'
        (sd/"reading_sessions.jsonl").write_bytes(raw)
        summary=struct.pack("<8I20Q",1,0,today,today,1,1,2,0,
                            len(raw),0,1200,1,1,0,0,0,1200,1200,1,1,0,0,0,1200,0,0,0,1200)
        (sd/"test-native-summary.bin").write_bytes(summary)
        (sd/"test-native-days.bin").write_bytes(bytes(370*16)+struct.pack("<2Q",1200,1200))
        (sd/"test-native-source.bin").write_bytes(struct.pack("<2I16s2Q",1,1,SOURCE,len(raw),digest(raw)))
        (sd/"test-native-rich-books.bin").write_bytes(
            record("Dungeon Crawler Carl Book 1","/books/dune.epub","#1 - Dungeon Crawler Carl",11520,2200)+
            record("Standalone Book","/books/removed.epub","",3600,2200))
        offsets=sd/"test-native-offsets.bin"
        offsets.write_bytes(bytes.fromhex("aa"*16)+struct.pack("<I",0)+bytes.fromhex("bb"*16)+struct.pack("<I",30))
        os.environ["DESSEN_TEST_NATIVE_STATS"]="1"
        os.environ["DESSEN_TEST_HISTORY_UPLOAD"]="1"
        net=root/"network"
        full=struct.unpack_from("<I",Path(app).read_bytes(),4)[0]>=128*1024
        fixture(net,"overview",{**overview(7200,int(time.time())),"calendar_version":1,"book_stats_version":2*int(full)})
        def wire(i,canonical,at,title,secs=0,pct=0xffffffff,series=b"Series"):
            return bytes([i])*16+struct.pack("<8I",secs,6 if secs else 0,4,3600,3600,3600,0,pct)+bytes([canonical])*16+struct.pack("<I80s48s60s",at,title,b"Remote Author",series)
        book_payload=b"RBS2"+struct.pack("<I",1)+wire(170,170,300,b"Dungeon Crawler Carl Book 1",10800,6300,b"#1 - Dungeon Crawler Carl")
        book_payload+=wire(171,171,100,b"Remote Only",7200,8400)
        book_payload+=wire(172,171,100,b"Remote Only",7200,8400)
        book_payload+=wire(187,187,200,b"Standalone Book")
        book_payload+=b"".join(wire(i,i,1,b"Other") for i in range(188,192))
        assert len(book_payload)==2056
        (net/("sync.techy-notes.com/api/device/books?after="+"bf"*16)).write_bytes(
            b"RBS2"+struct.pack("<I",0)+wire(192,192,50,b"Page Two",1800,5000))
        (net/"sync.techy-notes.com/api/device/books?after=").write_bytes(book_payload)
        if full:
            index=b"RCI1"+struct.pack("<I",0)+bytes([191])*16+bytes([171])*16+struct.pack("<Q",123)
            (net/"sync.techy-notes.com/api/device/cover-index?after=").write_bytes(index)
            (net/("sync.techy-notes.com/api/device/cover?doc="+"ab"*16)).write_bytes(struct.pack("<QHH",123,64,96)+bytes([0x5a])*768)
        path=net/"sync.techy-notes.com/api/device/calendar"
        payload=b"RCA1"+struct.pack("<II",today,1)+SOURCE+bytes([0x84,0x03,0,0x58,0x02,0])+bytes(370*6)
        assert len(payload)==2254
        path.write_bytes(payload)
        trace=run(str(host),app,root,net,keys=b"ddddcdb",portrait=True,installed=True)
        assert (folder/"server-calendar.bin").read_bytes()[:2254]==payload
        assert "All Devices" in trace and "This Device" in trace
        assert all("Reading Calendar" in f for f in trace.split("refresh") if "Reading Consistency" in f)
        assert "35m" in trace and "20m" in trace, trace[-8000:]
        assert "Dungeon Crawler Carl Book 1" in trace and "#1 - Dungeon Crawler Carl" in trace
        assert "Standalone Book" in trace and ( "Time: 03h 00m" if full else "Time: 03h 12m") in trace and "Time: 01h 00m" in trace
        assert ("63%" if full else "37%") in trace and "22%" in trace and "bitmap" in trace
        if full:
            meta=(folder/"server-books-meta").read_bytes()
            bank=struct.unpack_from("<I",meta,12)[0]
            cache=folder/f"server-books-{bank}-0"
            saved=cache.read_bytes()
            assert saved[:len(book_payload)]==book_payload
            cover=folder/("server-cover-"+"ab"*16+".bin")
            assert cover.is_file() and cover.read_bytes()[16:20]==struct.pack("<HH",64,96)
            current=run(str(host),app,root,keys=b"ddb",portrait=True,installed=True)
            assert "All Devices" in current and "63%" in current and "3h 0m" in current,current[-5000:]
            selected=run(str(host),app,root,keys=b"dddddcnnncb",portrait=True,installed=True)
            assert "Reading Stats" in selected and "3h 0m" in selected and "63%" in selected and "All Devices" in selected,selected[-6000:]
            remote=run(str(host),app,root,keys=b"dddddnncb",portrait=True,installed=True)
            assert "Remote Only" in remote and "Remote Author" in remote and "84%" in remote and "Books tracked: 8" in remote and "src 64x96" in remote,remote[-3500:]
            # Corrupt page is ignored, without making an HTTP request.
            cache.write_bytes(saved[:-1]+bytes([saved[-1]^1]))
            local=run(str(host),app,root,keys=b"ddb",portrait=True,installed=True)
            assert "63%" not in local and "37%" in local and "Local" in local,local[-5000:]
            cache.write_bytes(saved)
            # A local-only hash must not resurrect a deleted server book.
            original_offsets=offsets.read_bytes()
            offsets.write_bytes(original_offsets[:20]+bytes.fromhex("ba"*16)+original_offsets[36:])
            rich_path=sd/"test-native-rich-books.bin"
            original_rich=rich_path.read_bytes()
            rich_path.write_bytes(original_rich[:364]+record("Deleted Local Book","/books/removed.epub","",3600,2200))
            try:
                missing=run(str(host),app,root,keys=b"ddddd"+b"n"*8+b"b",portrait=True,installed=True)
                assert "Deleted Local Book" not in missing and "Books tracked: 8" in missing,missing[-3500:]
            finally:
                offsets.write_bytes(original_offsets)
                rich_path.write_bytes(original_rich)
        # Full-row fill follows physical focus; a missing cached cover gets
        # the same 24x36 stack-of-books illustration on any firmware.
        def row_frame(keys, touch=False):
            return run(str(host),app,root,keys=keys,portrait=True,installed=True,touch=touch).split("refresh")[-2]
        first=row_frame(b"dddddb")
        second=row_frame(b"dddddnb")
        touch=row_frame(b"dddddb",True)
        def shade(frame):
            return re.findall(r"^fill 21,(\d+) 438x\d+ c2$",frame,re.M)
        assert len(shade(first))==len(shade(second))==1 and shade(first)!=shade(second),(first,second)
        assert not shade(touch),touch
        assert "src 24x36" in first,first
        # Historical identities with the same title remain distinct, even
        # when one path is missing and the saved progress differs.
        rich=sd/"test-native-rich-books.bin"
        original=rich.read_bytes()
        try:
            rich.write_bytes(record("Same Title","/books/dune.epub","",11520,10000)+
                             record("Same Title","/books/removed.epub","",3600,6100))
            duplicate=row_frame(b"dddddb")
            if full:
                assert "Dungeon Crawler Carl Book 1" in duplicate and "Standalone Book" in duplicate and "61%" in duplicate,duplicate
            else:
                assert duplicate.count("Same Title")==2 and "61%" in duplicate and "src 24x36" in duplicate,duplicate
        finally:
            rich.write_bytes(original)
        for keys,expected,launch in (
            (b"dddddc","Delete from List",False),
            (b"dddddcb","Hide Book",False),
            (b"dddddccc","Open Book?",True),
            (b"dddddnccc","Book unavailable",False)):
            opened=run(str(host),app,root,keys=keys,portrait=True,installed=True)
            assert expected in opened,opened[-3000:]
            assert ("launch reader /books/dune.epub" in opened)==launch,opened[-3000:]
        def frame(trace):
            return trace.split("refresh")[-2]
        # Temporary deletion survives restart, then reappears on a new session.
        run(str(host),app,root,keys=b"dddddcncb",portrait=True,installed=True)
        listed=frame(run(str(host),app,root,keys=b"dddddb",portrait=True,installed=True))
        assert "Standalone Book" in listed and "Dungeon Crawler Carl Book 1" not in listed,listed
        assert (folder/"book-list.bin").read_bytes()[22]==1
        offsets.write_bytes(bytes.fromhex("aa"*16)+struct.pack("<I",8)+bytes.fromhex("bb"*16)+struct.pack("<I",30))
        listed=frame(run(str(host),app,root,keys=b"dddddb",portrait=True,installed=True))
        assert "Dungeon Crawler Carl Book 1" in listed and "Standalone Book" in listed,listed
        # Persistent hide survives changed session offset. Restore via Settings.
        run(str(host),app,root,keys=b"dddddcnncb",portrait=True,installed=True)
        offsets.write_bytes(bytes.fromhex("aa"*16)+struct.pack("<I",12)+bytes.fromhex("bb"*16)+struct.pack("<I",30))
        listed=frame(run(str(host),app,root,keys=b"dddddb",portrait=True,installed=True))
        assert "Dungeon Crawler Carl Book 1" not in listed and "Standalone Book" in listed,listed
        assert (folder/"book-list.bin").read_bytes()[22]==2
        hidden=run(str(host),app,root,keys=b"upc",portrait=True,installed=True)
        assert "Hidden Books" in hidden and "Dungeon Crawler Carl Book 1" in frame(hidden),hidden[-2000:]
        restored=run(str(host),app,root,keys=b"upcccb",portrait=True,installed=True)
        assert "Restore Book" in restored and (folder/"book-list.bin").read_bytes()==b"",restored[-2000:]
        assert "Dungeon Crawler Carl Book 1" in frame(run(str(host),app,root,keys=b"dddddb",portrait=True,installed=True))
        # Read both views offline after reopening. No network fixture is supplied.
        trace=run(str(host),app,root,keys=b"ddddcb",portrait=True,installed=True)
        assert "35m" in trace and "20m" in trace
        # Physical front keys browse calendar months; side keys navigate pages.
        trace=run(str(host),app,root,keys=b"ddddpnb",portrait=True,installed=True)
        last_month=date.today().replace(day=1)-timedelta(days=1)
        assert last_month.strftime("%B %Y") in trace and "Prev Month" in trace and "Next Month" in trace
        boundary=run(str(host),app,root,keys=b"ddddpnnb",portrait=True,installed=True)
        assert "Reading Calendar" in boundary.split("refresh")[-2], boundary[-3000:]
        for keys,expected in ((b"ddddpub","Your Week"),(b"ddddpdb","Books")):
            result=run(str(host),app,root,keys=keys,portrait=True,installed=True)
            assert expected in result.split("refresh")[-2],result[-3000:]
        repeated=run(str(host),app,root,keys=b"dddd"+b"pndu"*20+b"b",portrait=True,installed=True)
        assert repeated.count("Reading Calendar")>=20 and repeated.count("Books")>=20
        # Exercise a six-row month on both X3-like metrics and portrait touch.
        month=date.today().replace(day=1)
        for months_back in range(12):
            next_month=(month.replace(day=28)+timedelta(days=4)).replace(day=1)
            if month.weekday()+(next_month-month).days>35:
                break
            month=(month-timedelta(days=1)).replace(day=1)
        else:
            raise AssertionError("No six-row month in previous year")
        for x3 in (False,True):
            if x3: os.environ["DESSEN_TEST_X3"]="1"
            try:
                trace=run(str(host),app,root,keys=b"dddd"+b"p"*months_back+b"b",
                          portrait=True,installed=True)
                frame=trace.split("refresh")[-2]
                assert month.strftime("%B %Y") in frame
                day=(next_month-month).days
                # The last date cell's outline must end before the legend.
                match=re.search(r"stroke (\d+),(\d+) (\d+)x(\d+) w[12]\ntext \d+,\d+ "+str(day)+r"\n",frame)
                legend=re.search(r"text \d+,(\d+) None\n",frame)
                assert match and legend and int(match[2])+int(match[4])+5<=int(legend[1]),frame
                trace=run(str(host),app,root,keys=b"dddddb",portrait=True,installed=True)
                frame=trace.split("refresh")[-2]
                assert ("Books" if full else "Books • Local") in frame and "Standalone Book" in frame
                cover=re.search(r"bitmap (\d+),(\d+) (\d+)x(\d+) src",frame)
                assert cover and int(cover[4])>=76,frame
                assert int(cover[3])*3<=int(cover[4])*2+2
            finally:
                os.environ.pop("DESSEN_TEST_X3",None)
        # Inside the calendar: right goes older, left goes newer, and a
        # further left swipe at the current month advances to All Books.
        touch=run(str(host),app,root,keys=b"ddddrlmlb",touch=True,portrait=True,installed=True)
        months=[f for f in touch.split("refresh") if "Reading Consistency" in f]
        assert len(months)==4, touch[-8000:]
        for frame_text, expected in zip(months, (date.today(),last_month,date.today(),date.today())):
            assert expected.strftime("%B %Y") in frame_text, frame_text
        assert "Books" in touch.split("refresh")[-2], touch[-5000:]
        # A left swipe at the current month advances immediately, including
        # after changing the calendar scope; outside swipes still page normally.
        for keys,expected in ((b"ddddlb","Books"),(b"ddddLb","Books"),
                              (b"ddddRb","Your Week"),(b"ddddpnb",date.today().strftime("%B %Y"))):
            result=run(str(host),app,root,keys=keys,touch=True,portrait=True,installed=True)
            assert expected in result.split("refresh")[-2], result[-5000:]
        oldest=date.today().replace(day=1)
        for _ in range(11):
            oldest=(oldest-timedelta(days=1)).replace(day=1)
        result=run(str(host),app,root,keys=b"dddd"+b"r"*12+b"b",touch=True,portrait=True,installed=True)
        assert oldest.strftime("%B %Y") in result.split("refresh")[-2], result[-5000:]
        assert "< Prev" in touch and "Next >" in touch
        assert "This Device" in touch and ("Books" if full else "Books • Local") in touch,touch[-5000:]
        # A reader with no RTC and no dated sessions still has a server calendar.
        undated=bytearray(summary)
        struct.pack_into("<II",undated,8,0,0)
        (sd/"test-native-summary.bin").write_bytes(undated)
        os.environ["DESSEN_TEST_NO_TIME"]="1"
        try:
            trace=run(str(host),app,root,keys=b"ddddcb",portrait=True,installed=True)
            assert date.today().strftime("%B %Y") in trace and "25m" in trace
            assert "No dated reading sessions or device time." in trace
        finally:
            os.environ.pop("DESSEN_TEST_NO_TIME",None)
            (sd/"test-native-summary.bin").write_bytes(summary)
        # A different history lifetime is not overlaid on server totals.
        (sd/"test-native-source.bin").write_bytes(struct.pack("<2I16s2Q",1,1,bytes([99])*16,len(raw),digest(raw)))
        trace=run(str(host),app,root,keys=b"ddddcb",portrait=True,installed=True)
        assert "All Devices (server only)" in trace and "25m" in trace and "20m" in trace and "35m" not in trace
        # Token rotation cannot reuse another account's cached calendar.
        (sd/"reading-statistics-token.json").write_text(json.dumps(dict(token=TOKEN[:8]+"c"*64)))
        trace=run(str(host),app,root,keys=b"ddddb",portrait=True,installed=True)
        assert "This Device (not synced)" in trace and "35m" not in trace
        print("PASS: rich books, cached cover, live/fallback progress, offline calendar, deduplication and account isolation")

if __name__=="__main__":
    main(*sys.argv[1:3])
