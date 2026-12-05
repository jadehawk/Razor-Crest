# Metalio E-Ink 4 Plus beta
This isolated branch uses the S31-specific PlatformIO 6.2.0 core and the merged
FreeInk SDK. Stable excludes it; Nightly includes it with PlatformIO 6.2.0 and the expanded layout.
Build target: `metalio_eink4_plus-gh_release`. Use the local builder option 9.
The SDK merge must be published to the fork before GitHub can recursively check
out this branch. Publish only after device testing: use the device-only beta
workflow with its explicit publish input or a prerelease with the same naming
contract. Tag: `razor-crest-metalio-plus-beta-v<base>-<7-char SHA>`; asset:
`razor-crest-<base>-beta-<7-char SHA>-metalio-eink4-plus.bin`. GitHub must expose
the asset SHA-256 digest for the flasher to offer it. Nightly OTA uses the regular Razor-Crest nightly feed. Razor-Crest uses two
7.5 MiB application slots in `partitions_metalio_plus.csv`. Use the web flasher
for switching to/from CrossPoint (which uses 6.25 MiB slots); do not switch
firmware via OTA or SD update. SD updates are for the same firmware/layout only.
Timed sleep screen refresh is
unavailable because the Plus powers off in sleep.
