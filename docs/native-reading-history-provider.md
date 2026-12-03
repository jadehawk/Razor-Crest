# Native reading history provider

This is the read-only, stock-JSONL implementation stage of the native statistics proposal.
The Dessen adapter and Rust Reading Statistics UI are integrated. The SD script adapter remains separate.

## Interface and ownership

- `src/util/ReadingHistory.h/.cpp`: host-testable incremental query.
- `src/util/ReadingHistoryProvider.h/.cpp`: one-task HAL reader. `begin(document, anchorDay)`
  opens the standard history and captures its length. Call `step()` cooperatively; each
  step consumes at most 2048 bytes, and `cancel()` releases resources. A completed query
  exposes its summary, calendar buckets and sorted document IDs until reset or cancellation.
- Pass the same 32-hex document identifier used by the session recorder to select a book.
  Omit the ID for an overall-only query. The anchor is a local Unix day number (not the
  legacy BIN ordinal); zero selects the latest recorded valid local date. The caller must
  distinguish that inferred date from a trusted current date.
- Lifetime totals and date-known counts are 64-bit; invalid or missing timestamps/offsets
  contribute to lifetime totals but not dated metrics. Average session duration is derived
  from duration/session count. The calendar provides 371 days; active-day counts refer
  to this window, not lifetime. A separate seven-day ring retains weekly time-of-day
  totals. No timezone or RTC value is invented.
- The index retains the smallest 1024 distinct binary document IDs and explicitly marks
  overflow. Metadata pages use indexed latest-session offsets, without rescanning. Offsets beyond 4 GiB have unavailable metadata.
- Complete newline-terminated JSON objects only, maximum 511 payload bytes plus optional CR.
  Skip invalid lines, count rejected records, and flag an unfinished tail. Non-session
  record types are ignored except the explicitly versioned Razor-Crest historical
  checkpoint described below. That checkpoint is an aggregate, never a measured session.
- The source JSONL is read-only: no cursor changes, sync calls or legacy BIN reads.
  The derived checkpoint is published separately. The source is assumed
  append-only during an active query. Appended bytes beyond the captured length are
  included on the next query; early EOF or read errors invalidate results. Reopening
  verifies the entire cached source prefix, including same-size replacements.
  Concurrent in-place source modification and USB mass-storage coordination during
  an active query remain unsupported.
- Allocation is lazy and fallible. A document block is 1280 bytes (64 IDs and offsets), up to
  sixteen blocks; a separate 371-entry day ring split into blocks of at most 32 days (768 bytes), 512-byte line, 2048-byte read buffer,
  and ArduinoJson's filtered parser allocations coexist while scanning. Parser and read
  buffers, day ring and all index blocks are released before reporting Ready.
  Result pages are then read from the verified SD checkpoint. A bounded wire page
  uses up to 1024 transient bytes; metadata pages have their existing bounded scratch.
  Cache publication and restoration of at most 36,864 bytes are synchronous; the
  time they hold the activity lock still needs hardware measurement.
  The Dessen VM is parked while the activity services the scan on its loop task,
  in slices of at most four chunks with a 12 ms soft time budget. A single SD operation
  can exceed that budget. While the query is pending, the activity prevents idle CPU
  throttling and auto-sleep, skips the usual UI-loop delay, and yields one RTOS tick
  between slices. Long queries display a native progress bar after about one second
  and refresh it no more than once per five seconds. Hold Back to exit; activity
  teardown cancels the query and closes its file.
  The service logs start, progress every two seconds, ready, failure and cancellation
  with byte/session counts, elapsed time, CPU MHz and heap where applicable.
  The 1,024-book index remains unchanged.

## Dessen API

The two calls are appended as syscall numbers 108 and 109 in the Dessen ABI.
`dsn_reading_stats_read(0, 0, empty)` probes availability (version 1).
Use the existing read permission for `/.crosspoint/reading_sessions.jsonl`;
no new manifest key is required. A selected book can be a 32-hex document ID
or an authorized library path resolved using the configured sync match method.
Changing that method can split history into different document IDs.

See `dessen/docs/writing-apps.md` for wire format and error codes. The result
is owned by the requesting service; it is released explicitly, on another query,
before networking, or when the app exits. The API does not expose any account
or network data. The checkpoint follows normal filesystem permissions; no additional protected path is reserved.
The existing v0.1.15 application ABI and package do not change.

## Verification

Host test (from this worktree, WSL; uses the pinned ArduinoJson dependency already present
in the local firmware build environment):

