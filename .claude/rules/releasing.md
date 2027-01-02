# Rule: releasing & prebuilt-binary hygiene (webOS 25)

**Applies to:** any change under `webos25/` in this fork (`dts_restore_plus`).

The shipped `.so` are **vendored, committed, and on-device-verified**, and they are
the source of truth. The release GitHub Action **packages** them on a version tag —
it does **not** rebuild from source. Three obligations follow:

1. **Keep the committed binaries in sync with their source.** If you change a
   binary-affecting file, you MUST rebuild, re-verify on a real webOS-25 TV, and
   re-commit the `.so` in the SAME change. Binary-affecting files:
   - the sources of the committed binaries, all in `webos25/restore/src/`:
     `gstdtsdec.c`, `gstdtsdec.h`, `dtsdec-track.h`, `lgroute.c`, `lgroute.h`,
     `lgroute-graph.h`, `lgroute-delay.c`, `lgroute-delay.h`, `lgroute-control.c`, `lgroute-control.h`, `gstadecswitch.c`,
     `gstadecswitch.h`, `truehd-mat.h`, `truehd-atmos.h`, `mlp-bitstream.h`, `atmos-state.h`, `audio-label.h`, `luna-call.h`,
     `edidaudio.c`, `edidaudio.h`, `edidhdmi.c`, `edidhdmi.h` (C1/G1 only, an off-by-default opt-in one C1 has run: re-verify it there),
     `earcdtsx.c`, `earcdtsx.h`, `gst116/gstdtsdec-c1.c` and `gst116/gstdtsdec116.c` (the C1/G1
     dtsdec: re-verify it on a C1, not a C5), `gst116/renderer-gate.h` (its wait for the noise guard, also in
     `4.4-out/`), `gst116/gstdtsdec114.c` (the Realtek webOS 5 dtsdec in
     `gst114-out/`, which includes `gstdtsdec116.c`: an off-by-default opt-in, verified on a 55NANO916NA and an OLED55BX6LB), `gst116/gstdtsdeclm21u.c` (the LM21U dtsdec in `lm21u-out/`, which includes it too: verified on a B1 and a QNED91, not a C5), `gst116/gsttruehddec116.c` (the C1/G1 TrueHD
     decoder, an off-by-default experimental opt-in no TV has run: QEMU tests only; its CX build in
     `gst114-out/` comes from the same file and has run on two CX TVs), `gst114/gstdtseac3.c` (the webOS 5 DTS to
     Dolby Digital Plus converter in `gst114-out/`, an off-by-default opt-in one BX has run), `gst118/gstpcm51dec.c` (the
     C2/G2/CS 5.1 decoders in `gst118-out/`, an off-by-default opt-in no TV has run),
     `gstdovip7.c` and `dovi-rpu-normalize.h` (Dolby Vision Profile 7 RPU normalization;
     `p7-114-out/` verified on a C1), `dovi-rpu-p81.h`, `dovi-rpu-own.h` and `dovi-rpu-webos5-6.h` (the same
     without LG's library, in `p7-114-out/`, `fel-114-out/`, `p7-cx-out/` and `p7-lm21u-out/`, no TV has run it),
     `compat-p7-cx.h` (the off-by-default CX and GX builds in `p7-cx-out/`, no TV has run them), `gst116/gstdovip7lm21u.c` (webOS 6 TVs with the LM21U chip, in
     `p7-lm21u-out/`, an off-by-default opt-in no TV has run), `gstdovifel.c`, `felshvc.c`, `felshvc.h` (the off-by-default
     Full Dolby Vision (FEL) plugin in `fel-out/`, verified on a C5; the form of the stream it
     makes on webOS 26 is confirmed on testers' C2 and C4, the C4 with the extra picture buffers: re-verify it there, not on the C5; its C1/G1 build in
     `fel-114-out/` adds `compat-fel-114.h` and two C1s have run an earlier build of it, see RELEASING.md), `https/gstsoupfast.c` and
     `https/nettle-2.7.1-armv8.patch` (the off-by-default https speed-up in `https-out/`, verified on one
     C1 and one CX: re-verify it there, not on the C5)
   - the `dts_support` patch / pinned sources / flags in `webos25/restore/build-demux.sh`, and the
     files it applies: `patch-hdmv-truehd-ac3.py`, `patch-m2ts-p7.py`, `patch-mkv-large-fonts.py` (also in `p7-114-out/`), `patch-mkv-gaps.py` (also in `p7-114-out/`; the CX and C2 have the same change
     in `gst/libgstmatroska.so`, made by `patch-cx-mkv-gaps.py`, which no TV has run yet), `patch-mp4-truehd.py`, `patch-mp4-text.py`,
     `patch-mkv-ddp-core.py` with `src/matroska-ddp-core.h` (only in `p7-114-out/`, verified on a C1),
     `patch-mp4-p7.py`, `patch-p7-rpu-state.py`, `patch-vc1-optional.py`, `src/tsdemux-p7.h`,
     `src/qtdemux-p7.h` and `src/qtdemux-truehd-index.h`
   - `webos25/restore/build.sh`, `build-truehd.sh`, `build-demux.sh`, `build-switch.sh`, `build-edid.sh`, `build-ts114.sh`, `build-p7-114.sh`, `build-gst116.sh`, `build-gst114.sh`, `build-lm21u.sh`, `build-p7-lm21u.sh`, `build-gst118.sh`, `build-fel.sh`, `build-fel-114.sh`, `build-p7-cx.sh`, `build-https.sh`, `build-4.4.sh`, and `src/lgroute-4.4.c`, `src/lgroute-4.4.h`, `src/compat-4.4.h`, `src/gstdtsddp.c`, `src/eac3-silence.h`
   - the kernel module: `webos25/kmod/core/`, `platform/`, `target/`, `earc_route_brk.c`,
     `build.sh`, `build.py`

   The committed binaries live in
   `webos25/restore/{out,truehd-out,demux-out,switch-out,edid-out,ts114-out,p7-114-out,gst116-out,gst114-out,lm21u-out,p7-lm21u-out,gst118-out,fel-out,fel-114-out,p7-cx-out,https-out,kmod-out,4.4-out}`.
   (`out/` holds `libgstdtsdec.so` and `lgroute-control`; `p7-114-out/` holds `libgstdovip7.so`
   and the 1.14.4 `libgstmatroska.so` for C1 Dolby Vision Profile 7; `kmod-out/` holds
   `earc_route-{5.4,6.12,4.4,4.4-cx}.ko`, copied from `webos25/kmod/out/`; `4.4-out/` holds the
   webOS 6 `libgstdtsdec.so`; `gst114-out/` holds the CX `libgsttruehddec.so`, the Realtek webOS 5 `libgstdtsdec.so`
   and the webOS 5 `libgstdtseac3.so`; `lm21u-out/` holds the LM21U `libgstdtsdec.so`, `p7-lm21u-out/` its `libgstdovip7.so`; `gst118-out/` holds the C2/G2/CS
   `libgstdtsdec51.so` and `libgsttruehddec51.so`; `fel-out/` holds `libgstdovifel.so`, `fel-114-out/` its C1/G1 build; `p7-cx-out/` holds the CX and GX `libgstdovip7.so` and `libgstdovifel.so`; `https-out/` holds the C1/G1 and CX `libnettle-fast.so` and `libgstsoup.so`. The 4.4 pair is for
   the C1, and `earc_route-4.4-cx.ko` has run on one CX. Neither can be checked on the C5: see
   RELEASING.md.)
   The app's `webos25/app/payload/**` `.so` are git-ignored and copied from
   `webos25/restore/**` at package time — never edit them there.

   A fix for a bug in LG's own code goes to every TV whose copy of that file we ship, in the same
   change, and gets a row in the shared fixes table of the `add-tv-generation` skill.

2. **Keep the user-facing docs in sync, in the same change.** A change to what a TV gets (a
   feature, switch, opt-in, profile, or what has been tested and where) updates every place
   that states it:
   - `README.md`: the **Which TVs** table, the app screens table, **Supported models**, and the
     section for that TV generation
   - `webos25/app/README.md`: the profile's section and the profile table's mechanism and status
   - `webos25/README.md` for webOS 25, `webos25/kmod/README.md` for the kernel module, and
     `RELEASING.md` for binaries
   Before committing, search them for the old claim (for example `rg -n 'No TrueHD'`) so no
   row still says it.

3. **Publish by tagging.** After any change you want released (binary, installer,
   or app), cut a release: `git tag webos25-<X.Y.Z> && git push origin webos25-<X.Y.Z>`.
   The **Release (webOS 25)** workflow builds the CLI tarball + the `.ipk` and
   publishes them. Confirm the run is green and both assets are attached.
   Something a tester still has to prove isn't released: it stays on a branch as a test build
   ([`branches.md`](branches.md)).

Do NOT hand-upload release assets or let the release drift behind the committed
binaries. Full procedure: [`RELEASING.md`](../../RELEASING.md). Agents: use the
`release-webos25` skill.
