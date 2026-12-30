# Razor-Crest

**A personal fork of [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader), built around a more customizable e-reader.**

Razor-Crest keeps CrossPoint's reading experience and adds a growing ecosystem of **on-device plugins, downloadable UI themes, wallpaper collections, enhanced reading statistics integration, and customizable sleep screens**. The goal is to make these additions usable directly on the reader, including on the memory-constrained X3.

**Developed and maintained by [Jadehawk / Techy-Notes](https://techy-notes.com).** I also originally developed [Plugin Hub](https://github.com/crosspoint-reader/crosspoint-plugin-hub) and continue to maintain it now that it is hosted as an **official CrossPoint project**. Plugin Hub itself is firmware-agnostic; Razor-Crest is my personal firmware fork.

[**Watch the demo playlist**](https://www.youtube.com/playlist?list=PLEZP8Igz2ssw) · [**Browse firmware releases**](https://github.com/jadehawk/Razor-Crest/releases) · [**Explore the extension contracts**](docs/sd-extension-contracts.md)

> [!IMPORTANT]
> **This is a personal, unofficial CrossPoint fork—not an upstream CrossPoint release.** The features below describe the current `razor-crest` development branch. **Published firmware releases can lag behind it**; check the release date and notes before assuming a feature is included in a downloadable binary.
>
> Plugins should remain **firmware-agnostic**. A plugin, theme, or wallpaper pack declares the firmware capabilities it needs; it should not require the name `Razor-Crest`. Stock CrossPoint does not currently implement this fork's SD-theme or standalone wallpaper-pack loaders.

## Project philosophy: stay close to CrossPoint

**The goal is not to create a completely different firmware.** I want Razor-Crest to remain as close as practical to the original CrossPoint firmware, retain upstream fixes and device compatibility, and avoid permanently maintaining a large, divergent codebase.

Where possible, new functionality should live in **standalone plugins, themes, or wallpaper packs**, using small, reusable firmware capabilities rather than hard-coded integrations. That lets extensions work with any firmware that exposes the required features, not just Razor-Crest.

Razor-Crest also serves as a place to develop and test ideas. **My hope is that, over time, useful changes and extension primitives can be proposed upstream and—if accepted—become part of official CrossPoint.** Ideally, users will eventually be able to install the same plugins, themes, and packs on stock CrossPoint without needing this fork. Upstream acceptance is entirely up to the CrossPoint maintainers.

## Screenshots

A look at Razor-Crest's installed plugins, HALO theme, Paper Guides decorators, Audiobook Player, and the Reading Statistics plugin across compatible firmware. **The HALO appearance is based on [IOSDEC's original CrossPoint HALO project](https://github.com/iosdec/crosspoint-halo).** Click any screenshot to open the full-size image.

### Plugins and themes

| Plugins screen | HALO theme |
| :---: | :---: |
| <a href="docs/images/razor-crest/plugins-page.png"><img src="docs/images/razor-crest/plugins-page.png" alt="Razor-Crest Plugins screen" width="280"></a> | <a href="docs/images/razor-crest/halo-theme.png"><img src="docs/images/razor-crest/halo-theme.png" alt="Razor-Crest HALO theme" width="280"></a> |

### Paper Guides (Decorators)

Ruled Paper and Graph Paper add optional guides behind EPUB text. Adjust the line darkness, thickness, and other style settings from **Settings → Reader → Decorators → Paper Guides**, or directly from the open-book Reader menu. Both photographs show the two styles side by side on actual readers.

| Ruled and Graph Paper while reading | Paper Guides settings |
| :---: | :---: |
| <a href="docs/images/razor-crest/decorators-paper-guides-reading.jpg"><img src="docs/images/razor-crest/decorators-paper-guides-reading.jpg" alt="Two e-readers displaying Ruled Paper and Graph Paper behind book text" width="330"></a> | <a href="docs/images/razor-crest/decorators-paper-guides-settings.jpg"><img src="docs/images/razor-crest/decorators-paper-guides-settings.jpg" alt="Two e-readers displaying Ruled Paper and Graph Paper settings" width="330"></a> |

### EEGO A4 display calibration

Open **Settings > Display > Calibrate Display** to see the active and saved VCOM register values and run three fresh measurements. Calibration takes about 35 seconds; keep the reader on. The median is saved in NVS and applied immediately if all three readings and the save succeed. On failure, the previous calibration is kept.

### Automatic progress sync

Enable **Sync on Sleep** and **Sync on Book Open** independently under **Settings → Connectivity → KOReader Sync**. With an account configured, Razor-Crest can automatically attempt progress synchronization when the reader goes to sleep or opens a book, subject to network availability and sufficient battery.

| Automatic Progress Sync |
| :---: |
| <a href="docs/images/razor-crest/sync-on-sleep-and-book-open.jpg"><img src="docs/images/razor-crest/sync-on-sleep-and-book-open.jpg" alt="Razor-Crest KOReader Sync settings showing Sync on Sleep and Sync on Book Open" width="240"></a> |

### Audiobook Player — Metalio E-Ink 4 Plus

Razor-Crest adds a native Audiobook Player for the Metalio E-Ink 4 Plus, with MP3 and M4B playback through the built-in speaker or Bluetooth headphones. Browse chapters, adjust playback speed and volume, and continue listening in the background while using the reader. Manage Bluetooth devices directly from the audiobook settings.

| Audiobook Player | Bluetooth settings |
| :---: | :---: |
| <a href="docs/images/razor-crest/audiobook/audiobook-player.jpg"><img src="docs/images/razor-crest/audiobook/audiobook-player.jpg" alt="Razor-Crest Audiobook Player on Metalio E-Ink 4 Plus" width="230"></a><br><sub>Audiobook Player</sub> | <a href="docs/images/razor-crest/audiobook/bluetooth-settings.jpg"><img src="docs/images/razor-crest/audiobook/bluetooth-settings.jpg" alt="Razor-Crest Audiobook Player Bluetooth settings" width="230"></a><br><sub>Bluetooth settings</sub> |

### Reading Statistics

The independently distributed [Reading Statistics plugin](https://github.com/jadehawk/reading-statistics.crosspoint-plugin) is available in Universal and FULL variants. These are real device photographs taken on December 4, 2026. Click any individual photograph to open its original full-resolution image. All photographs retain their portrait orientation.

#### X4: Razor-Crest vs. CrossPoint + Dessen

Both columns show the same black X4. The right column uses CrossPoint with the proposed Dessen engine from [PR #4559](https://github.com/crosspoint-reader/crosspoint-reader/pull/4559), not a stock CrossPoint release. The Universal package runs the on-device dashboard on both; Razor-Crest provides additional native integration. The photographs show the actual reading history and available cover features on each firmware.

| Razor-Crest (X4) | CrossPoint + Dessen (X4) |
| :---: | :---: |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-device-statistics.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-device-statistics.jpg" alt="Device Statistics" width="230"></a><br><sub>Device Statistics</sub> | <a href="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-device-statistics.jpg"><img src="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-device-statistics.jpg" alt="Device Statistics" width="230"></a><br><sub>Device Statistics</sub> |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-current-book.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-current-book.jpg" alt="Current Book (firmware cover)" width="230"></a><br><sub>Current Book (firmware cover)</sub> | <a href="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-current-book.jpg"><img src="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-current-book.jpg" alt="Current Book (fallback cover)" width="230"></a><br><sub>Current Book (fallback cover)</sub> |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-your-week.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-your-week.jpg" alt="Your Week" width="230"></a><br><sub>Your Week</sub> | <a href="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-your-week.jpg"><img src="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-your-week.jpg" alt="Your Week" width="230"></a><br><sub>Your Week</sub> |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-device-calendar.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-device-calendar.jpg" alt="Reading Calendar - this device" width="230"></a><br><sub>Reading Calendar - this device</sub> | <a href="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-device-calendar.jpg"><img src="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-device-calendar.jpg" alt="Reading Calendar - this device" width="230"></a><br><sub>Reading Calendar - this device</sub> |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-local-books.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-local-books.jpg" alt="Local Books (cover thumbnails)" width="230"></a><br><sub>Local Books (cover thumbnails)</sub> | <a href="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-local-books.jpg"><img src="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-local-books.jpg" alt="Local Books" width="230"></a><br><sub>Local Books</sub> |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-server-overlay.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-server-overlay.jpg" alt="Server-backed Sleep Overlay" width="230"></a><br><sub>Server-backed Sleep Overlay</sub> | <a href="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-server-overlay.jpg"><img src="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-server-overlay.jpg" alt="WebUI-generated Sleep Overlay" width="230"></a><br><sub>WebUI-generated Sleep Overlay</sub> |

#### Additional Razor-Crest features (X4)

Enhanced native pairing, server statistics, history import and full-screen sleep images are available on supported Razor-Crest firmware. The transparent Sleep Overlay is separate from the full-screen sleep image.

| Razor-Crest (X4) | Razor-Crest (X4) |
| :---: | :---: |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-server-statistics.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-server-statistics.jpg" alt="Server Statistics" width="230"></a><br><sub>Server Statistics</sub> | <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-full-screen-sleep.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-full-screen-sleep.jpg" alt="Server Statistics as full-screen sleep image" width="230"></a><br><sub>Server Statistics as full-screen sleep image</sub> |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-server-statistics-later.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-server-statistics-later.jpg" alt="Server Statistics - later snapshot" width="230"></a><br><sub>Server Statistics - later snapshot</sub> | <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-server-calendar.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-server-calendar.jpg" alt="Reading Calendar - all devices" width="230"></a><br><sub>Reading Calendar - all devices</sub> |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-sync-settings.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-sync-settings.jpg" alt="Native pairing and sync settings" width="230"></a><br><sub>Native pairing and sync settings</sub> | <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-import-history.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-import-history.jpg" alt="Import Reading History" width="230"></a><br><sub>Import Reading History</sub> |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-device-overlay-receipt.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-device-overlay-receipt.jpg" alt="Device Sleep Overlay - bottom position" width="230"></a><br><sub>Device Sleep Overlay - bottom position</sub> | <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-device-overlay.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-device-overlay.jpg" alt="Device Sleep Overlay - alternate photograph" width="230"></a><br><sub>Device Sleep Overlay - alternate photograph</sub> |

#### Universal vs. FULL: Sleep Overlay controls

The Universal package is suitable for X3/X4 and configures transparent overlays in the plugin WebUI. FULL adds an on-device overlay editor on compatible PSRAM-equipped devices (at least 2 MiB of PSRAM). Both devices below run Razor-Crest; the black X4 demonstrates Universal and the white Picco demonstrates FULL.

| Universal (X4) | FULL (Picco) |
| :---: | :---: |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-x4-universal-sleep-picker.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-x4-universal-sleep-picker.jpg" alt="Universal - WebUI overlay notice (X4)" width="230"></a><br><sub>Universal - WebUI overlay notice (X4)</sub> | <a href="docs/images/razor-crest/reading-statistics/razor-crest-picco-full-sleep-picker.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-picco-full-sleep-picker.jpg" alt="FULL - native Sleep Overlay and editor (Picco)" width="230"></a><br><sub>FULL - native Sleep Overlay and editor (Picco)</sub> |

On FULL, the editor can select the statistics source, metrics, goals, position, border and decorator. A successful native server refresh can regenerate an existing owned overlay.

| FULL editor (Picco) | FULL sleep result (Picco) |
| :---: | :---: |
| <a href="docs/images/razor-crest/reading-statistics/razor-crest-picco-full-overlay-editor.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-picco-full-overlay-editor.jpg" alt="FULL - on-device Sleep Overlay editor" width="230"></a><br><sub>FULL - on-device Sleep Overlay editor</sub> | <a href="docs/images/razor-crest/reading-statistics/razor-crest-picco-full-overlay.jpg"><img src="docs/images/razor-crest/reading-statistics/razor-crest-picco-full-overlay.jpg" alt="FULL - resulting server-backed overlay" width="230"></a><br><sub>FULL - resulting server-backed overlay</sub> |

#### Stock CrossPoint: WebUI Sleep Overlay

Without Dessen, stock CrossPoint uses the Reading Statistics WebUI instead of the on-device dashboard. Open **File Transfer**, visit the reader's web address and select **Reading Statistics** on the Plugins page. Configure and save a Sleep Overlay, then use a compatible sleep mode such as **Cover + Transparent**. Device statistics or supported server totals can be used.

<p align="center">
  <a href="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-server-overlay.jpg"><img src="docs/images/razor-crest/reading-statistics/crosspoint-dessen-x4-server-overlay.jpg" alt="X4 with a WebUI-generated transparent Reading Statistics overlay" width="230"></a><br>
  <sub>Representative example: the X4 photo from CrossPoint + Dessen is reused here to illustrate the same WebUI-generated overlay supported on stock CrossPoint; it is not a separate stock-firmware photograph.</sub>
</p>

## What Razor-Crest Adds to CrossPoint

Razor-Crest retains the CrossPoint reading experience while adding customization, reading tools, statistics, and plugin capabilities. The following describes the current Razor-Crest branch; availability depends on the device, installed extensions, and firmware release.

### Reading experience

- **Read Aloud (Metalio E-Ink 4 Plus)** — Offline EPUB text-to-speech with six named voices, adjustable playback speed and sentence highlighting. [Install the required voice pack](#install-the-read-aloud-voice-pack-metalio-e-ink-4-plus).
- **Customizable reader status bars** — Configure independent top and bottom text bars, book and chapter progress bars, chapter markers, font sizes, vertical offsets, separators, and title wrapping. Choose Classic, Balanced, Detailed, Minimal, Immersive, or Custom presets. Available indicators include book/chapter titles, page numbers, chapter percentage, session pages, and estimated time remaining in the chapter or book. Available metrics depend on the book format.
- **Text weight** — Choose Normal, Medium, or Heavy text without changing the font family.
- **Expanded vector font sizes** — Select sizes from 8 pt up to 22 pt on standard non-PSRAM readers or 48 pt on standard PSRAM readers; scaled high-resolution boards can reach 72 pt with PSRAM. Actual limits depend on the board and font type.
- **Reader Decorators / Paper Guides** — Display optional Ruled Paper or Graph Paper behind EPUB text with adjustable darkness, thickness, spacing, and dotted styling, without changing pagination.
- **Dictionary enhancements** — Apply reader typography to definitions and optionally use a short press for dictionary lookup. The native [Vocabulary and Highlights browser](docs/vocabulary-highlights-native.md) provides offline access, vocabulary learning status, and reversible hiding of records through a compatible plugin.

### Appearance and home screen

- **Installable SD-card UI themes** — Customize supported Home layouts, headers, settings, artwork, and compatible UI fonts without reflashing. Try the [HALO theme](https://github.com/jadehawk/halo.crosspoint-theme), inspired by [IOSDEC's original HALO](https://github.com/iosdec/crosspoint-halo), or the [Snoopy theme](https://github.com/jadehawk/snoopy.crosspoint-theme).
- **Customizable Home menu** — Show, hide, and reorder shortcuts on the list-style Home screen, including compatible plugin shortcuts. Scroll to reach additional shortcuts using touch or physical buttons.
- **Continue Reading book carousel** — On compatible SD themes, browse recently opened books within one book card, with a hardware-aware book limit.
- **Settings navigation** — Choose List, Tabs, or Follow theme for the Settings interface.

### Reading statistics and synchronization

- **Native Reading Statistics integration** — Track reading sessions of at least 10 seconds and maintain unified reading history, cached book covers, and reading totals. With a compatible Reading Statistics plugin installed, browse overall and per-book statistics, weekly activity, calendars, and available server totals.
- **Server integration** — Pair with a compatible statistics server, upload history in batches, refresh cached totals, and view supported daily and yearly goals. Optional automatic refresh checks whether the cache is at least 12 hours old.
- **Reading history import** — Import supported CrossInk 2.0 and vCodex history while preserving original records.
- **Enhanced KOReader Sync** — Compare local and remote positions with visual cards showing progress, pages, chapters, and device information. Optional Sync on Book Open complements the Sync on Sleep feature shared with upstream CrossPoint.

### Sleep screen enhancements

- **Native Reading Statistics sleep images** — Use a statistics page as a sleep image on supported Razor-Crest firmware with the compatible plugin.
- **Statistics overlays** — Configure transparent overlays through the plugin WebUI or the native editor in the FULL variant on supported PSRAM devices. Existing owned overlays can be refreshed after successful native server updates. Stock CrossPoint supports the WebUI-generated overlay but does not provide the same native integration.
- **Standalone wallpaper packs** — Install named wallpaper collections from Plugin Hub and select them independently of the active UI theme.
- **Timed Sleep-Screen Refresh** — Rotate a custom sleep source from 1 minute to 24 hours on supported timer-wake hardware, including Cover + Custom when the custom source is shown. A valid book cover remains unchanged. This feature is unavailable on Metalio E-Ink4 and E-Ink4 Plus.

### Plugins and connectivity

- **Enhanced Plugin Hub catalog** — Image previews, visual catalog layouts, cached content, refresh controls, and hardware-aware package variant selection.
- **Extended Dessen runtime** — Native reading-history and cover services, application permissions, configured KOSync access, and memory-aware network suspension and resumption for compatible apps.
- **Dedicated plugin management WebUI** — View installed plugin details, reinstall, or remove plugins from a separate Plugins page, including plugins without browser-based settings.
- **LocalSend integration** — Receive files over the local network using the compatible [LocalSend plugin](https://github.com/jadehawk/localsend.crosspoint-plugin) and native receiver.
- **Unified transfer progress** — Consistent progress bars and readable transferred/total sizes across supported downloads and firmware updates.

### Device-specific enhancements

- **X3 automatic rotation** — Optional gravity-based reading orientation on supported X3 hardware.
- **Metalio E-Ink4 Plus (beta)** — Resolution-aware typography and native-resolution sleep images and statistics overlays, configurable shortcut-button tap/double-tap/long-press actions, and [panel-specific grayscale tuning](docs/gray16-tuning.md). The Plus uses gray antialiasing for UI edges and up to 16 gray levels for suitable sleep covers; book pages retain their four-tone rendering path.
- **Hardware-aware memory use** — PSRAM-dependent font limits and plugin package selection allow more capable devices to offer larger fonts and richer applications without imposing the same memory requirements on X3/X4.

### Firmware updates

- **Razor-Crest Stable and Nightly channels** — Update directly from the firmware on supported boards and choose the release channel. Metalio E-Ink4 Plus is available through Nightly and dedicated beta releases; see its [beta notes](docs/metalio-plus-beta.md) for partition-layout and switching restrictions.

These are Razor-Crest enhancements, not a claim that all underlying functionality is exclusive. Stock CrossPoint already provides its own Plugin System, Plugin Hub, standard plugin management, vocabulary recording, Sync on Sleep, Cover + Custom, and Cover + Transparent. Dessen is an upstream development project as well. Independent plugins such as [Reading Statistics](https://github.com/jadehawk/reading-statistics.crosspoint-plugin), [Wallpaper Downloader](https://github.com/jadehawk/wallpapers.crosspoint-plugin), and [Send2Ereader](https://github.com/jadehawk/send2ereader.crosspoint-plugin) can also work on other firmware that supplies their required capabilities. Some Razor-Crest enhancements may later become part of upstream CrossPoint.

## Display calibration and troubleshooting

Automatic VCOM (E-Ink common-electrode voltage) calibration is inherited from CrossPoint/FreeInk SDK and is available in Razor-Crest on the **EEGO A4, Xteink X4 Pro, X4 Classic and Metalio E-Ink4 Plus**. It may help with panel-specific ghosting or uneven grayscale, but is not a universal fix for display problems.

For EEGO A4, Xteink X4 Pro and X4 Classic, the sleep-based calibration works as follows:

1. Connect the reader to USB power and keep it connected.
2. Select a regular sleep-screen mode, such as Cover, Custom or Blank (not Quick Resume).
3. Put the reader to sleep and wait until the sleep screen has finished drawing. Measurement can add about 9–10 seconds before the redraw.
4. Wake the reader and repeat until at least three successful sleep cycles have been completed. Additional cycles can replace earlier readings if necessary.

The panel measures VCOM before drawing the sleep image; a book cover is not required. The firmware rejects out-of-range or incorrectly timed readings, stores the last three valid measurements in internal nonvolatile storage (not on the SD card), and uses their median. Until three valid readings are available, the stock value is used. Calibration is automatic on eligible USB-powered sleep transitions, with no separate settings switch.

This procedure does **not** currently calibrate the regular X3/X4, BOOX Picco/Tiles, Metalio E-Ink4, Seeed Sticky or OnePage Reader. Their display hardware uses different driver paths.

**Metalio E-Ink4 Plus** measures VCOM at every boot using the FreeInk SDK kick-back routine, applies a valid measured value or falls back to the default, and does not load an SD calibration record. Its separate [grayscale tuning](docs/gray16-tuning.md) is unaffected.

## See it in action

The [Razor-Crest YouTube playlist](https://www.youtube.com/playlist?list=PLEZP8Igz2ssw) is deliberately arranged as a walkthrough: **install first, explore the results next**. Each image is a clickable YouTube preview. Playing a video with its playlist link preserves the sequence. The older Reading Statistics videos have been omitted from this table; the current plugin is shown in the photo comparison above.

| In playlist order | Video demo |
| --- | --- |
| **1. Install plugins, themes, and packs**<br>Enable the plugin system and use the on-device catalog to add extensions. | <a href="https://www.youtube.com/watch?v=aG037VmTO5E&amp;list=PLEZP8Igz2ssw&amp;index=1"><img src="https://i.ytimg.com/vi/aG037VmTO5E/mqdefault.jpg" alt="Installing Plugins Themes Packs demo" width="240"></a> |
| **4. Sleep-screen wallpaper packs**<br>Select an installed collection for Custom sleep. | <a href="https://www.youtube.com/watch?v=FmqKx7wb4OU&amp;list=PLEZP8Igz2ssw&amp;index=4"><img src="https://i.ytimg.com/vi/FmqKx7wb4OU/mqdefault.jpg" alt="Sleep Wallpaper Pack demo" width="240"></a> |
| **5. Wallpaper downloader plugin**<br>Browse and save additional wallpapers on the device. | <a href="https://www.youtube.com/watch?v=ddZdS-gFEOo&amp;list=PLEZP8Igz2ssw&amp;index=5"><img src="https://i.ytimg.com/vi/ddZdS-gFEOo/mqdefault.jpg" alt="Wallpaper Plugin demo" width="240"></a> |
| **6. HALO theme**<br>See a complete UI appearance change, not just a sleep wallpaper. | <a href="https://www.youtube.com/watch?v=j0IXO0eukL4&amp;list=PLEZP8Igz2ssw&amp;index=6"><img src="https://i.ytimg.com/vi/j0IXO0eukL4/mqdefault.jpg" alt="Halo Theme demo" width="240"></a> |
| **7. Send2Ereader**<br>See an example of a functional plugin that goes beyond visual customization. | <a href="https://www.youtube.com/watch?v=8MzyZ73z02g&amp;list=PLEZP8Igz2ssw&amp;index=7"><img src="https://i.ytimg.com/vi/8MzyZ73z02g/mqdefault.jpg" alt="Send2Ereader demo" width="240"></a> |

## What's different in Razor-Crest?

### 1. Extensions you can install from the reader

The **Plugin System** is enabled under **Settings → Connectivity → Plugins**. When enabled, **Home → Plugins** lists the installed extensions. If Plugin Hub is missing, the firmware offers to download it; Plugin Hub itself remains optional for manually installed plugins.

From there, the capability-aware Community catalog can present compatible extensions by type:

| Extension type | What it does | Examples |
| --- | --- | --- |
| **Plugins** | Add on-device catalogs, dashboards, network workflows, or browser-side features without reflashing the firmware. | [Reading Statistics](https://github.com/jadehawk/reading-statistics.crosspoint-plugin), [Wallpapers](https://github.com/jadehawk/wallpapers.crosspoint-plugin), [Send2Ereader](https://github.com/jadehawk/send2ereader.crosspoint-plugin) |
| **Themes** | Change the appearance of supported firmware screens: layouts, headers, artwork, and compatible UI fonts. | [HALO theme](https://github.com/jadehawk/halo.crosspoint-theme), [Snoopy theme](https://github.com/jadehawk/snoopy.crosspoint-theme) |
| **Wallpaper packs** | Supply named, device-resolution-compatible BMP collections for Custom sleep screens. These are independent of UI themes. | [Star Wars wallpaper collections](https://github.com/jadehawk/starwars.crosspoint-wallpaper) |

The native installer uses declared package contents and staged updates, with compatibility filtering. Installed extensions can display update status and be managed from the reader. A press-and-hold on a plugin entry offers uninstall with confirmation; active themes must be deselected before removal.

**[Watch demo 1: Installing plugins, themes, and packs](https://www.youtube.com/watch?v=aG037VmTO5E&list=PLEZP8Igz2ssw&index=1)**

### 2. Reading Statistics

[Reading Statistics](https://github.com/jadehawk/reading-statistics.crosspoint-plugin) is a separate plugin, not a Razor-Crest-exclusive application. Its Universal package provides the WebUI on compatible CrossPoint firmware and the on-device dashboard when Dessen is available. Local statistics do not require a server account.

On supported Razor-Crest firmware, the native app also supports local reading history, book covers supplied by the firmware, server pairing, history upload and refresh, and supported CrossInk 2.0/vCodex imports. The plugin WebUI supports local statistics and compatible CrossPoint Sync or Techy-Notes Sync server totals. Razor-Crest records reading sessions from 10 seconds, supports batch history synchronization, and allows optional server cache refresh after 12 hours.

The FULL variant adds native overlay editing and additional history and book-cache functionality on compatible devices with at least 2 MiB of PSRAM. X3/X4 use Universal. See the [plugin documentation](https://github.com/jadehawk/reading-statistics.crosspoint-plugin) for installation, capabilities, and current release notes.

### 3. Reading Statistics on the sleep screen

The plugin supports two distinct display options:

- **Full-screen statistics image:** on supported native firmware, select a statistics page as the sleep image from the plugin settings.
- **Transparent Sleep Overlay:** configure the statistics source, metrics, goals and appearance in the plugin WebUI on Universal (including stock CrossPoint), or in the native editor on compatible FULL installations. Use a compatible transparent sleep mode, such as **Cover + Transparent**, to show the overlay with a book cover. On supported FULL installations, successful native server refreshes also update an existing owned overlay.

The [photo comparison](#reading-statistics) above shows both options and the differences between Universal and FULL.

### 4. Wallpaper collections and timed sleep refresh

Custom sleep screens can use **All wallpapers** (the combined `/.sleep` and `/sleep` folders) or a named, installed wallpaper pack. The **Wallpaper Collection** selector appears when you choose Custom sleep; collections are resolution-aware, and the chosen collection stays separate from your UI theme.

**Timed Sleep-Screen Refresh** can rotate locally saved wallpaper images while the reader remains asleep on supported timer-wake hardware. It also applies to Cover + Custom when the custom source is shown; a valid book cover is left unchanged. Metalio E-Ink4 and E-Ink4 Plus do not offer timed refresh. The current menu offers **Off, 1 minute, 15 minutes, 30 minutes, 1 hour, 3 hours, 6 hours, 12 hours, and 24 hours**. Timer wakes perform SD/display work and return to deep sleep—not background plugin jobs or internet downloads. On X3, the firmware displays a battery-use warning; actual drain depends on the interval and hardware.

The separate [Wallpapers plugin](https://github.com/jadehawk/wallpapers.crosspoint-plugin) can browse image catalogs, preview/download wallpapers, and reuse an optional SD cache. A wallpaper **plugin** downloads images; a wallpaper **pack** is an installable collection for sleep-screen selection.

**[Watch demo 4: Wallpaper packs](https://www.youtube.com/watch?v=FmqKx7wb4OU&list=PLEZP8Igz2ssw&index=4)** · **[Watch demo 5: Wallpaper plugin](https://www.youtube.com/watch?v=ddZdS-gFEOo&list=PLEZP8Igz2ssw&index=5)**

[Timed wake testing](docs/timed-wake-testing.md) · [X3 battery measurements](docs/x3-timed-refresh-battery.md)

### 5. Full SD-card UI themes

Themes can customize supported headers, home screens, settings/library presentation, boot/sleep artwork, layout metrics, and validated monochrome UI fonts. They are **declarative appearance packages**, not executable plugins, and cannot change firmware reading/navigation behavior.

[HALO](https://github.com/jadehawk/halo.crosspoint-theme) demonstrates these capabilities across supported devices. The firmware validates the theme package and falls back to its built-in appearance if a theme is unavailable or invalid.

**Original HALO design credit: [IOSDEC — CrossPoint HALO](https://github.com/iosdec/crosspoint-halo).** The installable HALO theme adapts the look of IOSDEC's original firmware project for Razor-Crest's SD-card theme system.

**[Watch demo 6: HALO theme](https://www.youtube.com/watch?v=j0IXO0eukL4&list=PLEZP8Igz2ssw&index=6)** · [Theme contract](https://github.com/jadehawk/halo.crosspoint-theme/blob/main/docs/THEME_CONTRACT.md)

### 6. Useful plugins, not only appearance changes

[Send2Ereader](https://github.com/jadehawk/send2ereader.crosspoint-plugin) illustrates how an extension can provide a connected workflow without hardcoding a particular service into the firmware. Browser-based plugins can also expose settings or actions in the device Web UI; native on-device plugins use the firmware's declared capabilities.

**[Watch demo 7: Send2Ereader](https://www.youtube.com/watch?v=8MzyZ73z02g&list=PLEZP8Igz2ssw&index=7)**

## Install Razor-Crest

1. Open [**Razor-Crest Releases**](https://github.com/jadehawk/Razor-Crest/releases) and check the **release notes** and the asset for your exact device. Not every feature visible in the development demos will necessarily be in the latest published release.
2. Connect the reader with a data-capable USB cable, then open the [CrossPoint web flash tools](https://crosspointreader.com/#flash-tools).
3. Select the **correct device** and use **Custom .bin** to flash the downloaded Razor-Crest binary. Do not choose an official upstream release when intending to install this fork.
4. After flashing, enable **Settings → Connectivity → Plugins** if you want plugins and Plugin Hub. New installations default to disabled; existing plugin setups are preserved on upgrade.

The fork's release workflow covers X3/X4, X4 Pro, X4 Classic, Seeed reTerminal Sticky, Paper Mono, Metalio E-Ink4, EEGO A4, and BOOX Picco. Metalio E-Ink4 Plus is available through Nightly and dedicated beta releases, not the stable release matrix. The Plus now shares CrossPoint's expanded partition layout; use the web flasher once to migrate older installs; see the [Metalio Plus beta notes](docs/metalio-plus-beta.md). OnePage Reader is CrossPoint-only because Razor-Crest exceeds its application partition limit. **Check the individual release assets** for actual availability and device naming; a listed build target is not a claim that every extension has been hardware-validated on that model. Use the firmware file built for your board only.

> **BOOX Picco:** If flashing manually with esptool, use application offset `0xE0000`, not `0x10000`. The latter can overwrite the stock recovery firmware and boot selection data. See the [upstream command-line flashing instructions](https://github.com/crosspoint-reader/crosspoint-reader#command-line).

### USB-locked Xteink devices

> [!CAUTION]
> **Razor-Crest has not been tested on USB-locked Xteink devices.**
>
> Some Xteink devices, particularly units from third-party sellers, restrict USB firmware flashing. The upstream [Xteink Unlocker](https://crosspointreader.com/#unlock-tool) officially supports **CrossPoint and CrossInk only**; Razor-Crest is an unofficial fork and is not supported by that tool.
>
> **SD-card firmware updates:** Razor-Crest retains CrossPoint's **SD Card Firmware Update** feature and uses the same underlying flashing implementation. Updating from an existing CrossPoint installation through the SD card is technically expected to work, but **has not been verified on USB-locked hardware**. This requires firmware that already provides the SD update feature; it is not a first-install method for factory firmware without that capability.
>
> **Recovery risk:** If the device cannot boot or its installed firmware can no longer perform SD-card or OTA updates, USB flashing restrictions can prevent ordinary recovery. Restoring a working device may require invasive hardware procedures.
>
> **Recommendation:** For a validated installation path on USB-locked hardware, use officially supported CrossPoint firmware. Installing Razor-Crest on locked hardware remains at your own risk until the installation and recovery process has been tested.

### Install the Read Aloud voice pack (Metalio E-Ink 4 Plus)

Read Aloud converts EPUB text to speech on the reader without an internet connection. The voice models are stored on the SD card, not in the firmware. The pack is required for synthesised speech; playback of audiobooks and a book's embedded narration does not require it.

**[Download Razor-Crest-Voices.zip](https://github.com/jadehawk/Razor-Crest/raw/refs/heads/razor-crest/docs/downloads/Razor-Crest-Voices.zip)** (approximately 16 MB)

1. Download the ZIP and insert the reader's SD card into your computer.
2. Extract the **contents of the ZIP directly to the root of the SD card**. The archive already includes the `.voices` folder; do not create another folder for the ZIP or extract into an existing `.voices` directory.
3. Confirm the folder and files match the tree below, then safely eject the card and return it to the reader.
4. Open an EPUB, open the reader menu, choose **Read Aloud**, select a voice, speed and highlighting preference, then choose **Start**.

The six included voices are Emma, Sofia, Isabella, Maya, Hana and Lily. Emma is the initial choice; the reader remembers your selected voice. All six can read English text.

> **A note on quality:** Read Aloud is a lightweight, on-device text-to-speech convenience, not a replacement for a professionally narrated audiobook. Pronunciation, pacing, expressiveness and highlight synchronization can vary by voice, book and playback speed. At higher speeds the reader may struggle to keep up, skip sentence highlights or produce brief audio gaps. Lowering the speed can help. Your mileage may vary (YMMV).

**Expected SD-card layout**

```text
SD card root/
  .voices/
    Emma.vtts
    Sofia.vtts
    Isabella.vtts
    Maya.vtts
    Hana.vtts
    Lily.vtts
    data/
      lex_en.bin
      ja_lex.bin
      zh_lex.bin
      manifest.json
      licenses/
        en/
          LICENSE
          NOTICE
        es/
          LICENSE
          NOTICE
        pt/
          LICENSE
          NOTICE
        id/
          LICENSE
          NOTICE
        ja/
          LICENSE
          NOTICE
          LICENSE-open_jtalk_dic.txt
        zh/
          LICENSE
          NOTICE
          LICENSE-pypinyin.txt
```

For example, if the SD card is drive `E:`, the first voice must be at `E:/.voices/Emma.vtts` and the shared dictionary at `E:/.voices/data/lex_en.bin`.

- The leading dot in `.voices` is intentional: it keeps the directory out of the reader's default file browser. Enable **Show Hidden Files** or use your computer to inspect it.
- An extra folder such as `Razor-Crest-Voices/.voices/` or `.voices/.voices/` will not work. Do not rename the voice files or omit the `data` directory.
- If you used an earlier six-voice test build with a visible `voices` folder, install the new ZIP at the SD root when upgrading to the new firmware; the new firmware reads `/.voices/` only. Once the new pack works, the old test folder can be removed if no longer needed.
- The firmware must include Read Aloud support. If the menu is missing, check your device and firmware version. If voices are missing, check the exact paths above.

The pack contains VTTS Medium Q8 models and their associated license and attribution files. See [VTTS upstream](https://github.com/tuanpmt/vtts) for model and engine information.

### Install plugins, themes, and wallpaper packs

1. Enable the Plugin System at **Settings → Connectivity → Plugins**, then open **Home → Plugins**.
2. Choose **Plugin Hub**. If it is not installed, use the built-in installer while connected to Wi-Fi.
3. In Plugin Hub, browse the available **compatible** community extensions, select an item, inspect its details, and install it. The catalog only shows theme/wallpaper types when firmware advertises the necessary capabilities.
4. Activate a theme from the firmware's theme selection controls, or choose **Settings → Display → Sleep Screen → Custom → Wallpaper Collection** for a wallpaper pack. Plugins appear under **Home → Plugins**.

Plugin Hub is not required for manual installation. See [SD-card plugins](docs/sd-plugins.md) and [SD extension packages](docs/sd-extension-contracts.md) for the accepted package roots and formats.

## What you still get from CrossPoint

Razor-Crest builds on the ongoing work of the upstream [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) project: EPUB and other supported book formats, bookmarks and highlights, dictionary lookups, library browsing, wireless file transfer, OPDS, KOReader-compatible progress sync, device-specific controls, custom fonts, and the reader's existing web interface. These upstream features continue to evolve; see the [CrossPoint README](https://github.com/crosspoint-reader/crosspoint-reader#readme) and this repository's [User Guide](USER_GUIDE.md) for the complete baseline documentation.

This fork also maintains the firmware identity `Razor-Crest` while keeping the shared `crosspoint` firmware family and plugin API compatibility. Extensions should discover `pluginCapabilities` from `/api/status` rather than checking fork branding.

## Related Techy-Notes projects

Razor-Crest is one part of a broader set of reader tools and services that I develop or maintain. Most are independent of the fork and can be used with compatible CrossPoint or KOReader devices.

| Project | What it provides |
| --- | --- |
| **[Plugin Hub](https://github.com/crosspoint-reader/crosspoint-plugin-hub)** | **Originally created and still maintained by Jadehawk.** Now an **official CrossPoint-hosted project**, it discovers, installs, updates, and manages SD-card extensions. Its catalog is capability-based, not locked to Razor-Crest. |
| [Reading Statistics](https://github.com/jadehawk/reading-statistics.crosspoint-plugin) | A cross-firmware reading statistics plugin with WebUI, a Dessen dashboard, optional server statistics and customizable sleep overlays. |
| [Wallpaper Downloader](https://github.com/jadehawk/wallpapers.crosspoint-plugin) | Browse, preview, cache, and download images for the reader. |
| [HALO theme](https://github.com/jadehawk/halo.crosspoint-theme) | Installable declarative UI theme inspired by [IOSDEC's original CrossPoint HALO](https://github.com/iosdec/crosspoint-halo). |
| [Star Wars wallpaper packs](https://github.com/jadehawk/starwars.crosspoint-wallpaper) | Installable collections of sleep-screen wallpapers with device-appropriate image variants. |
| [Send2Ereader for CrossPoint](https://github.com/jadehawk/send2ereader.crosspoint-plugin) | An on-device plugin for transferring books through a compatible Send2Ereader service. |
| [Send2Ereader for KOReader](https://github.com/jadehawk/send2ereader.koplugin) | A companion KOReader plugin for sending, browsing, and receiving books using session codes or QR codes. |
| [Deluxe-Sync for KOReader](https://github.com/jadehawk/deluxe-sync.koplugin) | A separate KOReader plugin that supports progress sync with multiple KOSync-compatible servers, including the Techy-Notes service. |

### Complimentary compatible servers

I also operate optional services under [Techy-Notes.com](https://techy-notes.com) that work with supported CrossPoint devices. **Neither server is required to use Razor-Crest**; they are independent of the firmware, and you can choose other compatible services or self-host.

- **[Techy-Notes Sync Server](https://sync.techy-notes.com)** — a CrossPoint/KOReader-compatible progress-sync service. Configure it as a custom sync server under **Settings → Connectivity → CrossPoint Sync** to synchronize reading progress across compatible devices. It also supports enhanced metadata and library features for clients that understand them. This is an alternative to, not a replacement for, CrossPoint's official sync server.
- **[Techy-Notes Send2Ereader Server](https://send.techy-notes.com)** — a book-transfer service for compatible Send2Ereader clients, including the CrossPoint and KOReader plugins linked above. Create or join a transfer session, then share books through its session code or QR workflow. This transfers books; it does **not** synchronize reading positions.

The servers, the Plugin Hub catalog, and the downloadable packages are deliberately kept outside the core reading firmware wherever possible.

## For extension authors and contributors

Want to build your own plugin, theme, or wallpaper pack? The formats are intentionally separate and capability-gated:

- [**Plugin Hub extension creation and publishing guide**](https://github.com/crosspoint-reader/crosspoint-plugin-hub/blob/main/docs/BUILD_AND_PUBLISH_EXTENSIONS.md) — authoring, catalog eligibility, and publication.
- [**SD-card plugin contract**](docs/sd-plugins.md) — on-device `device.json` catalogs, browser-side plugins, networking, and events.
- [**Theme and wallpaper package contracts**](docs/sd-extension-contracts.md) — package structure, runtime capabilities, validation, and compatibility.
- [**HALO theme reference**](https://github.com/jadehawk/halo.crosspoint-theme/blob/main/docs/THEME_CONTRACT.md) and [**Star Wars wallpaper reference**](https://github.com/jadehawk/starwars.crosspoint-wallpaper/blob/main/docs/WALLPAPER_PACK_CONTRACT.md) — independent examples and AI-assisted authoring instructions.

For firmware development, clone **this fork**, not the upstream repository:

```sh
git clone --recursive https://github.com/jadehawk/Razor-Crest.git
```

See [contributing guidance](docs/contributing/README.md), [project scope](SCOPE.md), [device/user guide](USER_GUIDE.md), and [firmware testing notes](docs/timed-wake-testing.md). The branch `razor-crest` contains the fork's customizations; the `develop` branch tracks upstream development.

## Credits

**Razor-Crest exists because of [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader), [FreeInk SDK](https://github.com/Free-Ink/freeink-sdk), and their contributors.** This personal fork is developed by [Jadehawk](https://github.com/jadehawk), original developer and ongoing maintainer of the now official [Plugin Hub](https://github.com/crosspoint-reader/crosspoint-plugin-hub). **The HALO visual design originates with [IOSDEC's CrossPoint HALO](https://github.com/iosdec/crosspoint-halo)** and is credited here as the inspiration for our installable theme. Other plugin/theme/pack authors retain credit in their own repositories.

Razor-Crest is **not affiliated with Xteink or any device manufacturer** and is **not an official CrossPoint firmware distribution**.

## Follow and support Techy-Notes

If you find these projects useful, you can follow the demos and tutorials, read more about the projects, or support their continued development:

- **[Techy-Notes.com](https://techy-notes.com)** — project news, guides, and tutorials.
- **[YouTube — Techy-Notes / Jadehawk](https://www.youtube.com/@jadehawk)** — videos, demonstrations, and walkthroughs, including the [Razor-Crest playlist](https://www.youtube.com/playlist?list=PLEZP8Igz2ssw).
- **[Buy Me a Coffee — Support Techy-Notes](https://buymeacoffee.com/jadehawk)** — optional support for independent development.
- **[GitHub — Jadehawk](https://github.com/jadehawk)** — source code and other projects.
