"""Run the actual upstream Dessen host, not the enhanced fixture runtime."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import struct
import re
from datetime import datetime, timezone, date, timedelta
from test_sync import TOKEN

PAGES = ("Device Statistics", "Current Book", "Your Week", "Reading Calendar", "Books • Local")
FORBIDDEN = ("Different Reader Detected", "Re-pairing Required", "Server Sync", "Server Statistics", "Generate a pairing code", "Connecting to Wi-Fi", "Settings", "wifi-start", "network-batch", "XPUG-OWXE")


def contents(root):
    return {p.relative_to(root): p.read_bytes() for p in root.rglob("*") if p.is_file() and not (p.parent==root/'app' and p.name.startswith('books-cache-'))}


def cache_hash(path):
    mask=0xffffffff
    m=0x5bd1e995
    h=0xc70f6907 ^ len(path)
    while len(path)>=4:
        k=int.from_bytes(path[:4],"little")*m & mask
        k=((k^(k>>24))*m)&mask
        h=((h*m)&mask)^k
        path=path[4:]
    if path:
        h=((h^int.from_bytes(path,"little"))*m)&mask
    h=((h^(h>>13))*m)&mask
    return h^(h>>15)


def thumbnail(width,height,bpp=1,top_down=True):
    colors=1<<bpp
    stride=(width*bpp+31)//32*4
    data=bytes([0x55])*stride*height
    offset=54+colors*4
    return (struct.pack("<2sIHHI",b"BM",offset+len(data),0,0,offset)
            +struct.pack("<IiiHHIIiiII",40,width,-height if top_down else height,1,bpp,0,len(data),0,0,colors,colors)
            +b"".join(bytes([i*255//(colors-1)])*3+b"\x00" for i in range(colors))+data)


def cover_tests(host,app,sd,env):
    # The upstream desktop shelf advertises Dune at 37% progress.
    cache=sd/".crosspoint"/f"epub_{cache_hash(b'/books/dune.epub')}"
    cache.mkdir()
    thumb=cache/"thumb_80.bmp"
    def run():
        proc=subprocess.run([host,app],env=env,input=b"nb",capture_output=True,timeout=30)
        trace=proc.stdout.decode(errors="replace")
        assert proc.returncode==0,(proc.returncode,proc.stderr,trace[-2000:])
        assert "Current Book" in trace and "Dune" in trace,trace[-2000:]
        if "DESSEN_PAINT" in env:
            margin=re.search(rb"MEASURE heap \d+ stack \d+ free (\d+)",proc.stderr)
            assert margin and int(margin[1])>=1024,proc.stderr
        return trace
    universal=struct.unpack_from("<I",Path(app).read_bytes(),4)[0]<128*1024
    for bpp,top_down in ((1,True),(1,False),(2,True)):
        thumb.write_bytes(thumbnail(48,80,bpp,top_down))
        before=contents(sd)
        trace=run()
        assert ("src 24x36" if universal else "src 48x80") in trace,trace[-3000:]
        assert contents(sd)==before
    thumb.write_bytes(thumbnail(48,80)[:100])
    assert "src 24x36" in run()
    thumb.unlink()
    assert "src 24x36" in run()
    print("Clean Dessen: Universal book-stack cover fallback PASS" if universal else "Clean Dessen cached cover: 1/2-bit, top/bottom rows, truncated/missing fallback PASS")


def marked_navigation(host, app, env, root):
    # Exercise the upstream runtime's existing markSideways() API without
    # touching its sources or requiring any of our enhanced services.
    sdk=Path(host).resolve().parent.parent
    source=(sdk/"host/main.cpp").read_text()
    marker="    if (c == 't' && scanf("
    assert source.count(marker)==1
    source=source.replace(marker,"    if (c == 'u' || c == 'd') {\n"
        "      input.prev = c == 'u'; input.next = c == 'd';\n"
        "      host.markSideways();\n    }\n"+marker)
    # Instrument the desktop host only, never the firmware. Count actual
    # history read calls at each event wait.
    anchor="  dessen::DesktopServices services("
    assert anchor in source
    source=source.replace(anchor,'''  struct CountingServices : dessen::DesktopServices {
      using dessen::DesktopServices::DesktopServices;
      unsigned reads=0;
      int fsReadAt(const char* path,uint32_t offset,uint8_t* out,uint32_t cap) override {
        if (std::string(path)=="/.crosspoint/reading_sessions.jsonl") ++reads;
        return DesktopServices::fsReadAt(path,offset,out,cap);
      }
    };
    CountingServices services(''')
    source=source.replace("    const int c = getchar();", '    fprintf(stderr,"HISTORY_READS %u\\n",services.reads);\n    const int c = getchar();')
    cpp=root/"axis_runner.cpp";cpp.write_text(source)
    runner=root/"axis_runner"
    subprocess.run(["c++","-std=c++17","-O2",*['-I'+str(sdk/d) for d in ('vm','sdk','freeink','host')],
        '-I'+str(sdk.parent/'freeink-sdk/libs/ui/FreeInkUI/include'),str(cpp),
        str(sdk/'freeink/DessenFreeInk.cpp'),str(sdk/'host/DesktopServices.cpp'),
        str(sdk/'build/dessen_vm.o'),'-lcrypto','-o',str(runner)],check=True)
    previous=(date.today().replace(day=1)-timedelta(days=1)).strftime("%B %Y")
    current=date.today().strftime("%B %Y")
    for keys,expected in ((b"nnnub",previous),(b"nnnupb","Your Week"),
                          (b"nnnunb","Books"),(b"nnnuddb",current)):
        proc=subprocess.run([str(runner),app],env=env,input=keys,capture_output=True,timeout=30)
        trace=proc.stdout.decode(errors="replace")
        assert proc.returncode==0,(keys,proc.returncode,proc.stderr)
        assert expected in trace.split("refresh")[-2],(keys,expected,trace[-3000:])
        assert all(word not in trace for word in FORBIDDEN)
        if "DESSEN_PAINT" in env:
            margin=re.search(rb"MEASURE heap \d+ stack \d+ free (\d+)",proc.stderr)
            assert margin and int(margin[1])>=1024,proc.stderr
    # Confirm is a fallback, not a second mode after separate axes are seen.
    for keys in (b"nnnu", b"nnncu", b"nnnuc", b"unnnn"):
        proc=subprocess.run([str(runner),app],env=env,input=keys,capture_output=True,timeout=30)
        trace=proc.stdout.decode(errors="replace")
        assert proc.returncode==0,(keys,proc.stderr)
        frame=trace.split("refresh")[-2]
        assert "Reading Calendar" in frame and "Prev Month" in frame and "Next Month" in frame,(keys,frame)
        assert not re.search(r"text \d+,\d+ (Months|Done|Prev Page|Next Page)\n",frame),(keys,frame)
    touch=dict(env,DESSEN_BOARD="both")
    for keys,expected in ((b"nnndb","Books"),(b"nnnub","Your Week"),(b"nnnnb","Books"),
                          (b"ppb","Books"),(b"pnb","Device Statistics"),
                          (b"nnnnnpb","Books"),(b"nnnnnnpb","Sleep Overlay")):
        proc=subprocess.run([str(runner),app],env=touch,input=keys,capture_output=True,timeout=30)
        trace=proc.stdout.decode(errors="replace")
        assert proc.returncode==0,(keys,proc.stderr)
        assert expected in trace.split("refresh")[-2],(keys,expected,trace[-3500:])
    # Tap previous month repeatedly, then use either form of the Next button.
    proc=subprocess.run([str(runner),app],env=touch,input=b"nnn",capture_output=True,timeout=30)
    trace=proc.stdout.decode(errors="replace")
    month_frame=trace.split("refresh")[-2]
    # calendar header is the first wide panel below the page title.
    boxes=[tuple(map(int,m)) for m in re.findall(r"stroke (\d+),(\d+) (\d+)x(\d+) w1",month_frame)]
    box=next((b for b in boxes if b[2]>300 and b[3]>150),None)
    assert box,month_frame
    x,y,w,h=box
    tap=f"t{x+15},{y+12};".encode()
    for key in (b"n",b"d"):
        proc=subprocess.run([str(runner),app],env=touch,input=b"nnn"+tap*4+key+b"b",capture_output=True,timeout=30)
        trace=proc.stdout.decode(errors="replace")
        assert proc.returncode==0 and "Books" in trace.split("refresh")[-2],trace[-3500:]
    # A realistic large log spread over the previous 12 calendar months.
    log=Path(env["DESSEN_FS_ROOT"])/".crosspoint/reading_sessions.jsonl"
    old=log.read_bytes()
    now=int(datetime.now(timezone.utc).timestamp())
    try:
        records=[json.dumps(dict(doc=f"{i%5+1:032x}",secs=60,start=now-(i%360)*86400,tz=0,to=5000,title=f"Cached Book {i%5+1}")) for i in range(10000)]
        log.write_text("\n".join(records)+"\n")
        folder=log.parent.parent/"app"
        def exercise(keys=b"nnn"+tap*10+b"npnpnb"):
            proc=subprocess.run([str(runner),app],env=touch,input=keys,capture_output=True,timeout=60)
            assert proc.returncode==0,(proc.returncode,proc.stderr[-2000:])
            reads=[int(x) for x in re.findall(rb"HISTORY_READS (\d+)",proc.stderr)]
            assert len(reads)>1 and reads[0]>100 and len(set(reads))==1,reads
            trace=proc.stdout.decode(errors="replace")
            if b"nnnn" in keys or keys.endswith(b"npnpnb"):
                assert "Books tracked: 5" in trace and all(f"Cached Book {i}" in trace for i in range(1,6)),trace[-4000:]
            if "DESSEN_PAINT" in touch:
                margin=re.search(rb"MEASURE heap \d+ stack \d+ free (\d+)",proc.stderr)
                assert margin and int(margin[1])>=1024,proc.stderr
            return reads,trace
        reads,trace=exercise()
        assert trace.count("Reading Calendar")>=11 and previous in trace
        meta=folder/"books-cache-v1";block=folder/"books-cache-0"
        initial=meta.read_bytes();data=block.read_bytes()
        assert struct.unpack_from("<I",initial,20)[0]==5
        # Unchanged launch: no writes to book cache, and exactly the same
        # history reads required for the other startup stats.
        modified=(meta.stat().st_mtime_ns,block.stat().st_mtime_ns)
        reads2,_=exercise(b"nnnnb")
        assert reads[0]==reads2[0] and modified==(meta.stat().st_mtime_ns,block.stat().st_mtime_ns)
        assert not (folder/"navigation-trace.txt").exists()
        # Edit history without changing its size; content fingerprint must detect it.
        log.write_text(("\n".join(records)+"\n").replace('"to": 5000','"to": 7500',1))
        exercise(b"nnnnb")
        assert meta.read_bytes()!=initial
        # Same source and corrupted block: regenerate and preserve the source.
        good=block.read_bytes();block.write_bytes(b"corrupt")
        exercise(b"nnnnb");assert block.read_bytes()==good
        block.unlink();exercise(b"nnnnb");assert block.read_bytes()==good
        print(f"10,000 sessions / 5 books: {reads[0]} startup history reads; 0 extra history reads during calendar/books navigation; persistent reuse, same-size source edit and corrupt/missing cache recovery PASS")
    finally:
        log.write_bytes(old)
    # Back and Confirm must still leave the original combined-key browse mode.
    print("Upstream sideways events: adaptive footer, direct month navigation and immediate page escape PASS")


def checkpoint_tests(host,app,sd,env):
    """Real guest replay: exact replacement/additive totals and rejection."""
    log=sd/".crosspoint/reading_sessions.jsonl";original=log.read_bytes()
    folder=sd/"app"
    day=int(datetime.now(timezone.utc).timestamp())//86400
    def session(doc,secs,title,to=5000):
        return dict(doc=doc,secs=secs,start=day*86400,tz=0,title=title,to=to)
    def transaction(kind,rows,source=1):
        prefix="rc-"+kind+"-"
        begin=dict(type=prefix+"begin",v=1,records=len(rows))
        h=2166136261
        if kind=="import":begin["source"]=source;h=((h^source)*16777619)&0xffffffff
        body=[json.dumps(dict(r,type=prefix+r["type"],v=1),separators=(",",":")) for r in rows]
        for b in ("\n".join(body)+"\n").encode():h=((h^b)*16777619)&0xffffffff
        return [json.dumps(begin),*body,json.dumps(dict(type=prefix+"end",v=1,hash=h))]
    def total(seconds,sessions,**kw):
        return dict(type="total",seconds=seconds,sessions=sessions,turns=0,latest=day,periods=[seconds,0,0,0],**kw)
    def run(rows,expected,expected_month=None):
        raw=("\n".join(r if isinstance(r,str) else json.dumps(r) for r in rows)+"\n").encode()
        log.write_bytes(raw)
        proc=subprocess.run([host,app],env=env,input=b"nnnnb",capture_output=True,timeout=60)
        t=proc.stdout.decode(errors="replace")
        assert proc.returncode==0,(proc.returncode,proc.stderr,t[-2000:])
        if "DESSEN_PAINT" in env:
            m=re.search(rb"MEASURE heap \d+ stack \d+ free (\d+)",proc.stderr)
            assert m and int(m[1])>=1024,proc.stderr
        meta=(folder/"books-cache-v1").read_bytes();n=struct.unpack_from("<I",meta,20)[0]
        got={}
        for i in range((n+7)//8):
            b=(folder/f"books-cache-{i}").read_bytes()
            for j in range(struct.unpack_from("<I",b,20)[0]):
                a=24+j*124;got[b[a+32:a+32+b[a+112]].decode()]=struct.unpack_from("<iI",b,a+116)
        assert got==expected,(got,expected)
        assert f"Books tracked: {len(expected)}" in t
        if expected_month is not None:assert expected_month in t.split("refresh")[1],t[:3000]
        assert log.read_bytes()==raw
    a="a"*32;b="b"*32
    pre=session(a,600,"Old")
    post=session(a,1200,"",5371)
    body=[total(7200,5),total(3600,3,doc=a,title="Historical title",to=9917),
          total(3600,2,doc=b,title="Only in checkpoint",to=10000),
          dict(type="day",day=day,seconds=7200)]
    cp=transaction("baseline",body)
    try:
        run([pre,*cp,post],{"Historical title":(53,4800),"Only in checkpoint":(100,3600)},"2h 20m")
        run([pre,*transaction("import",body),post],{"Historical title":(53,5400),"Only in checkpoint":(100,3600)},"2h 30m")
        bad=cp.copy();end=json.loads(bad[-1]);end["hash"]^=1;bad[-1]=json.dumps(end)
        run([pre,*bad,post],{"Old":(53,1800)},"30m")
        run([pre,*cp[:-1]],{"Old":(50,600)},"10m")
        run([pre,*transaction("baseline",body+[body[1]]),post],{"Old":(53,1800)},"30m")
        # Duplicate beyond the first eight sorted IDs, and a valid multi-block checkpoint.
        many=[total(9000,9)]+[total(1000,1,doc=f"{i:032x}",title=f"Book {i}",to=5000) for i in range(1,10)]
        run([pre,*transaction("baseline",many+[many[-1]]),post],{"Old":(53,1800)},"30m")
        run([pre,*transaction("baseline",many)],{f"Book {i}":(50,1000) for i in range(1,10)})
        print("Clean Dessen: baseline replacement, additive import, exact metadata, corrupt/incomplete/duplicate rejection and multi-block cache PASS")
    finally:
        log.write_bytes(original)

def main(host, app):
    universal=struct.unpack_from("<I",Path(app).read_bytes(),4)[0]<128*1024
    with tempfile.TemporaryDirectory() as td:
        root = Path(td)
        sd = root / "sd"
        base = sd / ".crosspoint"
        directory = sd / "app"
        base.mkdir(parents=True)
        directory.mkdir()
        token = base / "reading-statistics-token.json"
        token.write_text(json.dumps(dict(token=TOKEN, reader="a" * 64)))
        for name, value in {"stats-settings": b"\x01", "sleep-page": b"\x01", "history-upload-v1": b"checkpoint", "server-overview.json": b"cached", "web-login.json": b"cached-login"}.items():
            (directory / name).write_bytes(value)
        now = int(datetime.now(timezone.utc).timestamp())
        row = dict(doc="a" * 32, secs=1200, start=now, tz=0, to=5000, title="Standard Book", path="/Books/standard.epub")
        enhanced = dict(row, v=2, type="session", tracked_secs=3600, turns=0, to=6000)
        log = base / "reading_sessions.jsonl"
        rows=[row,enhanced] if universal else [dict(type="rc-baseline-total", secs=999999), row, enhanced]
        log.write_text("\n".join(map(json.dumps,rows))+"\n")
        env = dict(os.environ, DESSEN_FS_ROOT=str(sd), DESSEN_BOARD="buttons", DESSEN_SCREEN="480x800", DESSEN_HINTS="1", DESSEN_NET_ROOT=str(root / "offline"))
        cover_tests(host,app,sd,env)
        if not universal:
            marked_navigation(host,app,env,root)
            checkpoint_tests(host,app,sd,env)
        for keys,expected in ((b"nnnpb","Your Week"),(b"nnnnb","Books"),
                              (b"nnncpbb","Months"),(b"nnncpcpb","Your Week"),
                              (b"nnncpbpb","Your Week"),(b"nnncnnbb","Months")):
            proc=subprocess.run([host,app],env=env,input=keys,capture_output=True,timeout=30)
            trace=proc.stdout.decode(errors="replace")
            assert proc.returncode==0,(proc.returncode,proc.stderr,trace[-3000:])
            assert expected in trace.split("refresh")[-2],(keys,expected,trace[-3000:])
            if b"c" in keys:
                assert "Done" in trace and "Prev Month" in trace,trace[-3000:]
        print("Clean Dessen: calendar navigation and explicit browse mode PASS")
        for marker in (None, b"1", b"2"):
            if marker is not None:
                (directory / "reader-repair").write_bytes(marker)
            before = contents(sd)
            cases=((b"nnnnb",PAGES),(b"pppb",(PAGES[0],PAGES[4],PAGES[3],PAGES[2]))) if universal else ((b"nnnnnncb", PAGES), (b"pppb", (PAGES[0], "Sleep Overlay", PAGES[4], PAGES[3])))
            for keys, expected in cases:
                proc = subprocess.run([host, app], env=env, input=keys, capture_output=True, timeout=30)
                trace = proc.stdout.decode(errors="replace")
                assert proc.returncode == 0, (proc.returncode, proc.stderr, trace[-3000:])
                if "DESSEN_PAINT" in env:
                    margin=re.search(rb"MEASURE heap \d+ stack \d+ free (\d+)",proc.stderr)
                    assert margin and int(margin[1])>=1024,proc.stderr
                assert all(page in trace for page in expected), trace[-6000:]
                assert all(word not in trace for word in FORBIDDEN), trace[-6000:]
                assert "Standard Book" in trace and "1h 20m  60%" in trace, trace[-6000:]
                assert contents(sd) == before, "Local-only mode mutated SD files"
        print("Clean Dessen: offline navigation, standard durations, moved/revoked pairing and SD preservation PASS")

if __name__ == "__main__":
    main(*sys.argv[1:3])
