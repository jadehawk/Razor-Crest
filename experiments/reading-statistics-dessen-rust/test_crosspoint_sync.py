#!/usr/bin/env python3
"""Configured account provider: no guest credentials, offline cache and refresh."""
import json
import os
import re
from pathlib import Path
import struct
import sys
import tempfile
from test_sync import run

def seal(data):
    h=14695981039346656037
    for b in data:
        h=((h^b)*1099511628211)&0xffffffffffffffff
    return data+struct.pack("<Q",h)

def main(host, app):
    with tempfile.TemporaryDirectory() as tmp:
        root=Path(tmp)
        sd=root/"sd"
        cache=sd/"app"/"crosspoint-overview.bin"
        cache.parent.mkdir(parents=True)
        (sd/".crosspoint").mkdir()
        identity=sd/".crosspoint"/"test-kosync-account.bin"
        identity.write_bytes(b"account1")
        network=root/"network"
        endpoint=network/"configured.test"/"api"/"v1"/"stats"/"overview?tz=0&days=365"
        endpoint.parent.mkdir(parents=True)
        payload=dict(seconds=7200,week_seconds=3600,reading_days=12,current_streak=3,
                     books_finished=5,finished_this_year=3,sessions=8,longest_streak=7,today_seconds=1800,anchor_day=9818,days=365,history_b64="AA==")
        endpoint.write_text(json.dumps(payload))
        unsupported=run(host,app,sd,keys=b"ub")
        assert "Use - KOSYNC Account" not in unsupported
        os.environ["DESSEN_TEST_KOSYNC"]="1"
        # All three boxes have distinct bounds; the actions stay in their
        # own section and the preferences remain below. Exercise touch routing
        # at the actual drawn location, not the old flat-list geometry.
        for portrait in (False,True):
            grouped=run(host,app,sd,keys=b"u",touch=True,portrait=portrait)
            frame=grouped.split("\nrefresh\n")[-2]
            panels=[tuple(map(int,m)) for m in re.findall(r"stroke 18,(\d+) (\d+)x(\d+) w1",frame)]
            assert len(panels)==3 and all(a[0]+a[2]<b[0] for a,b in zip(panels,panels[1:])),frame
            assert panels[-1][0]+panels[-1][2] < (800 if portrait else 480)
            def label_y(label):
                return int(re.search(r"text \d+,(\d+) "+re.escape(label)+r"\n",frame)[1])
            assert label_y("Connection")<label_y("Not connected")<label_y("Sync Actions")<label_y("Use - Techy-Notes Server")<label_y("Use - KOSYNC Account")<label_y("Preferences")<label_y("Auto-fetch server statistics"),frame
            for label,expected in (("Use - Techy-Notes Server","Generate a pairing code?"),("Use - KOSYNC Account","Use configured sync account?")):
                os.environ["DESSEN_TEST_SETTINGS_TAP_Y"]=str(label_y(label)+5)
                try:
                    tapped=run(host,app,sd,keys=b"uS",touch=True,portrait=portrait)
                    assert expected in tapped,tapped[-2500:]
                finally:
                    os.environ.pop("DESSEN_TEST_SETTINGS_TAP_Y",None)
        prompt=run(host,app,sd,network,keys=b"unc")
        assert "Use configured sync account?" in prompt and "https://sync.crosspointreader.com" in prompt and "https://configured.test" in prompt, prompt[-3500:]
        run(host,app,sd,network,keys=b"uncb")
        assert not cache.exists()
        # Narrow portrait touch: full URL block must end above the buttons.
        os.environ["DESSEN_TEST_NARROW"]="1"
        os.environ["DESSEN_TEST_WRAP"]="1"
        try:
            portrait=run(host,app,sd,network,keys=b"unc",touch=True,portrait=True)
            frame=portrait.split("\nrefresh\n")[-2]
            url=re.search(r"text \d+,(\d+) https://sync\.crosspointreader\.com",frame)
            buttons=re.findall(r"stroke \d+,(\d+) \d+x62 w2",frame)
            assert url and len(buttons)==2 and buttons[0]==buttons[1],frame
            # The narrow fixture uses a 22px small font. Reserve both lines.
            assert int(buttons[0])>=int(url[1])+2*22+16,frame
            # Old center tap does nothing; the relocated Cancel dismisses.
            cancelled=run(host,app,sd,network,keys=b"uncYK",touch=True,portrait=True)
            final=cancelled.split("\nrefresh\n")[-2]
            assert not cache.exists() and "configured-sync request verified" not in cancelled
            assert "Settings" in final and "Use configured sync account?" not in final,final
            accepted=run(host,app,sd,network,keys=b"uncJb",touch=True,portrait=True)
            assert cache.exists() and "configured-sync request verified" in accepted
            assert accepted.index("Connecting to Wi-Fi...") < accepted.index("Connection established") < accepted.index("configured-sync request verified")
            assert accepted.count("Connection established")==1
            assert "Syncing with server." in accepted
            assert "Active Days" in accepted and "Reading Days" not in accepted
            cache.unlink()
        finally:
            os.environ.pop("DESSEN_TEST_NARROW",None)
            os.environ.pop("DESSEN_TEST_WRAP",None)
        trace=run(host,app,sd,network,keys=b"unccb")
        assert cache.exists() and "configured-sync request verified" in trace, trace[-5000:]
        saved=cache.read_bytes()
        assert len(saved)==64 and saved[:12]==b"CPO3account1"
        assert struct.unpack_from("<7I",saved,12)[:6]==(7200,3600,12,3,5,8)
        assert "LAST 7 DAYS" in trace and "Finished" in trace, trace[-4000:]
        assert struct.unpack_from("<2I",saved,40)==(7,1800)
        assert struct.unpack_from("<I",saved,48)==(3,)
        for label,value in (("Best Streak","7d"),("Read Today","30m")):
            assert re.search(r"text \d+,\d+ "+label+r"\ntext \d+,\d+ "+value+r"\n",trace),trace[-4000:]
        assert not (sd/".crosspoint"/"reading-statistics-token.json").exists()
        offline=run(host,app,sd,keys=b"ub")
        assert "LAST 7 DAYS" in offline and "Custom Sync Server" in offline
        assert "Auto-fetch server statistics" in offline and "Upload & refresh" not in offline and "Open Web Stats" not in offline
        assert "configured-sync request verified" not in offline
        assert cache.read_bytes()==saved
        assert "Best Streak" in offline and "Read Today" in offline
        # Upgrade without re-pairing: v1 cache has no new metrics.
        legacy=b"CPO1"+saved[4:40]
        cache.write_bytes(seal(legacy))
        old=run(host,app,sd,keys=b"ub")
        assert "LAST 7 DAYS" in old and "Connected via KOSync" in old
        for label in ("Best Streak","Read Today"):
            assert re.search(r"text \d+,\d+ "+label+r"\ntext \d+,\d+ N/A\n",old)
        cache.write_bytes(saved)
        # Missing optional statistics do not fail the entire refresh.
        endpoint.write_text(json.dumps({k:v for k,v in payload.items() if k not in ("longest_streak","today_seconds")}))
        missing=run(host,app,sd,network,keys=b"uccb")
        assert struct.unpack_from("<2I",cache.read_bytes(),40)==(0xffffffff,0xffffffff)
        assert "LAST 7 DAYS" in missing
        cache.write_bytes(saved)
        endpoint.write_text(json.dumps(payload))
        endpoint.with_name(endpoint.name+".status").write_text("401")
        failed=run(host,app,sd,network,keys=b"uccb")
        assert cache.read_bytes()==saved
        assert "Sync authentication rejected." in failed
        endpoint.with_name(endpoint.name+".status").unlink()
        endpoint.with_name(endpoint.name+".status").write_text("404")
        unsupported_api=run(host,app,sd,network,keys=b"uccb")
        assert "Statistics API not supported." in unsupported_api and cache.read_bytes()==saved
        endpoint.with_name(endpoint.name+".status").unlink()
        endpoint.write_text(json.dumps(dict(seconds=5)))
        failed=run(host,app,sd,network,keys=b"uccb")
        assert cache.read_bytes()==saved and "Statistics API response invalid." in failed
        endpoint.write_text(json.dumps(dict(payload,seconds=10800,week_seconds=7200)))
        run(host,app,sd,network,keys=b"uccb")
        assert struct.unpack_from("<2I",cache.read_bytes(),12)==(10800,7200)
        if struct.unpack_from("<I",Path(app).read_bytes(),4)[0]>=128*1024:
            live=sd/"sleep-overlay.png";owner=sd/"rs-overlay-owner.png"
            prefs=cache.parent/"web-settings.json"
            prefs.write_text(json.dumps(dict(source="All devices",mask=32,position="Top")))
            live.write_bytes(b"previous");owner.write_bytes(b"previous")
            run(host,app,sd,network,keys=b"uccb",portrait=True)
            png=live.read_bytes()
            assert png.startswith(b"\x89PNG") and owner.read_bytes()==png
            live.unlink();owner.unlink();prefs.unlink()
            print("Automatic configured KOSync overlay refresh: PASS")
        for address,name in (("https://sync.crosspointreader.com","CrossPoint Sync"),("https://sync.techy-notes.com","Techy-Notes Sync"),("http://192.168.1.2:8080","Custom Sync Server")):
            (sd/".crosspoint"/"test-kosync-server.txt").write_text(address)
            named=run(host,app,sd,keys=b"ub")
            assert name in named and address in named
            assert "Connected via KOSync" in named
        os.environ["DESSEN_TEST_KOSYNC_RETRY"]="1"
        try:
            retry=run(host,app,sd,network,keys=b"uccccub")
            assert "Network request failed. Retry." in retry
            frames=retry.split("\nrefresh\n")
            assert "Server Statistics" in frames[-3] and "Settings" in frames[-2], retry[-4500:]
            assert "Network request failed" not in frames[-2] and "Server refresh failed" not in frames[-2]
        finally:
            os.environ.pop("DESSEN_TEST_KOSYNC_RETRY",None)
        # A stale snapshot triggers automatic refresh using the same account.
        stale=bytearray(cache.read_bytes()[:-8])
        stale[36:40]=bytes(4)
        cache.write_bytes(seal(stale))
        (sd/"app"/"stats-settings").write_bytes(b"\1")
        auto=run(host,app,sd,network,keys=b"b")
        assert "configured-sync request verified" in auto
        assert struct.unpack_from("<2I",cache.read_bytes(),12)==(10800,7200)
        # A new configured account never displays the previous account's cache.
        identity.write_bytes(b"account2")
        changed=run(host,app,sd,network,keys=b"ub")
        assert "Not connected" in changed and "LAST 7 DAYS" not in changed
        assert "configured-sync request verified" not in changed
        assert not cache.exists()
        run(host,app,sd,network,keys=b"unccb")
        assert cache.read_bytes()[4:12]==b"account2"
        identity.unlink()
        removed=run(host,app,sd,keys=b"ub")
        assert "Not connected" in removed and "LAST 7 DAYS" not in removed
        assert "Use - KOSYNC Account" not in removed and not cache.exists()
        identity.write_bytes(b"account2")
        run(host,app,sd,network,keys=b"unccb")
        run(host,app,sd,keys=b"uncc")
        assert not cache.exists()
        assert not (sd/".crosspoint"/"reading-statistics-token.json").exists()
        assert identity.exists()
        cache.write_bytes(saved[:-1]+bytes([saved[-1]^1]))
        bad=run(host,app,sd,keys=b"ub")
        assert "Not connected" in bad
    print("Native configured-account provider, cache, refresh, account changes and disconnect: PASS")

if __name__=="__main__":
    main(*sys.argv[1:3])