```sh
c++ -std=c++20 -Wall -Wextra -Werror -fno-exceptions -O2 \
  -I/mnt/c/XP-FW/work/src/.pio/libdeps/gh_release/ArduinoJson/src \
  -Itest/reading_stats/fake_hal -Ilib/Memory -Ilib/Utf8 -Isrc/util -Isrc -Idessen \
  test/reading_stats/ReadingHistoryTest.cpp src/util/ReadingHistory.cpp \
  src/util/ReadingHistoryProvider.cpp lib/Utf8/Utf8.cpp -o /tmp/rc-reading-history-test
/tmp/rc-reading-history-test
```

Optionally pass the four synthetic fixture paths in this order:
1,000 sessions/10 books, 10,000/10, 100,000/10, 100,000/1,000.
The verified fixture copies and hardware evidence are in
`C:/Users/Admin/Downloads/CrossPoint-native-stats-evidence-20261126/fixtures/`.

Host tests verify date/timezone calculations, selected book, out-of-order dates,
case-insensitive IDs, unknown time, malformed and oversized lines, incomplete tails,
ignored baseline records, bounded distinct IDs, empty/missing file, cancellation,
append boundary, early EOF, successful retry, and bounded little-endian wire
serialization. All four fixtures pass cold build, unchanged reuse (zero parsed bytes),
and append-only parsing, with identical wire summaries, day buckets and book offsets
against a full parse. Tests also cover key changes, same-size replacement, corrupt
or truncated caches, partial JSONL tails, cancellation, failed publication and retry.
Every ready provider has zero retained aggregation buffer bytes. The Dessen `make test` suite exercises
the unsupported-host path and a parked native statistics query with a mock host.

## Integrated X4 observations (2026-11-26)

Original v0.1.15 integration, before the power/scheduling fix:

| Log | Sessions | Books | Native elapsed | Outcome |
|---|---:|---:|---:|---|
| 12 | 28 | 2 | 34 ms | Ready |
| 13 | 1,000 | 10 | 751 ms | Ready |
| 14 | 10,000 | 10 | 7,313 ms | Ready |
| 15 | Not confirmed | Not confirmed | >108 s observed | No ready message |

Log 15 showed stable free heap 24,392 bytes and largest block 15,348 bytes. The
application was still blank after more than two minutes according to the user.
The logs do not record CPU frequency or processed byte counts, so they cannot
establish the cause of the delay. Source inspection found the activity did not
prevent idle power saving: non-PSRAM CPU speed can drop to 10 MHz after 3 seconds
of inactivity. The revised activity keeps normal speed during native queries and
replaces the ordinary loop delay with a bounded RTOS yield. Repeat the identical
fixtures and compare start/progress/ready timings, CPU speed, minimum heap and
actual dashboard readiness. No new hardware result is claimed yet.

After the power/scheduling fix (logs 16 and 17), both 100,000-session files
completed at 160 MHz with zero rejected records. Ten books: 60,883 ms, free
33,208 B / largest block 24,564 B at Ready, zero font errors. One thousand books:
61,076 ms, free 12,980 B / largest block 4,340 B at Ready, 1,848 font allocation
errors (5,334–7,738 B requested). The retained index and calendar compete with
rendering memory. The derived checkpoint now separates those lifetimes.

## Derived checkpoint (RHISTC09)

`/.crosspoint/reading_sessions-history.cache` is disposable; no statistics are lost
if it is removed. The only authoritative source remains reading_sessions.jsonl.
The cache is keyed by selected document and requested date anchor. A changed key,
truncation, invalid header/checksum, or modified source prefix rebuilds from JSONL.
The entire previously processed prefix is read in bounded chunks and checked with
FNV-1a 64-bit before reuse (noncryptographic integrity, not authentication). Warm
launches still read those bytes; they do not parse them. Matching complete-prefix
checkpoints resume aggregation only on newly appended bytes. A partial final line
requires a cold rebuild if the file grows. Unchanged queries do not rewrite the
cache. The cache is written to a temp file, closed, replaced through the HAL and
reopened with length/checksum validation. Interrupted publication never makes the
source dependent on the cache. Old temp/backup files are not accepted as results.
Book metadata is materialized during checkpoint publication. Book list reads seek directly into the cache without parsing JSONL. Sparse calendar blocks are allocated only when needed. Dessen kind 9 probes support with an empty read and returns one 364-byte detailed book row (duration, progress, title, path, series); the original kind 5 contract is unchanged.

One cache slot is retained: changed book/anchor, including a different explicit
anchor after networking, can require a cold scan. SD write failure returns an I/O
error, leaving source data intact. Hardware power-loss tests are still pending.

Logs report parsed_bytes, phase (verify or parse), and scratch_bytes at Ready.
The latter counts the aggregation arrays and input buffers, not all service or
HAL allocations. Log 18 confirmed the 100,000-session/1,000-book cold scan in 64,628 ms and warm
verification in 14,151 ms, with 43,428 B free and 24,564 B largest block at cold
Ready, zero retained aggregation buffers and zero font allocation errors.

