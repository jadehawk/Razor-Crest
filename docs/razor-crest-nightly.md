# Razor-Crest Nightly updates

Razor-Crest offers independent **Stable** and **Nightly** OTA checks. Stable
continues to use the latest published stable GitHub Release. Nightly uses the
compact, public feed at
`https://jadehawk.github.io/Razor-Crest/latest-nightly.json`.

## Initial setup

Enable GitHub Pages in `jadehawk/Razor-Crest` under **Settings → Pages →
Build and deployment → Source: GitHub Actions**. The Nightly release workflow
checks this before starting builds so it does not upload firmware without a
working update feed. The firmware files are hosted on GitHub Releases. Pages
hosts the JSON update feed, while the Pages root redirects to
[the Razor-Crest Firmware Flasher](https://flasher.razor-crest.com/).

## Publication

The shared `.github/workflows/razor-crest-build.yml` handles both channels
with the same host test suite, eight Stable targets and nine Nightly targets,
pinned PlatformIO setup, and binary naming. Nightlies run at 1:17 AM
`America/New_York` (EST/EDT); GitHub Actions may queue a scheduled run.
The workflow can also run manually with channel **Nightly**, including an
option to force a rebuild of an unchanged commit.

During the OTA parser rollout, Nightlies use `<base>n-<7-char commit SHA>`
so devices running older firmware can discover the update. The OTA feed uses
the published release tag, version, and asset filenames. Updated firmware
recognizes a trailing Git hash even when the nightly version includes a label.
A new commit produces a new Nightly version; unchanged commits are skipped.
Firmware is published only when every board and the host tests pass. A JSON
feed and checksums identify the exact version, source commit, firmware
filenames, sizes, and download URLs. Older date-numbered and RC-prefixed
prereleases are retired; the latest seven commit-based Nightlies are retained.

The combined X3/X4 image uses `x3-x4`. Picco builds are published on both
Stable and Nightly channels for USB installation. Picco's stock layout has
only one application slot, so it cannot install updates on-device via OTA or SD.

Stable publishes eight images; Nightly adds the Metalio Plus with 7.6875 MiB OTA slots. Both publish a download table and changelog.
Stable changelogs compare the new source with the preceding Stable tag;
Nightly changelogs compare the new source with the preceding Nightly commit.
Release notes include the exact source commit and a full GitHub comparison link.

## Device update flow

Metalio Plus offers Nightly only. Its OTA updater requires the expanded dual
7.6875 MiB layout shared with current CrossPoint. Use the web flasher for initial
installation or migration from an older layout. Legacy Plus installations do not
receive the new Plus image via the old nightly feed.

Choose **Check for updates → Stable / Nightly / Cancel**. Only the selected
feed is checked. If a newer compatible firmware exists, the existing OTA
confirmation popup shows **Release: Stable** or **Release: Nightly** and keeps
**Update** selected by default. The existing HTTP download, board-image
validation, OTA partition writer, progress bar, and reboot path are shared.

A Nightly-to-Nightly update compares seven-character commit identities.
Installed date-numbered, `RC.`-prefixed, and previous undated-commit Nightlies can
upgrade to dated-commit Nightlies; older date-numbered feeds cannot replace them. Switching
from Nightly to Stable is an explicit channel change; the
confirmation warns that Stable may be older. Ordinary Stable-to-Stable checks
retain existing revision-based comparisons.
