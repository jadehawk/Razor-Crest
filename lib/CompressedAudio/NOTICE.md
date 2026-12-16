Experimental Metalio Plus only. Do not distribute until third-party licensing and hardware testing are reviewed.
minimp3: lieff/minimp3 eeac2cfdd459f29581132419f870c55cb76c1ddc (CC0).
minimp4: lieff/minimp4 67a67d0c5cd96c12131c52c067fe0db2a4fd123f (CC0).
Helix AAC C sources: pschatzmann/codec-helix 1c98fa0739f846d08918a292d959003196ff400e. Individual headers identify RPSL/RCSL; distribution obligations require review. RPSL text included. AAC-LC only.
Local minimp4 adaptation: renamed its private STR_TAG print macro to MINIMP4_PRINT_TAG to avoid the firmware translation scanner. No decoder behavior changed.
Local embedded adaptation: MP4 sample-size, chunk-offset and sample-to-chunk tables are SD-backed with an 8 KiB metadata cache; per-sample timestamps and sync tables are disabled for AAC-LC. Metadata allocations are bounded, failed-open cleanup is unconditional, and realloc ownership is preserved. Host fixtures exercise up to 20 hours of AAC samples with 64-bit chunk-offset tables.

Sonic Lite: waywardgeek/sonic b93885dcb70aae50c6f76b0fe4e0868f029a077e, Bill Cox (Apache-2.0). Pitch-period search and overlap-add adapted for bounded per-session 16 kHz PCM processing. License in licenses/Sonic-Apache-2.0.txt.