## Razor-Crest historical migration rehearsal

The stock history parser and cache do not depend on the migration. The following
Razor-Crest-only extension belongs in a separate downstream patch when preparing
the generic native-provider PR.

`scripts/rehearse_reading_history_migration.py SOURCE NEW_OUTPUT --match filename`
operates on a copied native RST2 directory and original JSONL. It verifies
snapshot/catalog checksums, path hashes, source sequence, known document mapping,
time profiles, complete input boundaries and absence of pending transactions.
It refuses ambiguous filename IDs, orphan snapshots and corrupt/missing-primary
records requiring recovery. It never imports another firmware's files or deletes
the source. Binary matching is not yet implemented by this rehearsal tool.

The output copies the old JSONL prefix byte-for-byte, then appends a versioned
aggregate cutover block:

- `rc-baseline-begin`: record count; local pre-boundary aggregation is reset.
- `rc-baseline-total`: one global total, then one per catalog document; seconds,
  sessions, qualified turns, latest known Unix day, lifetime periods, and optional
  book metadata including last observed progress.
- `rc-baseline-day`: global or document day and seconds.
- `rc-baseline-week`: global or document day and four period totals.
- `rc-baseline-end`: FNV-1a 32-bit checksum of every intervening UTF-8 record
  including its LF terminator.

All records have v=1 and are at most 511 bytes before LF. The global records omit
doc; per-book records use the normal 32-hex document ID. The native query refuses
partial, corrupt or duplicate cutover blocks and publishes no partial results.
The baseline replaces, rather than adds to, local aggregation of the earlier
session prefix. It is an absolute historical checkpoint of the native BIN store,
not a fabricated set of individual events. Existing global totals can differ
from the sum of per-book totals (for example, when book-specific history was
removed). Preserve both as stored. Known dates are retained; no historical
start times or count of dated sessions are invented. Page turns and per-book weekly buckets are preserved in JSONL. Kind 6 of the
native read syscall returns a 24-byte optional turns record: u32 version 1,
u32 completeness flags (overall bit 0, selected book bit 1), u64 overall turns,
u64 selected-book turns. The original 192-byte summary remains unchanged. Stock sync skips the baseline rows and keeps old session IDs and
byte offsets. A source cursor is copied unchanged if present; the copied Picco
history had no cursor.

The real Picco backup rehearsal (2026-11-26) contains 94 global sessions,
90,914 seconds, 3,587 qualified turns and four catalog books. Its existing JSONL
contains 28 measured events and 24,664 seconds. Both source and converted output
remain available. Host tests compare every global/selected-book total, day and
period against the source-derived report, check metadata, warm cache and appended
sessions, reject incomplete/corrupt/duplicate baselines, and verify the stock
upload excludes aggregate rows.

## Automatic device cutover

The boot migration recovers pending native transactions, validates source
snapshots and document identities, and streams a candidate containing the exact
old JSONL prefix followed by the baseline. It reopens and parses the candidate,
checks the historical totals and checksummed baseline, then publishes a receipt
with old/new byte lengths and hashes. Only the verified candidate may replace the
canonical log. The original upload cursor is untouched. After verifying the
published prefix, it moves existing cover previews where possible and removes
the Razor-Crest legacy directory. An interrupted rename or cleanup is recovered
on boot. A missing or damaged candidate can restore the verified original when
the canonical file is absent. Unresolved identities and corrupt inputs block
conversion. The old recorder is retained only on a failed pre-publication
migration so existing data is not lost; an unresolved publication blocks opening
the reader. No BIN reader or writer participates after successful cutover.

New v2 rows store tracked_secs (total local active time), turns, author, series
and series_index where available, retaining stock secs and start fields. Undated
sessions use start 0 and are never uploaded to the stock endpoint. Local totals
include them; dated charts and stock uploads use dated seconds only. The native
SD dashboard and sync comparison use the same provider. The legacy import and
per-book BIN removal actions are disabled; append-only history deletion requires
a separate design. Dessen 0.1.16 has no BIN fallback. Ordinary stock logs are
supported on older runtimes; migrated aggregate histories require the native
provider to prevent silently undercounting.

Log 19 confirmed the converted 94-session/4-book history on X4: 122 ms cold,
25 ms warm, 43,428 B free after cold aggregation, zero font errors. Host tests
cover real Picco automatic migration, transaction recovery, extended durations
and turns, and cache consistency. Automatic cutover itself still requires
testing on the copied source SD data before deploying to a live reader.

