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

A look at Razor-Crest's installed plugins, HALO theme, Paper Guides decorators, and the Reading Statistics plugin across compatible firmware. **The HALO appearance is based on [IOSDEC's original CrossPoint HALO project](https://github.com/iosdec/crosspoint-halo).** Click any screenshot to open the full-size image.

### Plugins and themes

| Plugins screen | HALO theme |
| :---: | :---: |
| <a href="docs/images/razor-crest/plugins-page.png"><img src="docs/images/razor-crest/plugins-page.png" alt="Razor-Crest Plugins screen" width="280"></a> | <a href="docs/images/razor-crest/halo-theme.png"><img src="docs/images/razor-crest/halo-theme.png" alt="Razor-Crest HALO theme" width="280"></a> |

### Paper Guides (Decorators)

Ruled Paper and Graph Paper add optional guides behind EPUB text. Adjust the line darkness, thickness, and other style settings from **Settings → Reader → Decorators → Paper Guides**, or directly from the open-book Reader menu. Both photographs show the two styles side by side on actual readers.

| Ruled and Graph Paper while reading | Paper Guides settings |
| :---: | :---: |
| <a href="docs/images/razor-crest/decorators-paper-guides-reading.jpg"><img src="docs/images/razor-crest/decorators-paper-guides-reading.jpg" alt="Two e-readers displaying Ruled Paper and Graph Paper behind book text" width="330"></a> | <a href="docs/images/razor-crest/decorators-paper-guides-settings.jpg"><img src="docs/images/razor-crest/decorators-paper-guides-settings.jpg" alt="Two e-readers displaying Ruled Paper and Graph Paper settings" width="330"></a> |

### Automatic progress sync

Enable **Sync on Sleep** and **Sync on Book Open** independently under **Settings → Connectivity → KOReader Sync**. With an account configured, Razor-Crest can automatically attempt progress synchronization when the reader goes to sleep or opens a book, subject to network availability and sufficient battery.

| Automatic Progress Sync |
| :---: |
| <a href="docs/images/razor-crest/sync-on-sleep-and-book-open.jpg"><img src="docs/images/razor-crest/sync-on-sleep-and-book-open.jpg" alt="Razor-Crest KOReader Sync settings showing Sync on Sleep and Sync on Book Open" width="240"></a> |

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

Razor-Crest retains the original CrossPoint reading experience while introducing additional customization, statistics, and plugin capabilities not currently included in stock CrossPoint firmware.

- **Installable UI Themes** — Customize the reader's interface, including the home screen, headers, settings, artwork, and compatible UI fonts. Install or switch themes without reflashing firmware. Includes support for the [HALO theme](https://github.com/jadehawk/halo.crosspoint-theme), inspired by [IOSDEC's original CrossPoint HALO](https://github.com/iosdec/crosspoint-halo).
- **Reader Decorators / Paper Guides** — Display optional Ruled Paper or Graph Paper behind EPUB text, with adjustable darkness, line thickness, spacing, and dotted styling. Configure it from Reader settings or the menu inside an open book.
- **Standalone Wallpaper Packs** — Install and manage complete wallpaper collections directly from Plugin Hub. Select individual collections for the sleep screen, independently of the active UI theme.
- **Timed Sleep-Screen Refresh** — Automatically rotate wallpapers while the reader is asleep, with configurable intervals ranging from 1 minute to 24 hours. Includes device-specific wake handling and battery-consumption warnings on the X3.
- **Enhanced Reading Statistics integration** — Support the independent Reading Statistics plugin with native reading history, cached book covers, pairing, and compatible server synchronization on supported Razor-Crest firmware.
- **Reading Statistics dashboard** — With Dessen and the compatible plugin installed, browse device and book statistics, weekly activity, reading calendars, local books and available server totals.
- **Reading Statistics sleep customization** — Select a full-screen statistics image or configure a transparent overlay; the FULL plugin variant supports a native overlay editor on compatible PSRAM devices.
- **Reading Statistics import** — Import supported CrossInk 2.0 and vCodex history through the native integration, preserving the original records.
- **Enhanced Plugin Catalog Browsing** — Additional image previews, visual catalog layouts, cached content, and refresh controls for discovering and managing supported extensions.
- **Dedicated Plugin Management Web UI** — Manage every installed plugin from a separate Plugins page, including plugins without browser-based settings. View plugin details and use Reinstall or Remove controls.
- **Improved KOReader Sync Interface** — Compare local and remote reading positions using visual progress cards showing percentages, pages, chapters, and device information before choosing which position to keep.
- **Automatic KOReader Progress Sync** — Optional Sync on Sleep and Sync on Book Open settings attempt to synchronize reading progress without a manual sync action when a configured sync server is reachable.

These are **Razor-Crest additions**, not a claim that the underlying Plugin System, Plugin Hub, standard plugin installation, KOReader progress sync, the Dessen dashboard, or the merged static-catalog pagination fix are exclusive to this fork. Plugins such as [Wallpaper Downloader](https://github.com/jadehawk/wallpapers.crosspoint-plugin) and [Send2Ereader](https://github.com/jadehawk/send2ereader.crosspoint-plugin) remain separate, capability-based projects that can work with other compatible firmware.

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

On supported Razor-Crest firmware, the native app also supports local reading history, book covers supplied by the firmware, server pairing, history upload and refresh, and supported CrossInk 2.0/vCodex imports. The plugin WebUI supports local statistics and compatible CrossPoint Sync or Techy-Notes Sync server totals.

The FULL variant adds native overlay editing and additional history and book-cache functionality on compatible devices with at least 2 MiB of PSRAM. X3/X4 use Universal. See the [plugin documentation](https://github.com/jadehawk/reading-statistics.crosspoint-plugin) for installation, capabilities, and current release notes.

### 3. Reading Statistics on the sleep screen

The plugin supports two distinct display options:

- **Full-screen statistics image:** on supported native firmware, select a statistics page as the sleep image from the plugin settings.
- **Transparent Sleep Overlay:** configure the statistics source, metrics, goals and appearance in the plugin WebUI on Universal (including stock CrossPoint), or in the native editor on compatible FULL installations. Use a compatible transparent sleep mode, such as **Cover + Transparent**, to show the overlay with a book cover. On supported FULL installations, successful native server refreshes also update an existing owned overlay.

The [photo comparison](#reading-statistics) above shows both options and the differences between Universal and FULL.

### 4. Wallpaper collections and timed sleep refresh

Custom sleep screens can use **All wallpapers** (the combined `/.sleep` and `/sleep` folders) or a named, installed wallpaper pack. The **Wallpaper Collection** selector appears when you choose Custom sleep; collections are resolution-aware, and the chosen collection stays separate from your UI theme.

**Timed Sleep-Screen Refresh** can rotate locally saved wallpaper images while the reader remains asleep. The current menu offers **Off, 1 minute, 15 minutes, 30 minutes, 1 hour, 3 hours, 6 hours, 12 hours, and 24 hours**. Timer wakes perform SD/display work and return to deep sleep—not background plugin jobs or internet downloads. On X3, the firmware displays a battery-use warning; actual drain depends on the interval and hardware.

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

The fork's release workflow covers X3/X4, X4 Pro, X4 Classic, Seeed reTerminal Sticky, Paper Mono, MetalIO EInk4, EEGO A4, and BOOX Picco. OnePage Reader is CrossPoint-only because Razor-Crest exceeds its application partition limit. **Check the individual release assets** for actual availability and device naming; a listed build target is not a claim that every extension has been hardware-validated on that model. Use the firmware file built for your board only.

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
