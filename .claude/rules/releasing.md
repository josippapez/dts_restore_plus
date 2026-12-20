# Rule: releasing & prebuilt-binary hygiene (webOS 25)

**Applies to:** any change under `webos25/` in this fork (`dts_restore_plus`).

The shipped `.so` are **vendored, committed, and on-device-verified**, and they are
the source of truth. The release GitHub Action **packages** them on a version tag —
it does **not** rebuild from source. Two obligations follow:

1. **Keep the committed binaries in sync with their source.** If you change a
   binary-affecting file, you MUST rebuild, re-verify on a real webOS-25 TV, and
   re-commit the `.so` in the SAME change. Binary-affecting files:
   - the sources of the committed binaries, all in `webos25/restore/src/`:
     `gstdtsdec.c`, `gstdtsdec.h`, `dtsdec-track.h`, `lgroute.c`, `lgroute.h`,
     `lgroute-graph.h`, `lgroute-control.c`, `lgroute-control.h`, `gstadecswitch.c`,
     `gstadecswitch.h`, `truehd-atmos.h`, `mlp-bitstream.h`, `atmos-state.h`, `audio-label.h`,
     `edidaudio.c`, `edidaudio.h`, `earcdtsx.c`, `earcdtsx.h`, `gst116/gstdtsdec116.c` (the C1/G1
     dtsdec: re-verify it on a C1, not a C5), `gst116/gsttruehddec116.c` (the C1/G1 TrueHD
     decoder, an off-by-default experimental opt-in no TV has run: QEMU tests only; its CX build in
     `gst114-out/` comes from the same file),
     `gstdovip7.c` and `dovi-rpu-normalize.h` (Dolby Vision Profile 7 RPU normalization;
     `p7-114-out/` verified on a C1)
   - the `dts_support` patch / pinned sources / flags in `webos25/restore/build-demux.sh`
   - `webos25/restore/build.sh`, `build-truehd.sh`, `build-demux.sh`, `build-switch.sh`, `build-edid.sh`, `build-ts114.sh`, `build-p7-114.sh`, `build-gst116.sh`, `build-gst114.sh`, `build-4.4.sh`, and `src/lgroute-4.4.c`, `src/lgroute-4.4.h`, `src/compat-4.4.h`, `src/gstdtsddp.c`, `src/eac3-silence.h`
   - the kernel module: `webos25/kmod/core/`, `platform/`, `target/`, `earc_route_brk.c`,
     `build.sh`, `build.py`

   The committed binaries live in
   `webos25/restore/{out,truehd-out,demux-out,switch-out,edid-out,ts114-out,p7-114-out,gst116-out,gst114-out,kmod-out,4.4-out}`.
   (`out/` holds `libgstdtsdec.so` and `lgroute-control`; `p7-114-out/` holds `libgstdovip7.so`
   and the 1.14.4 `libgstmatroska.so` for C1 Dolby Vision Profile 7; `kmod-out/` holds
   `earc_route-{5.4,6.12,4.4,4.4-cx}.ko`, copied from `webos25/kmod/out/`; `4.4-out/` holds the
   webOS 6 `libgstdtsdec.so`; `gst114-out/` holds the CX `libgsttruehddec.so`. The 4.4 pair is verified on a C1, not the C5: see RELEASING.md.)
   The app's `webos25/app/payload/**` `.so` are git-ignored and copied from
   `webos25/restore/**` at package time — never edit them there.

2. **Publish by tagging.** After any change you want released (binary, installer,
   or app), cut a release: `git tag webos25-<X.Y.Z> && git push origin webos25-<X.Y.Z>`.
   The **Release (webOS 25)** workflow builds the CLI tarball + the `.ipk` and
   publishes them. Confirm the run is green and both assets are attached.

Do NOT hand-upload release assets or let the release drift behind the committed
binaries. Full procedure: [`RELEASING.md`](../../RELEASING.md). Agents: use the
`release-webos25` skill.