## Server-independent source identity and bounded queries

Firmware does not implement the extended server protocol. The ordinary
CrossPoint sync engine and KOReader settings are unchanged. A generic provider
supports pinned byte-prefix queries and source provenance through the existing
Dessen syscall pair. An optional manifest grant, `history_identity: true`, plus
read access to the log is required for source descriptor or binding operations.
The grant is independent of networking. No physical MAC is exposed by this
descriptor. The same app can use other servers without firmware changes.

For an exact prefix, pass `@<16 lowercase hexadecimal byte count>:<optional
32-hex document ID>` as the book argument of reading_stats_start, with anchor
0 for the latest dated reading in that prefix. Normal path and document ID
queries remain unchanged. read kind 8 returns 20 bytes (binary book ID followed
by a little-endian u32 latest line offset) for one inventory index. Unknown
offset is UINT32_MAX.

read kind 7, first=2 with empty output probes the optional capability. first=0
returns a 40-byte descriptor: u32 version 1, u32 owned flag, 16-byte source ID
(zero when unbound), u64 byte length, u64 FNV-1a source hash. Mixed tagged MACs,
foreign owner, post-binding untagged records, rejected or incomplete rows
prevent source export, but do not discard otherwise valid local totals.
first=1 with empty output binds a verified unowned source by appending one
`rc-history-owner` record containing a random 128-bit ID and the local factory
MAC. A successful binding invalidates the query; reopen it. The application
must explicitly confirm that older untagged history belongs to this reader
before binding. The host performs no automatic binding on launch.

The app owns capability discovery, bearer authentication, per-account
acknowledgment state, cumulative JSON payloads and retries. It retains the same
pairing and read-only refresh options on hosts without the new source capability.
The extended history action is manual and separate from refreshing account
totals. At most four PUTs and three scopes are attempted per action. Each
checkpoint is pinned to an exact prefix and only changed book offsets are
selected after a completed cycle. Days are paged in groups of 20 within the
371-day native window. Unrecognized/conflicting histories are not uploaded.
After network handoff, a released native query is re-created; large histories
can still require repeated full scans and multiple manual actions.

Log 20 and subsequent user testing confirmed automatic migration, cleanup and
new undated reading on X4. Host tests cover source binding, foreign source
rejection, pinned snapshots, cold/warm cache and the four stress datasets.
The new app consumes the generic ABI using offline request/acknowledgment
fixtures; live end-to-end upload and the increased 92 KiB guest allocation
still require hardware testing, including the 1,000-book stress case.

## Remaining integration

Real-device paired upload, power-loss tests, and upstream separation of the
Razor-Crest migration extension. The 1024 distinct-book display limit remains
accepted; larger histories still contribute to local lifetime totals.

## Confirmed CrossInk / vCodex imports

The optional `history_import` permission enables read kind 10 (first=0,
empty buffer) whenever the native import UI is supported. The UI itself
reports whether source files exist and are valid. An authorized app
exiting with code 73 launches the native confirmation screen after releasing
guest memory. Import does not grant the app direct history write access.

An import appends a separate `rc-import-begin`, `rc-import-total`,
`rc-import-day`, `rc-import-end` transaction. The begin row identifies the
source and count. The end checksum is FNV-1a seeded with the source byte then
updated with each complete body row including LF. Unlike rc-baseline, the
import adds to existing totals. Original JSONL bytes, owner and sync cursor
remain intact. The committed block is the permanent one-source receipt.
A legacy baseline with unknown import provenance blocks a new import rather
than risking double counting. Source files are not modified. CrossInk 2.0 only: global v4 and book v7 device-qualified CRC-protected slots
are selected by newest valid sequence. Multiple device families are refused
rather than combined. Global monthly daily-reading slots and recorded
time-of-day buckets are imported; book records without a resolvable EPUB
path and individual dated book sessions cannot be reconstructed reliably.
vCodex dated totals are preserved within the supported history window,
with no invented hourly buckets or page turns.
The firmware verifies the complete replacement before publication and rolls
back an interrupted rename before readers or upload services start. Imported
cumulative totals use the existing reader-history upload protocol.

### Reader replacement
Source mode 3 probes a hardware mismatch without exposing the ID. Mode 4 returns the source descriptor with foreign flag (bit 1); mode 5 returns the prior physical reader ID for a consented transfer under the history_identity grant. Mode 6 appends an rc-history-transfer record after a matching server acknowledgment, retaining the original history ID and bytes. Mode 7 binds a previously unowned foreign source to its original reader. Transfer before recording sessions on the replacement: mixed-source logs without a transfer boundary remain protected from upload. The v3 transfer protocol requires the updated server. Older firmware does not understand transfer records.
