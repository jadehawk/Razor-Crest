#!/usr/bin/env python3
"""App-owned history upload: offline native wire fixtures, no live traffic."""
import json
import os
import struct
import sys
import tempfile
from pathlib import Path
from datetime import date
from test_sync import fixture, run, TOKEN
from test_sync_state import overview

DEVICE = "crosspoint-a0a1a2a3a4a5"
SOURCE = bytes(range(1,17))
DOC = "aa"*16
DAY = 20782

def digest(data):
    h=14695981039346656037
    for b in data:
        h=((h^b)*1099511628211)&0xffffffffffffffff
    return h

def main(host, app):
    with tempfile.TemporaryDirectory() as td:
        root=Path(td)
        sd=root/".crosspoint"
        folder=sd/"plugins"/"reading-statistics"
        folder.mkdir(parents=True)
        (sd/"reading-statistics-token.json").write_text(json.dumps(dict(token=TOKEN)))
        log=(json.dumps(dict(doc=DOC,start=0,secs=90,tracked_secs=90,v=2,turns=7,
                             device="a0a1a2a3a4a5",title='A "quoted" book',
                             author="Author",series="Series",series_index="2.5",
                             path="/private/book.epub"))+"\n").encode()
        (sd/"reading_sessions.jsonl").write_bytes(log)
        target=len(log)
        def ack(i,docs,checkpoint=None,seconds=10800,calendar=False,padding=0):
            receipt=dict(v=2,device_id=DEVICE,
                history_id=SOURCE.hex(),accepted=[dict(document=doc,checkpoint=target if checkpoint is None else checkpoint) for doc in docs],
                overview={**overview(seconds,1795700200),"calendar_version":int(calendar)})
            if padding: receipt["padding"]="x"*padding
            (sd/f"test-upload-ack-{i}.json").write_text(json.dumps(receipt))
        def summary():
            (sd/"test-native-summary.bin").write_bytes(struct.pack("<8I20Q",1,0,DAY,DAY,1,1,1,0,
                target,0,150,2,1,0,60,0,0,150,2,1,0,60,0,0,0,60,0,0))
            (sd/"test-native-source.bin").write_bytes(struct.pack("<2I16s2Q",1,1,SOURCE,target,digest(log)))
        summary()
        (sd/"test-native-turns.bin").write_bytes(struct.pack("<2I2Q",1,3,9,9))
        (sd/"test-native-days.bin").write_bytes(bytes(370*16)+struct.pack("<2Q",60,60))
        (sd/"test-native-offsets.bin").write_bytes(bytes.fromhex(DOC)+struct.pack("<I",0))
        (sd/"test-native-books.bin").write_bytes(bytes.fromhex(DOC)+bytes(84))
        net=root/"network"
        # No capability GET fixture: batch uploads must not require one.
        os.environ["DESSEN_TEST_NATIVE_STATS"]="1"
        os.environ["DESSEN_TEST_HISTORY_UPLOAD"]="1"
        cursor=folder/"history-upload-v1"
        cache=folder/"server-overview.json"
        old=overview(3600,1795700000)
        cache.write_text(json.dumps(old))
        before=cache.read_bytes()
        fixture(net,"overview",overview(7200,1795700100))
        # Two side-previous presses enter Settings; Confirm immediately
        # selects upload. Front Previous/Next traverse displayed rows.
        keys=b"uc"
        try:
            # The focused settings button is filled, not just outlined.
            import re
            def settings_shade(keys,touch=False):
                # The button text "Upload & refresh" also contains the word
                # refresh; split only on the VM's standalone frame delimiter.
                frame=run(host,app,root,net,keys=keys,portrait=True,installed=True,touch=touch).split("\nrefresh\n")[-2]
                return re.findall(r"^fill 26,(\d+) 428x\d+ c2$",frame,re.M)
            first=settings_shade(b"ub")
            second=settings_shade(b"unb")
            assert len(first)==len(second)==1 and first!=second,(first,second)
            assert not settings_shade(b"ub",True)
            assert "Import Reading History" not in run(host,app,root,net,keys=b"ub",portrait=True,installed=True)
            os.environ["DESSEN_TEST_HISTORY_IMPORT"]="1"
            try:
                imported=run(host,app,root,net,keys=b"upc",portrait=True,installed=True)
                assert "Import Reading History" in imported and "native-history-import-ui" in imported,imported[-3000:]
                assert "history-request " not in imported and not cursor.exists()
            finally:
                os.environ.pop("DESSEN_TEST_HISTORY_IMPORT",None)
            prompt=run(host,app,root,net,keys=keys,portrait=True,installed=True)
            assert "Upload this reader's history?" in prompt, prompt[-3000:]
            assert not cursor.exists() and "history-request " not in prompt
            assert cache.read_bytes()==before
            cancelled=run(host,app,root,net,keys=keys+b"b",portrait=True,installed=True)
            assert "history-request " not in cancelled and not cursor.exists() and cache.read_bytes()==before
            # Up goes to Auto-fetch when the sleep feature is absent;
            # Down goes to Refresh only, and wrapping follows visual order.
            auto=run(host,app,root,net,keys=b"upc",portrait=True,installed=True)
            assert "Enable Auto Sync?" in auto and "history-request " not in auto
            refresh=run(host,app,root,net,keys=b"unc",portrait=True,installed=True)
            assert "Sync with server?" in refresh and "history-request " not in refresh
            wrapped=run(host,app,root,net,keys=b"unnnnc",portrait=True,installed=True)
            assert "Enable Auto Sync?" in wrapped
            returned=run(host,app,root,net,keys=b"unduc",portrait=True,installed=True)
            assert "Upload this reader's history?" in returned
            # With the sleep option present, both navigation directions
            # can select it and no visible row is skipped.
            os.environ["DESSEN_TEST_SCREENSHOT"]="1"
            try:
                def picker_shade(keys,touch=False):
                    trace=run(host,app,root,net,keys=keys,portrait=True,installed=True,touch=touch)
                    frame=trace.split("\nrefresh\n")[-2]
                    assert "Choose Sleep Screen" in frame,frame
                    return re.findall(r"^fill 30,(\d+) 420x\d+ c2$",frame,re.M)
                first=picker_shade(b"upc")
                second=picker_shade(b"upcn")
                assert len(first)==len(second)==1 and first!=second,(first,second)
                assert not picker_shade(b"upc",True)
                selected=run(host,app,root,net,keys=b"upcnc",portrait=True,installed=True)
                assert (folder/"sleep-page").read_bytes()==b"\1"
                assert "Choose Sleep Screen" in selected and "history-request " not in selected
                auto=run(host,app,root,net,keys=b"uppc",portrait=True,installed=True)
                assert "Enable Auto Sync?" in auto
                run(host,app,root,net,keys=b"upcpc",portrait=True,installed=True)
                assert (folder/"sleep-page").read_bytes()==b"\0"
            finally:
                os.environ.pop("DESSEN_TEST_SCREENSHOT",None)
            assert not cursor.exists() and cache.read_bytes()==before
            # An authenticated replacement reader may transfer the existing
            # source. Cancellation and an old-server receipt change nothing.
            bound=sd/"reading-statistics-token.json"
            saved_token=bound.read_bytes()
            bound.write_text(json.dumps(dict(token=TOKEN,reader="00112233445566778899aabbccddeeff"*2)))
            os.environ["DESSEN_TEST_FOREIGN_CARD"]="1"
            try:
                ack(0,[None,DOC])
                stopped=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
                assert "Transfer Reading History?" in stopped and "history-request " not in stopped and not cursor.exists()
                old_server=run(host,app,root,net,keys=keys+b"ccb",portrait=True,installed=True)
                assert "native-history-transfer" not in old_server
                assert cursor.exists() and struct.unpack_from("<Q",cursor.read_bytes(),28)[0]==0
                receipt=sd/"test-upload-ack-0.json"
                payload=json.loads(receipt.read_text())
                payload.update(v=3,transfer_from="crosspoint-b0b1b2b3b4b5",transfer_complete=True)
                receipt.write_text(json.dumps(payload))
                moved=run(host,app,root,net,keys=keys+b"ccb",portrait=True,installed=True)
                requests=[json.loads(l[16:]) for l in moved.splitlines() if l.startswith("history-request ")]
                assert len(requests)==1 and requests[0]["v"]==3 and requests[0]["history_id"]==SOURCE.hex()
                assert requests[0]["transfer_from"]=="crosspoint-b0b1b2b3b4b5" and requests[0]["transfer_complete"] is True
                assert "native-history-transfer" in moved,moved[-3000:]
                assert struct.unpack_from("<Q",cursor.read_bytes(),28)[0]==target
                assert (sd/"reading_sessions.jsonl").read_bytes()==log
                cursor.unlink()
                cache.write_bytes(before)
            finally:
                os.environ.pop("DESSEN_TEST_FOREIGN_CARD",None)
                bound.write_bytes(saved_token)
            # A server conflict is not permission to invent a fresh lifetime.
            # Only explicit acceptance retries the exact pinned source with the flag.
            (sd/"test-upload-ack-0.json").write_text(json.dumps(dict(error="Separate history",code="new_history_confirmation_required")))
            status_file=sd/"test-upload-ack-0.status"
            status_file.write_text("409")
            ack(1,[None,DOC])
            rejected=run(host,app,root,net,keys=keys+b"cbb",portrait=True,installed=True)
            requests=[json.loads(l[16:]) for l in rejected.splitlines() if l.startswith("history-request ")]
            assert len(requests)==1 and "new_lifetime" not in requests[0]
            assert "New Reading History" in rejected
            assert struct.unpack_from("<Q",cursor.read_bytes(),28)[0]==0 and cache.read_bytes()==before
            # Every paragraph must fit, with room above physical hints or touch
            # actions; trace actual FreeInk word wrapping rather than raw text.
            os.environ["DESSEN_TEST_LAYOUT"]="1"
            os.environ["DESSEN_TEST_HISTORY_IMPORT"]="1"
            os.environ["DESSEN_TEST_SCREENSHOT"]="1"
            try:
                for device,touch,portrait in (("DESSEN_TEST_X3",False,True),("DESSEN_TEST_NARROW",False,True),("DESSEN_TEST_NARROW",True,True),("DESSEN_TEST_LARGE_FONT",False,True),(None,True,False),(None,False,False)):
                    if device: os.environ[device]="1"
                    if device=="DESSEN_TEST_NARROW": os.environ["DESSEN_TEST_WRAP"]="1"
                    try:
                        trace=run(host,app,root,net,keys=keys+b"c",portrait=portrait,touch=touch,installed=True)
                        frame=next(f for f in trace.split("\nrefresh\n") if "New Reading History" in f and "layout " in f)
                        lines=re.findall(r"^layout \d+,(\d+) \d+x(\d+) bottom=(\d+) (fit|CLIPPED) (.*)$",frame,re.M)
                        paragraphs=[v for v in lines if int(v[0])>=int(next(v[0] for v in lines if v[4]=="New Reading History")) and v[4] not in ("Add History","Cancel","Confirm")]
                        assert len(paragraphs)>=10 and all(v[3]=="fit" for v in paragraphs),frame
                        bottom=(792 if device=="DESSEN_TEST_X3" else 800 if portrait else 480)
                        if touch:
                            buttons=re.findall(r"stroke \d+,(\d+) \d+x62 w2",frame)
                            assert len(buttons)==2 and buttons[0]==buttons[1],frame
                            bottom=int(buttons[0])
                        else: bottom-=36
                        assert max(int(v[2]) for v in paragraphs)<bottom,frame
                        joined=" ".join(v[4] for v in paragraphs)
                        assert "new sessions sync normally" in joined and "This prompt returns only after the changes above." in joined,frame
                        assert "SD card replaced or formatted" in joined and "History imported from other firmware" in joined and "Reading stats reset" in joined,frame
                        cancelled_layout=run(host,app,root,net,keys=keys+b"cb",portrait=portrait,touch=touch,installed=True)
                        frame=next(f for f in reversed(cancelled_layout.split("\nrefresh\n")) if "Upload cancelled. Server data retained." in f)
                        panels=[tuple(map(int,m)) for m in re.findall(r"stroke 18,(\d+) \d+x(\d+) w1",frame)]
                        assert len(panels)==4 and all(a[0]+a[1]<b[0] for a,b in zip(panels,panels[1:])),frame
                        assert "Import Reading History" in frame
                        assert not any("CLIPPED" in l for l in frame.splitlines() if "Upload cancelled." in l or "Import Reading History" in l),frame
                    finally:
                        if device: os.environ.pop(device,None)
                        os.environ.pop("DESSEN_TEST_WRAP",None)
            finally:
                for name in ("DESSEN_TEST_LAYOUT","DESSEN_TEST_HISTORY_IMPORT","DESSEN_TEST_SCREENSHOT"): os.environ.pop(name,None)
            accepted=run(host,app,root,net,keys=keys+b"ccb",portrait=True,installed=True)
            requests=[json.loads(l[16:]) for l in accepted.splitlines() if l.startswith("history-request ")]
            assert len(requests)==2 and "new_lifetime" not in requests[0] and requests[1]["new_lifetime"] is True
            assert requests[0]["history_id"]==requests[1]["history_id"]==SOURCE.hex()
            assert requests[0]["items"]==requests[1]["items"]
            assert struct.unpack_from("<Q",cursor.read_bytes(),28)[0]==target
            status_file.unlink()
            cursor.unlink()
            cache.write_bytes(before)
            # A newly paired reader with local data must ask before uploading;
            # cancelling downloads only the server snapshot.
            from test_sync import CODE,PAIR_CODE
            fixture(net,"code",dict(device_code=CODE,user_code=PAIR_CODE,verification_uri="https://sync.techy-notes.com/link?code="+PAIR_CODE,interval=5,expires_in=600))
            fixture(net,"token",dict(access_token=TOKEN,token_type="Bearer"))
            token_file=sd/"reading-statistics-token.json"
            token_file.unlink()
            paired=run(host,app,root,net,keys=b"ucccbb",portrait=True,installed=True)
            assert "Reader connected. Upload history?" in paired,paired[-2500:]
            assert "history-request " not in paired and not cursor.exists()
            token_file.unlink()
            ack(0,[None,DOC])
            paired_upload=run(host,app,root,net,keys=b"uccccb",portrait=True,installed=True)
            assert "Reader connected. Upload history?" in paired_upload and "history-request " in paired_upload,paired_upload[-2500:]
            assert struct.unpack_from("<Q",cursor.read_bytes(),28)[0]==target
            cursor.unlink()
            cache.write_bytes(before)
            ack(0,[None,DOC],target+1)
            trace=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
            assert "Connecting to Wi-Fi..." in trace and "This may take a few minutes." in trace
            assert "Connection established" not in trace
            touch_trace=run(host,app,root,net,keys=keys+b"cb",touch=True,portrait=True,installed=True)
            assert touch_trace.index("Connecting to Wi-Fi...") < touch_trace.index("Connection established") < touch_trace.index("history-request ")
            assert touch_trace.count("Connection established")==1
            assert "Syncing with server." in touch_trace and "This may take a few minutes." in touch_trace
            rows=[json.loads(l[16:]) for l in trace.splitlines() if l.startswith("history-request ")]
            assert len(rows)==1 and len(rows[0]["items"])==2 and rows[0]["items"][0]["seconds"]==150,trace[-3000:]
            assert rows[0]["v"]==2 and "device_id" not in rows[0]
            assert cursor.exists() and struct.unpack_from("<I",cursor.read_bytes(),60)[0]==0
            # Invalid upload receipts must not advance the checkpoint, but a
            # separate authenticated overview refresh still succeeds.
            assert json.loads(cache.read_text())["total_seconds"]==7200
            assert (folder/"refresh-diagnostic").read_bytes()==b"overview cached"
            # Missing, extra or reordered acknowledgment rows cannot advance.
            for docs in ([None],[DOC,None],[None,DOC,DOC]):
                ack(0,docs)
                bad=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
                assert "History upload failed" in bad
                assert struct.unpack_from("<I",cursor.read_bytes(),60)[0]==0
                assert json.loads(cache.read_text())["total_seconds"]==7200
            full=struct.unpack_from("<I",Path(app).read_bytes(),4)[0]>=128*1024
            if full:
                live=root/"sleep-overlay.png";owner=root/"rs-overlay-owner.png";prefs=folder/"web-settings.json"
                saved_prefs=json.dumps(dict(source="All devices",mask=32,position="Middle",yearGoal=42))
                prefs.write_text(saved_prefs);live.write_bytes(b"owned");owner.write_bytes(b"owned")
                # The upload fails but the separate overview still succeeds;
                # the previous image must survive the failed upload.
                ack(0,[None])
                run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
                assert live.read_bytes()==owner.read_bytes()==b"owned"
            calendar=b"RCA1"+struct.pack("<II",DAY,1)+SOURCE+bytes(371*6)
            calendar_path=net/"sync.techy-notes.com/api/device/calendar"
            calendar_path.write_bytes(calendar)
            ack(0,[None,DOC],calendar=True)
            trace=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
            assert trace.count("network-batch begin")==1
            assert trace.index("network-batch begin") < trace.index("history-request ") < trace.index("calendar-request") < trace.index("network-batch end")
            assert (folder/"server-calendar.bin").read_bytes()[:2254]==calendar
            rows=[json.loads(l[16:]) for l in trace.splitlines() if l.startswith("history-request ")]
            assert len(rows)==1 and len(rows[0]["items"])==2,trace[-3000:]
            assert "Server Statistics" in trace.split("\nrefresh\n")[-2], trace[-1800:]
            assert "Refreshing server statistics..." not in trace
            assert rows[0]["items"][0]==dict(checkpoint=target,seconds=150,sessions=2,turns=9,
                turns_complete=True,periods=[0,60,0,0],daily=[dict(date=date.fromordinal(DAY+719163).isoformat(),seconds=60)])
            book=rows[0]["items"][1]
            assert book["document"]==DOC and book["title"]=='A "quoted" book'
            assert book["series_index"]=="2.5" and book["author"]=="Author" and "path" not in book
            assert struct.unpack_from("<Q",cursor.read_bytes(),28)[0]==target
            assert json.loads(cache.read_text())["total_seconds"]==10800
            if full:
                overlay=live.read_bytes()
                assert overlay.startswith(b"\x89PNG") and owner.read_bytes()==overlay
                assert prefs.read_text()==saved_prefs
            fixture(net,"overview",{**overview(14400,1795700300),"calendar_version":1})
            trace=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
            assert trace.count("network-batch begin")==1 and trace.count("calendar-request")==1
            assert trace.index("network-batch begin") < trace.index("calendar-request") < trace.index("network-batch end")
            os.environ["DESSEN_TEST_NO_BATCH"]="1"
            try:
                legacy=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
                assert "network-batch begin" not in legacy and legacy.count("calendar-request")==1
            finally:
                os.environ.pop("DESSEN_TEST_NO_BATCH",None)
            assert "history-request " not in trace
            assert "Server Statistics" in trace.split("\nrefresh\n")[-2], trace[-1800:]
            assert json.loads(cache.read_text())["total_seconds"]==14400
            if full:
                refreshed_overlay=live.read_bytes()
                assert refreshed_overlay!=overlay and owner.read_bytes()==refreshed_overlay
            fresh=cache.read_bytes()
            saved_cursor=cursor.read_bytes()
            fixture(net,"overview",dict(error="unavailable"),503)
            failed=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
            assert "Server refresh failed" in failed and "Settings" in failed.split("\nrefresh\n")[-2]
            assert cache.read_bytes()==fresh and cursor.read_bytes()==saved_cursor
            if full:
                assert live.read_bytes()==owner.read_bytes()==refreshed_overlay
                assert prefs.read_text()==saved_prefs
                live.unlink();owner.unlink();prefs.unlink()
                print("Automatic upload overlay refresh, already-uploaded refresh and failure preservation: PASS")
            # The desktop HTTP fixture keeps a separate status sidecar.
            (net/"sync.techy-notes.com"/"api"/"device"/"overview.status").unlink()
            fixture(net,"overview",overview(18000,1795700400))
            only=run(host,app,root,net,keys=b"unccb",portrait=True,installed=True)
            assert "history-request " not in only and cursor.read_bytes()==saved_cursor
            assert "Refreshing server statistics..." in only and "Connecting to Wi-Fi..." in only
            assert "This may take a few minutes." in only and "Connection established" not in only
            touch_only=run(host,app,root,net,keys=b"unccb",touch=True,portrait=True,installed=True)
            assert touch_only.index("Connecting to Wi-Fi...") < touch_only.index("Connection established")
            assert touch_only.count("Connection established")==1 and "Syncing with server." in touch_only
            assert "history-request " not in touch_only and cursor.read_bytes()==saved_cursor
            assert "Server Statistics" in only.split("\nrefresh\n")[-2], only[-1800:]
            assert json.loads(cache.read_text())["total_seconds"]==18000
            assert (sd/"reading_sessions.jsonl").read_bytes()==log
            assert TOKEN not in trace
            # Append one session after a completed sync, without changing
            # pairing or removing the cursor. Verify the saved exact prefix.
            old_target=target
            (sd/"test-native-source-prefix.bin").write_bytes((sd/"test-native-source.bin").read_bytes())
            extra=(json.dumps(dict(doc=DOC,start=0,secs=60,tracked_secs=60,v=2,turns=3,
                                   device="a0a1a2a3a4a5",title='A "quoted" book'))+"\n").encode()
            log+=extra;target=len(log)
            (sd/"reading_sessions.jsonl").write_bytes(log)
            (sd/"test-native-summary.bin").write_bytes(struct.pack("<8I20Q",1,0,DAY,DAY,1,1,1,0,
                target,0,210,3,1,0,60,0,0,210,3,1,0,60,0,0,0,60,0,0))
            (sd/"test-native-source.bin").write_bytes(struct.pack("<2I16s2Q",1,1,SOURCE,target,digest(log)))
            (sd/"test-native-turns.bin").write_bytes(struct.pack("<2I2Q",1,3,12,12))
            (sd/"test-native-offsets.bin").write_bytes(bytes.fromhex(DOC)+struct.pack("<I",old_target))
            ack(0,[None,DOC],seconds=21660,calendar=True,padding=900)
            for name,code,message in (
                ("DESSEN_TEST_HISTORY_QUERY_ERROR","-6","Not enough memory to prepare history"),
                ("DESSEN_TEST_HISTORY_QUERY_ERROR","-2","Cannot read or save history"),
                ("DESSEN_TEST_HISTORY_QUERY_ERROR","-8","History migration needs recovery"),
                ("DESSEN_TEST_HISTORY_SOURCE_ERROR","-5","History belongs to another reader"),
                ("DESSEN_TEST_HISTORY_SOURCE_ERROR","-1","Invalid or changed reading history"),
            ):
                os.environ[name]=code
                try:
                    bad=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
                    assert message in bad,bad[-2500:]
                    assert "history-request " not in bad and cursor.read_bytes()==saved_cursor
                    assert json.loads(cache.read_text())["total_seconds"]==18000
                    assert "Server statistics refreshed" in bad
                finally:
                    os.environ.pop(name,None)
            token_file=sd/"reading-statistics-token.json"
            original_token=token_file.read_bytes()
            os.environ["DESSEN_TEST_HISTORY_HTTP_STATUS"]="401"
            try:
                revoked=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
                assert "Re-pairing Required" in revoked and "Re-pair Reader" in revoked,revoked[-2500:]
                assert not token_file.exists()
                assert (sd/"reading_sessions.jsonl").read_bytes()==log
                assert "Re-pairing Required" in run(host,app,root,net,keys=b"",portrait=True,installed=True)
                assert struct.unpack_from("<Q",cursor.read_bytes(),28)[0]==old_target
                assert struct.unpack_from("<I",cursor.read_bytes(),60)[0]==0
            finally:
                os.environ.pop("DESSEN_TEST_HISTORY_HTTP_STATUS",None)
                token_file.write_bytes(original_token)
                (cursor.parent/"reader-repair").write_bytes(b"0")
            appended=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
            assert appended.count("network-batch begin")==1 and appended.count("calendar-request")==1
            assert appended.index("network-batch end") < appended.index("calendar-request"),appended[-4000:]
            rows=[json.loads(l[16:]) for l in appended.splitlines() if l.startswith("history-request ")]
            assert len(rows)==1 and len(rows[0]["items"])==2,appended[-2500:]
            assert all(i["seconds"]==210 and i["sessions"]==3 and i["turns"]==12 for i in rows[0]["items"])
            assert struct.unpack_from("<Q",cursor.read_bytes(),28)[0]==target
            assert json.loads(cache.read_text())["total_seconds"]==21660
            assert (sd/"reading_sessions.jsonl").read_bytes()==log
            (sd/"test-native-source-prefix.bin").unlink()
            # Six books, as on the X4 rehearsal: one request includes every
            # scope. The overview is in the receipt.
            docs=[f"{i:032x}" for i in range(1,7)]
            logs=[]; offsets=[]; pos=0
            for doc in docs:
                line=(json.dumps(dict(doc=doc,title="A title",author="An author",series="Series",series_index="1"))+"\n").encode()
                offsets.append(bytes.fromhex(doc)+struct.pack("<I",pos))
                logs.append(line);pos+=len(line)
            log=b"".join(logs); target=len(log)
            (sd/"reading_sessions.jsonl").write_bytes(log)
            (sd/"test-native-offsets.bin").write_bytes(b"".join(offsets))
            (sd/"test-native-books.bin").write_bytes(b"".join(bytes.fromhex(doc)+bytes(84) for doc in docs))
            (sd/"test-native-summary.bin").write_bytes(struct.pack("<8I20Q",1,0,DAY,DAY,1,1,6,0,
                target,0,150,2,1,0,60,0,0,150,2,1,0,60,0,0,0,60,0,0))
            (sd/"test-native-source.bin").write_bytes(struct.pack("<2I16s2Q",1,1,SOURCE,target,digest(log)))
            cursor.unlink()
            ack(0,[None]+docs,seconds=21600)
            batch=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
            rows=[json.loads(l[16:]) for l in batch.splitlines() if l.startswith("history-request ")]
            assert len(rows)==1 and [i.get("document") for i in rows[0]["items"]]==[None]+docs,batch[-3000:]
            assert len(json.dumps(rows[0],separators=(",",":")).encode())<=2304
            assert "Server Statistics" in batch.split("\nrefresh\n")[-2] and "History queued" not in batch
            assert json.loads(cache.read_text())["total_seconds"]==21600
            # Rotate the pairing token without removing the checkpoint: safe
            # cumulative replay, not a silent skip from the previous token.
            (sd/"reading-statistics-token.json").write_text(json.dumps(dict(token="tnstats_"+"c"*64)))
            replay=run(host,app,root,net,keys=keys+b"cddb",portrait=True,installed=True)
            rows=[json.loads(l[16:]) for l in replay.splitlines() if l.startswith("history-request ")]
            assert len(rows)==1 and len(rows[0]["items"])==7,replay[-3000:]
            assert "THIS MONTH" in replay
            # >20 nonzero days require multiple requests but one confirmation.
            cursor.unlink()
            (sd/"test-native-summary.bin").write_bytes(struct.pack("<8I20Q",1,0,DAY,DAY,1,1,1,0,
                target,0,150,2,1,0,60,0,0,150,2,1,0,60,0,0,0,60,0,0))
            (sd/"test-native-days.bin").write_bytes(bytes(350*16)+struct.pack("<2Q",1,1)*21)
            ack(0,[None]);ack(1,[None,docs[0]]);ack(2,[docs[0]],seconds=25200)
            pages=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
            rows=[json.loads(l[16:]) for l in pages.splitlines() if l.startswith("history-request ")]
            assert len(rows)==3,pages[-3000:]
            assert [len(r["items"]) for r in rows]==[1,2,1]
            assert [len(i["daily"]) for r in rows for i in r["items"]]==[20,1,20,1]
            assert struct.unpack_from("<Q",cursor.read_bytes(),28)[0]==target
            assert json.loads(cache.read_text())["total_seconds"]==25200
            assert "Server Statistics" in pages.split("\nrefresh\n")[-2], pages[-1800:]
            assert (sd/"reading_sessions.jsonl").read_bytes()==log
            # X4Pro reproduction: valid zero-time migrated entries, no sessions,
            # no owner marker. Refresh must not bind ownership or upload.
            cursor.unlink()
            (sd/"test-native-summary.bin").write_bytes(struct.pack("<8I20Q",1,0,DAY,0,0,0,2,0,target,0,*([0]*18)))
            (sd/"test-native-source.bin").write_bytes(struct.pack("<2I16s2Q",1,0,bytes(16),target,digest(log)))
            fixture(net,"overview",overview(30000,1795700400))
            empty=run(host,app,root,net,keys=keys+b"cb",portrait=True,installed=True)
            assert "history-request " not in empty and not cursor.exists(),empty[-2500:]
            assert "Server Statistics" in empty.split("\nrefresh\n")[-2],empty[-2500:]
            assert json.loads(cache.read_text())["total_seconds"]==30000
            assert (sd/"reading_sessions.jsonl").read_bytes()==log
        finally:
            os.environ.pop("DESSEN_TEST_NATIVE_STATS",None)
            os.environ.pop("DESSEN_TEST_HISTORY_UPLOAD",None)
    print("App-owned upload, default physical focus, visual row order, consent, acknowledgments, refresh and metadata: PASS")

if __name__=="__main__":
    main(*sys.argv[1:3])
