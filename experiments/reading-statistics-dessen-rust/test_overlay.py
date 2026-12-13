"""Native overlay tests: parse PNG chunks and DEFLATE, exercise actual clean Dessen."""
import json
import os
import re
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

def check_png(data,w,h,position,metrics=7):
    assert data[:8]==b"\x89PNG\r\n\x1a\n"
    chunks={};pos=8
    while pos<len(data):
        n,kind=struct.unpack_from(">I4s",data,pos)
        body=data[pos+8:pos+8+n]
        assert zlib.crc32(kind+body)==struct.unpack_from(">I",data,pos+8+n)[0]
        chunks[kind]=body;pos+=n+12
    assert pos==len(data) and chunks[b"IEND"]==b""
    assert struct.unpack_from(">IIBB",chunks[b"IHDR"])==(w,h,2,3)
    assert chunks[b"tRNS"]==b"\0\xff\xff"
    raw=zlib.decompress(chunks[b"IDAT"])
    stride=1+(w+3)//4
    assert len(raw)==h*stride
    assert all(raw[i*stride]==0 for i in range(h))
    active=[i for i in range(h) if any(raw[i*stride+1:(i+1)*stride])]
    metalio=(w,h)==(684,1216)
    top_margin,bottom_margin=(60,95) if metalio else (40,64)
    assert active and active[0]>=top_margin and active[-1]<h-bottom_margin
    if position==1: assert active[0]==top_margin
    elif position==2: assert abs(active[0]+active[-1]-(h-1))<=(2 if metalio else 1)
    else: assert active[-1]==h-bottom_margin-1
    if metalio:
        # The card spans the physical canvas, not the centered logical UI rectangle.
        mid=raw[active[len(active)//2]*stride:(active[len(active)//2]+1)*stride]
        visible=[x for x in range(w) if (mid[1+x//4]>>(6-2*(x%4)))&3]
        assert (visible[0],visible[-1])==(18,665)
        expected=(44+metrics*30)*3//2
        assert abs(len(active)-expected)<=1,(len(active),expected)
    assert not any(raw[:stride]) and not any(raw[-stride:])
    assert any(b==0x55 for b in raw) and any(b==0xaa for b in raw)
    return active

def run_clean(host,app,sd,keys,screen="480x800",board="buttons"):
    env=dict(os.environ,DESSEN_FS_ROOT=str(sd),DESSEN_BOARD=board,DESSEN_SCREEN=screen,DESSEN_HINTS="1")
    p=subprocess.run([host,app],input=keys,env=env,capture_output=True,timeout=30)
    trace=p.stdout.decode(errors="replace")
    assert p.returncode==0,(p.returncode,p.stderr,trace[-2000:])
    if "DESSEN_PAINT" in env:
        margin=re.search(rb"MEASURE heap \d+ stack \d+ free (\d+)",p.stderr)
        assert margin and int(margin[1])>=1024,p.stderr
        print("Overlay guest stack margin:",int(margin[1]))
    return trace

def main(host,app,renderer):
    with tempfile.TemporaryDirectory() as td:
        root=Path(td);pngs=root/"pngs";pngs.mkdir()
        subprocess.run([renderer,str(pngs)],check=True)
        for path in pngs.glob("*.png"):
            w,h,b,d,t=path.stem.split("-")
            check_png(path.read_bytes(),int(w),int(h),int(t))
        assert len(list(pngs.glob("*.png")))==252
        sd=root/"sd";folder=sd/"app";folder.mkdir(parents=True);(sd/".crosspoint").mkdir()
        history=sd/".crosspoint"/"reading_sessions.jsonl"
        history.write_text(json.dumps(dict(doc="a"*32,start=int(time.time()),secs=3900,tz=0,to=10000,title="Book"))+"\n")
        prefs=folder/"web-settings.json";owner=sd/"rs-overlay-owner.png";pending=sd/"rs-overlay-pending.png";legacy=folder/"web-overlay.png";live=sd/"sleep-overlay.png"
        prefs.write_text(json.dumps(dict(border="Receipt",decorator="Airplanes",device="xteink_x4",source="Device",position="Bottom",goal=60,yearGoal=25,mask=127)))
        wallpaper=sd/"sleep.bmp";wallpaper.write_bytes(b"ORIGINAL WALLPAPER")
        before=history.read_bytes()
        trace=run_clean(host,app,sd,b"pccpcbb")
        assert trace.index("Generating Sleep Overlay")<trace.index("Overlay refreshed"),trace[-4000:]
        assert "Receipt" in trace and "Airplanes" in trace and "60 min" in trace
        assert live.read_bytes()==owner.read_bytes()
        check_png(live.read_bytes(),480,800,0)
        data=json.loads(prefs.read_text());assert data["mask"]==127 and data["yearGoal"]==25 and data["device"]=="xteink_x4"
        assert history.read_bytes()==before and wallpaper.read_bytes()==b"ORIGINAL WALLPAPER"
        # Back without Apply is read-only; shared preferences survive.
        old=live.read_bytes();trace=run_clean(host,app,sd,b"pcbb")
        assert live.read_bytes()==old
        # An old matching WebUI copy is accepted and migrated.
        legacy.write_bytes(old);owner.unlink()
        trace=run_clean(host,app,sd,b"pcpcbb")
        assert "Overlay refreshed" in trace and live.read_bytes()==owner.read_bytes(),trace[-5000:]
        assert not legacy.exists() and not pending.exists()
        # Interrupted final owner write: pending survives and matches live.
        old=live.read_bytes()
        pending.write_bytes(old);owner.write_bytes(b"OLD OWNER")
        trace=run_clean(host,app,sd,b"pcpcbb")
        assert "Overlay refreshed" in trace and live.read_bytes()==owner.read_bytes(),trace[-5000:]
        assert not pending.exists()
        old=live.read_bytes()
        # Simulate removing/reinstalling app-local files. The owner survives.
        prefs_data=prefs.read_bytes()
        for f in folder.iterdir():
            if f.is_file():f.unlink()
        assert owner.read_bytes()==old
        prefs.write_bytes(prefs_data)
        trace=run_clean(host,app,sd,b"pcpcbb")
        assert "Overlay refreshed" in trace and live.read_bytes()==owner.read_bytes(),trace[-5000:]
        old=live.read_bytes()
        # Existing external overlay must never be overwritten or removed.
        live.write_bytes(b"FOREIGN")
        trace=run_clean(host,app,sd,b"pccpcbb")
        assert "Another PNG overlay exists" in trace and live.read_bytes()==b"FOREIGN"
        live.write_bytes(old)
        # Disable the owned overlay; underlying wallpaper and native login unchanged.
        trace=run_clean(host,app,sd,b"pccpcbb")
        assert trace.index("Removing Sleep Overlay")<trace.index("Overlay off") and not live.exists()
        assert not owner.exists() and not pending.exists()
        assert wallpaper.read_bytes()==b"ORIGINAL WALLPAPER" and history.read_bytes()==before
        (sd/"sleep-overlay.bmp").write_bytes(b"FOREIGN BMP")
        trace=run_clean(host,app,sd,b"pccpcbb")
        assert "Another BMP overlay takes priority" in trace and not live.exists()
        assert (sd/"sleep-overlay.bmp").read_bytes()==b"FOREIGN BMP"
        (sd/"sleep-overlay.bmp").unlink()
        # Main pages are local even when a web snapshot exists.
        snapshot=folder/"web-overlay-stats.json"
        snapshot.write_text(json.dumps(dict(version=1,day=int(time.time())//86400,total=987654,today=600,month=7200,streak=7,books=13,annual=12)))
        trace=run_clean(host,app,sd,b"nnnnb")
        assert "WebUI snapshot" not in trace and "Sleep Overlay" not in trace
        assert "Server Statistics" not in trace
        data=json.loads(prefs.read_text());data.update(source="All devices",mask=127);prefs.write_text(json.dumps(data))
        trace=run_clean(host,app,sd,b"pccpcbb")
        assert "Overlay refreshed" in trace and "WebUI snapshot" in trace and "Yearly book goal" in trace,trace[-4500:]
        check_png(live.read_bytes(),480,800,0)
        old=live.read_bytes();snapshot.unlink()
        trace=run_clean(host,app,sd,b"pcpcbb")
        assert "Server stats unavailable" in trace and "Reading Statistics > Server" in trace
        assert live.read_bytes()==old
        # Goal dialogs: explicit physical adjustments and cancel restore.
        data=json.loads(prefs.read_text());data.update(source="Device",goal=60,yearGoal=25,position="Bottom");prefs.write_text(json.dumps(data))
        trace=run_clean(host,app,sd,b"pc"+b"n"*8+b"cnnpc"+b"n"*5+b"cbb")
        assert "Set Daily Goal" in trace and "65 min" in trace,trace[-5000:]
        assert json.loads(prefs.read_text())["goal"]==65
        trace=run_clean(host,app,sd,b"pc"+b"n"*8+b"cnb"+b"n"*5+b"cbb")
        assert json.loads(prefs.read_text())["goal"]==65
        # Without a server snapshot, the target is still editable and saved
        # immediately on Apply, without publishing an overlay or inventing progress.
        trace=run_clean(host,app,sd,b"pc"+b"n"*9+b"cncbb")
        assert "Set Yearly Book Goal" in trace and json.loads(prefs.read_text())["yearGoal"]==26,trace[-5000:]
        assert "Overlay refreshed" not in trace
        # Annual goal edit with a dated server snapshot.
        snapshot.write_text(json.dumps(dict(version=1,day=int(time.time())//86400,total=987654,today=600,month=7200,streak=7,books=13,annual=12)))
        data=json.loads(prefs.read_text());data["source"]="All devices";prefs.write_text(json.dumps(data))
        trace=run_clean(host,app,sd,b"pc"+b"n"*10+b"cnc"+b"n"*4+b"cbb")
        assert "Set Yearly Book Goal" in trace and json.loads(prefs.read_text())["yearGoal"]==27,trace[-5000:]
        # Touch whole goal row opens the same dialog. Locate drawn rectangles
        # dynamically, then tap + and Apply.
        def button_tap(trace,label):
            frame=trace.split("refresh")[-2]
            lines=frame.splitlines()
            for i in range(len(lines)-1,-1,-1):
                line=lines[i]
                if re.match(r"text \d+,\d+ "+re.escape(label)+r"$",line):
                    for prev in reversed(lines[:i]):
                        m=re.match(r"stroke (\d+),(\d+) (\d+)x(\d+) w1$",prev)
                        if m:
                            x,y,w,h=map(int,m.groups())
                            return f"t{x+w//2},{y+h//2};".encode()
            raise AssertionError((label,frame))
        trace=run_clean(host,app,sd,b"p",board="both")
        assert "480 x 800 - Back" not in trace
        goal=button_tap(trace,"Daily goal")
        trace=run_clean(host,app,sd,b"p"+goal,board="both")
        assert "Set Daily Goal" in trace
        plus=button_tap(trace,"+");apply=button_tap(trace,"Apply")
        trace=run_clean(host,app,sd,b"p"+goal+plus+apply,board="both")
        save=button_tap(trace,"Save & Refresh Overlay")
        trace=run_clean(host,app,sd,b"p"+goal+plus+apply+save+b"b",board="both")
        assert json.loads(prefs.read_text())["goal"]==70
        assert "480 x 800 - Back" not in trace
        assert "Overlay refreshed" in trace
        assert "WebUI snapshot" in trace
        print("Daily/yearly goal modal: physical increment, cancel, touch + and Apply PASS")
        data=json.loads(prefs.read_text());data.update(source="Device",device="metalio_eink4_plus",position="Bottom");prefs.write_text(json.dumps(data))
        for screen in ("456x810","456x811","684x1216"):
            trace=run_clean(host,app,sd,b"pcpcbb",screen=screen)
            assert "Overlay refreshed" in trace,trace[-5000:]
            check_png(live.read_bytes(),684,1216,0,metrics=6)
            assert json.loads(prefs.read_text())["device"]=="metalio_eink4_plus"
            assert live.read_bytes()==owner.read_bytes()
        # The actual Metalio reports a 454x802 drawable area inside a 456x811
        # logical panel. Exercise the real guest ABI with nonzero safe insets.
        host_root=Path(host).resolve().parents[1]
        sdk=Path(__file__).resolve().parents[2]/"freeink-sdk"
        source=(host_root/"host/main.cpp").read_text()
        needle='  if (const char* board = getenv("DESSEN_BOARD")) {'
        assert source.count(needle)==1
        fixture=root/"safe_area_host.cpp"
        fixture.write_text(source.replace(needle,'  screen.safeArea = {1, 1, 8, 1};\n'+needle))
        safe_host=root/"safe_area_host"
        subprocess.run(["c++","-std=c++17","-O2","-Ivm","-Isdk","-Ifreeink","-Ihost",
                        "-I"+str(sdk/"libs/ui/FreeInkUI/include"),str(fixture),
                        "freeink/DessenFreeInk.cpp","host/DesktopServices.cpp","build/dessen_vm.o",
                        "-lcrypto","-o",str(safe_host)],cwd=host_root,check=True)
        trace=run_clean(str(safe_host),app,sd,b"pcpcbb",screen="456x811")
        assert "Overlay refreshed" in trace,trace[-5000:]
        check_png(live.read_bytes(),684,1216,0,metrics=6)
        assert live.read_bytes()==owner.read_bytes()
        print("Metalio 454x802 safe-area overlay generated at 684x1216: PASS")
    print("Native transparent PNG, shared preferences, wallpaper safety, ownership and manual update PASS")

if __name__=="__main__":
    main(*sys.argv[1:4])
