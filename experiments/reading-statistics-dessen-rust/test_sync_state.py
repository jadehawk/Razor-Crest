#!/usr/bin/env python3
"""Cache freshness, explicit refresh and app-owned Web PIN regression checks."""
import json
import sys
import tempfile
import time
from pathlib import Path
from test_sync import fixture, run, TOKEN, PAIR_CODE

def overview(seconds, timestamp):
    return dict(source="server",total_seconds=seconds,month_seconds=seconds,month_active_days=8,
                current_streak=5,books=13,sessions=19,page_turns=327,best_day_seconds=1800,
                daily_average_seconds=900,synced_at=timestamp,fetched_at=timestamp)

def main(host, app):
    with tempfile.TemporaryDirectory() as td:
        root=Path(td)
        directory=root/".crosspoint"/"plugins"/"reading-statistics"
        directory.mkdir(parents=True)
        token=root/".crosspoint"/"reading-statistics-token.json"
        token.write_text(json.dumps(dict(token=TOKEN)))
        cache=directory/"server-overview.json"
        preference=directory/"stats-settings"
        now=int(time.time())
        stale=overview(3600,now-43230)
        network=root/"network"
        fixture(network,"overview",overview(7200,now))
        fixture(network,"login-code",dict(user_code=PAIR_CODE,expires_in=86400))
        cache.write_text(json.dumps(stale))
        previous=cache.read_bytes()
        # Reopen paired on the X3-shaped screen without Web Login data or input.
        import os
        # Refresh ages must fit the 24-byte label on both touch and X3 screens.
        for x3 in (False, True):
            if x3: os.environ["DESSEN_TEST_X3"]="1"
            try:
                for age, expected in ((0, "Just now"), (330, "5m ago"),
                                      (3630, "1h ago"), (7230, "2h ago"),
                                      (86430, "1d ago"), (8640030, "100d ago")):
                    cache.write_text(json.dumps(overview(3600,int(time.time())-age)))
                    trace=run(host,app,root,keys=b"ub",touch=not x3,portrait=True,installed=True)
                    assert "Last refresh: "+expected in trace, trace[-5000:]
                cache.write_text(json.dumps(overview(3600,0)))
                trace=run(host,app,root,keys=b"ub",touch=not x3,portrait=True,installed=True)
                assert "Last refresh: Never" in trace, trace[-5000:]
                cache.write_text(previous.decode())
                os.environ["DESSEN_TEST_NO_TIME"]="1"
                try:
                    trace=run(host,app,root,keys=b"ub",touch=not x3,portrait=True,installed=True)
                    assert "Last refresh: No clock" in trace, trace[-5000:]
                finally:
                    os.environ.pop("DESSEN_TEST_NO_TIME",None)
            finally:
                os.environ.pop("DESSEN_TEST_X3",None)
        cache.write_bytes(previous)
        os.environ["DESSEN_TEST_X3"]="1"
        try:
            for _ in range(3):
                launched=run(host,app,root,keys=b"",portrait=True,installed=True)
                assert "THIS MONTH" in launched and "ALL TIME" in launched and "refresh" in launched
            for malformed in (b"", b'{"source":"server"}', b'{"source":"server","total_seconds":42949672960}', b'{"source":"server","books":'):
                cache.write_bytes(malformed)
                launched=run(host,app,root,keys=b"",portrait=True,installed=True)
                assert "THIS MONTH" in launched and "N/A" in launched and "refresh" in launched
            cache.write_bytes(previous)
        finally:
            os.environ.pop("DESSEN_TEST_X3",None)
        run(host,app,root,network,keys=b"b",installed=True)
        assert cache.read_bytes()==previous, "Automatic refresh must start disabled"
        prompt=run(host,app,root,network,keys=b"uc",installed=True)
        assert "Enable Auto Sync?" in prompt and "Wi-Fi" in prompt
        assert not preference.exists() and cache.read_bytes()==previous
        cancelled=run(host,app,root,network,keys=b"ucb",installed=True)
        assert not preference.exists() and cache.read_bytes()==previous
        trace=run(host,app,root,network,keys=b"uccdd",installed=True)
        assert preference.read_bytes()==b"\1"
        assert trace.index("Enable Auto Sync?") < trace.index("Refreshing server statistics...")
        assert "Refreshing server statistics..." in trace
        assert json.loads(cache.read_text())["month_seconds"]==7200
        assert json.loads(cache.read_text())["fetched_at"]>=now
        fresh=cache.read_bytes()
        # Firmware invalidates the overview whenever the credential is written.
        # Legacy migration must precede caching; a bound credential must never
        # be rewritten by a refresh, even when its contents would be identical.
        assert json.loads(token.read_text()).get("reader")
        assert token.stat().st_mtime_ns <= cache.stat().st_mtime_ns
        os.utime(token, (now-1000, now-1000))
        bound=token.stat().st_mtime_ns
        for age, should_fetch in ((43140,False),(43230,True),(0,False)):
            cache.write_text(json.dumps(overview(7200,int(time.time())-age)))
            trace=run(host,app,root,network,keys=b"b",installed=True)
            assert ("Refreshing server statistics..." in trace)==should_fetch
            assert token.stat().st_mtime_ns==bound, "Refresh rewrote the bound credential"
            assert cache.exists()
        cache.write_bytes(fresh)
        preference.write_bytes(b"\0")
        fixture(network,"overview",overview(9999,now))
        enabled=run(host,app,root,network,keys=b"uccdd",installed=True)
        assert preference.read_bytes()==b"\1" and cache.read_bytes()==fresh
        assert "Enable Auto Sync?" in enabled and "Refreshing server statistics..." not in enabled
        run(host,app,root,network,keys=b"b",installed=True)
        assert cache.read_bytes()==fresh, "Fresh data should not refresh automatically"
        fixture(network,"overview",overview(9999,now))
        trace=run(host,app,root,network,keys=b"udub",installed=True)
        assert cache.read_bytes()==fresh and "Refreshing server statistics..." not in trace
        assert trace.count("THIS MONTH")==2, "Back on Server Sync must exit directly"
        cache.write_text(json.dumps(stale))
        previous=cache.read_bytes()
        failed=run(host,app,root,keys=b"b",installed=True)
        assert failed.count("Refreshing server statistics...")==1, "Failed refresh must not restart the workflow"
        assert cache.read_bytes()==previous and token.exists()
        fixture(network,"overview",dict(source="server",total_seconds=0))
        run(host,app,root,network,keys=b"b",installed=True)
        assert cache.read_bytes()==previous, "Malformed success must not overwrite valid cache"
        checkpoint=directory/"history-upload-v1"
        checkpoint.write_bytes(b"keep checkpoint")
        for status in (403,500,401):
            fixture(network,"overview",{},status=status)
            rejected=run(host,app,root,network,keys=b"",installed=True,portrait=True)
            if status==401:
                assert "Re-pairing Required" in rejected and "Re-pair Reader" in rejected
                assert not token.exists() and not cache.exists()
                assert "Re-pairing Required" in run(host,app,root,network,keys=b"",installed=True,portrait=True)
                token.write_text(json.dumps(dict(token=TOKEN)))
                (directory/"reader-repair").write_bytes(b"0")
                cache.write_bytes(previous)
            else:
                assert token.exists() and cache.read_bytes()==previous
            assert checkpoint.read_bytes()==b"keep checkpoint"
        (network/"sync.techy-notes.com/api/device/overview.status").unlink()
        checkpoint.unlink()
        preference.write_bytes(b"\0")
        fixture(network,"overview",overview(10800,now))
        trace=run(host,app,root,network,keys=b"udub",installed=True)
        assert cache.read_bytes()==previous and "Refreshing server statistics..." not in trace
        prompt=run(host,app,root,network,keys=b"unc",installed=True)
        assert "Sync with server?" in prompt and cache.read_bytes()==previous
        run(host,app,root,network,keys=b"uncb",installed=True)
        assert cache.read_bytes()==previous
        confirmed=run(host,app,root,network,keys=b"uncc",installed=True)
        assert confirmed.index("Sync with server?") < confirmed.index("Refreshing server statistics...")
        assert json.loads(cache.read_text())["month_seconds"]==10800
        # Full automatically regenerates only an existing, owned PNG. The
        # preferences file and unrelated wallpaper remain byte-for-byte intact.
        import struct
        if struct.unpack_from("<I",Path(app).read_bytes(),4)[0]>=128*1024:
            live=root/"sleep-overlay.png";owner=root/"rs-overlay-owner.png"
            prefs=directory/"web-settings.json";wallpaper=root/"sleep.bmp"
            settings=json.dumps(dict(source="All devices",mask=97,goal=60,yearGoal=42,
                                     device="picco",position="Middle",border="Receipt",decorator="Cats"))
            prefs.write_text(settings);wallpaper.write_bytes(b"USER WALLPAPER")
            old=b"owned previous PNG";live.write_bytes(old);owner.write_bytes(old)
            fixture(network,"overview",{**overview(14400,now),"today_seconds":1800,"books_finished":5,
                    "finished_this_year":3,"finished_year":time.gmtime().tm_year})
            run(host,app,root,network,keys=b"uncc",installed=True,portrait=True,touch=True)
            png=live.read_bytes()
            assert png.startswith(b"\x89PNG\r\n\x1a\n") and owner.read_bytes()==png
            assert prefs.read_text()==settings and wallpaper.read_bytes()==b"USER WALLPAPER"
            fixture(network,"overview",{**overview(18000,now),"today_seconds":3600,"books_finished":6,
                    "finished_this_year":4,"finished_year":time.gmtime().tm_year})
            run(host,app,root,network,keys=b"uncc",installed=True,portrait=True,touch=True)
            new=live.read_bytes()
            assert new!=png and owner.read_bytes()==new
            fixture(network,"overview",{},status=500)
            run(host,app,root,network,keys=b"uncc",installed=True,portrait=True)
            assert live.read_bytes()==new and owner.read_bytes()==new
            fixture(network,"overview",overview(21600,now))
            (network/"sync.techy-notes.com/api/device/overview.status").unlink()
            live.write_bytes(b"FOREIGN")
            run(host,app,root,network,keys=b"uncc",installed=True,portrait=True)
            assert live.read_bytes()==b"FOREIGN" and owner.read_bytes()==new
            live.unlink()
            run(host,app,root,network,keys=b"uncc",installed=True,portrait=True)
            assert not live.exists()
            # Stale-cache automatic refresh follows the same publication path.
            live.write_bytes(new);owner.write_bytes(new)
            preference.write_bytes(b"\1")
            cache.write_text(json.dumps(stale))
            run(host,app,root,network,keys=b"",installed=True,portrait=True)
            assert live.read_bytes()!=new and live.read_bytes().startswith(b"\x89PNG")
            assert owner.read_bytes()==live.read_bytes() and prefs.read_text()==settings
            preference.write_bytes(b"\0")
            # A device-source overlay ignores changed remote totals.
            prefs.write_text(json.dumps(dict(source="Device",mask=32,device="picco")))
            live.write_bytes(old);owner.write_bytes(old)
            run(host,app,root,network,keys=b"uncc",installed=True,portrait=True)
            local=live.read_bytes()
            assert local.startswith(b"\x89PNG") and local==owner.read_bytes()
            fixture(network,"overview",overview(28800,now))
            run(host,app,root,network,keys=b"uncc",installed=True,portrait=True)
            assert live.read_bytes()==local
            live.unlink();owner.unlink();prefs.unlink();wallpaper.unlink()
            print("Automatic paired overlay refresh, ownership, failure, disabled, preferences and Device source: PASS")
        # A successful transport with a malformed batch must recover by using
        # the independent overview and calendar requests.
        import struct
        fixture(network,"overview",{**overview(12600,now),"calendar_version":1})
        calendar=b"RCA1"+struct.pack("<II",20782,1)+bytes(16+371*6)
        (network/"sync.techy-notes.com/api/device/calendar").write_bytes(calendar)
        os.environ["DESSEN_TEST_TRUNCATED_BATCH"]="1"
        try:
            recovered=run(host,app,root,network,keys=b"uncc",installed=True)
            assert json.loads(cache.read_text())["month_seconds"]==12600
            assert (directory/"server-calendar.bin").read_bytes()[:2254]==calendar
            assert recovered.count("calendar-request")==2
            assert (directory/"refresh-diagnostic").read_bytes()==b"overview cached"
        finally:
            os.environ.pop("DESSEN_TEST_TRUNCATED_BATCH",None)
        prompt=run(host,app,root,network,keys=b"unnc",installed=True)
        assert "Generate a web login?" in prompt
        assert not (directory/"web-login.json").exists()
        confirmed=run(host,app,root,network,keys=b"unncc",installed=True)
        assert "Generating web login..." in confirmed and PAIR_CODE in confirmed
        saved=json.loads((directory/"web-login.json").read_text())
        assert saved["user_code"]==PAIR_CODE and saved["expires_at"]>now
        offline=run(host,app,root,keys=b"unnc",installed=True)
        assert PAIR_CODE in offline, "Web PIN must survive application restart"
        assert TOKEN not in offline and json.loads(token.read_text())["token"]==TOKEN
        # The legacy single-request path must handle 401 as well as a batch.
        checkpoint.write_bytes(b"keep checkpoint")
        fixture(network,"overview",{},status=401)
        os.environ["DESSEN_TEST_NO_BATCH"]="1"
        try:
            failed=run(host,app,root,network,keys=b"uncc",installed=True)
            assert "Re-pairing Required" in failed and not token.exists()
            assert not (directory/"web-login.json").exists()
            assert checkpoint.read_bytes()==b"keep checkpoint"
        finally:
            os.environ.pop("DESSEN_TEST_NO_BATCH",None)
        (network/"sync.techy-notes.com/api/device/overview.status").unlink()
        fixture(network,"overview",overview(10800,now))
        from test_sync import CODE
        fixture(network,"code",dict(device_code=CODE,user_code=PAIR_CODE))
        fixture(network,"token",dict(access_token=TOKEN))
        repaired=run(host,app,root,network,keys=b"cccbb",installed=True,portrait=True)
        assert token.exists() and "Approve code in the web portal" in repaired,repaired[-3500:]
        assert (directory/"reader-repair").read_bytes()==b"0"
        assert "Re-pairing Required" not in run(host,app,root,network,keys=b"",installed=True)
        assert checkpoint.read_bytes()==b"keep checkpoint"
        fixture(network,"login-code",{},status=401)
        failed=run(host,app,root,network,keys=b"unncc",installed=True)
        assert "Re-pairing Required" in failed and not token.exists()
        assert checkpoint.read_bytes()==b"keep checkpoint"
    print("Generic refresh, failure cleanup, account cache, Web PIN and re-pair recovery: PASS")

if __name__=="__main__":
    main(*sys.argv[1:3])
