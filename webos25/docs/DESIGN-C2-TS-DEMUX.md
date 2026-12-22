# DESIGN — TS/M2TS containers for the C2/G2/CS profile

Status: **shipped in app 2.7.12 (`webos25-2.17`).** TS and M2TS play on an OLED55CS6LA on
webOS 24 (`23.25.55`, issue #1). Open: live TV and recordings, see [below](#the-bind-is-system-wide).

The file is `webos25/restore/ts114-out/libgstmpegtsdemux.so` (246.7 KB, sha256
`c2fb3c63677cd267820984f37173772cb281929422099eb1b00e3707479dab1d`), built by
`webos25/restore/build-ts114.sh`. It ships in `payload/c2-ts/`, and the profile binds it over the
stock demuxer. If it does not load on the TV, MP4 and MKV still work. The profile itself is in
[`../app/README.md`](../app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in).

## LG's 1.14.4 TS demuxer needs no patch

The webOS-25 (1.24) work needs a source patch because LG wrapped upstream's DTS
handling in `#ifdef DTS_SUPPORT` plus a runtime `demux->dts_support`, defaulting
FALSE, and `build-demux.sh` flips that default.

**That gate does not exist in LG's 1.14.4 tree.** In
`lgstreamer/gst-plugins-bad@lg`, `gst/mpegtsdemux/tsdemux.c` contains zero
occurrences of `DTS_SUPPORT`, its sink template advertises
`audio/x-dts; audio/x-dtsh; audio/x-dtse; audio/x-dtsl`, and
`case ST_PS_AUDIO_DTS:` sets `audio/x-dts` unconditionally. The
`DRF_ID_DTS1/2/3/DTSH` registration paths and `set_caps_for_private_dts()` are
present too. LG added the gate somewhere after 1.14.4.

So this is a **plain build of published source**, with no patch step at all.

## Why a 1.14 plugin loads on a 1.18 TV

`gst_plugin_check_version()` rejects a plugin only when
`major != GST_VERSION_MAJOR || minor > GST_VERSION_MINOR`.
14 ≤ 18, so it loads.

Compared with `gst/libgstmatroska.so` it needs two more libraries, `libgstcodecparsers-1.0.so.0`
and `libgstmpegts-1.0.so.0`. Both are in the `23.25.55` image, and the highest glibc symbol is
`GLIBC_2.7`, the same as the other files.

Keeping LG's own tree (rather than upstream 1.18) also keeps LG's TS extensions —
`app_type`/RTC, dtcpip, miracast LPCM and the LG descriptor paths — which an
upstream demuxer would drop, with unknown effect on live TV and DVR.

## Build

`webos25/restore/build-ts114.sh`, modelled on `build-demux.sh`: `debian:11-slim`,
`dpkg --add-architecture armel`, snapshot pin `20250601T000000Z`,
`gcc-arm-linux-gnueabi`, meson cross file. Source is `lgstreamer/gst-plugins-bad`
branch `lg` (1.14.4) built against matching 1.14.4 `gstreamer` and
`gst-plugins-base`. `tsdemux.c` is compiled **untouched**, and the script asserts
the no-patch premise (zero `DTS_SUPPORT`, the sink caps template, the
`ST_PS_AUDIO_DTS` case) on the host and again in-container, so a future `lg`
revision that adds the gate fails the build instead of silently shipping.

Three findings worth keeping:

- **meson 1.4.2 cannot configure a 1.14.4 tree.** The script uses bullseye's own
  **meson 0.56.2** from apt instead of `build-demux.sh`'s pip pin.
- Three upstream/LG defects in the 1.14.4 tree needed build-level workarounds, none
  of them a source patch: `-Dwith-ptp-helper-permissions=none` crashes core's own
  post-install script (used setuid-root instead); `gst-plugins-base`'s `use_orc=no`
  branch never defines the `orc_dep` that `audiomixer` references (left orc on auto
  with orc absent); and `gst-libs/gst/basedrm/meson.build` closes its `endif` before
  the `declare_dependency` that uses `gstbasedrm` — the **same** defect, with the
  same one-line fix, that `build-demux.sh` already applies to `gst-libs/gst/mpdclient`.
- The build is bit-for-bit reproducible: the container image was torn down and the
  rebuild produced an identical sha256.

## The bind is system-wide

Every player on the TV gets this demuxer, not only file playback. **Live TV and DVR recordings
have not been checked with it**, and no tester has reported on them. That is the regression to
look for.

Which DTS recognition site a `.ts` lands in is decided by its PMT. The table in
[`WEBOS25-DTS.md`](WEBOS25-DTS.md#ts-container-coverage--which-tsm2ts-files-actually-work) is for
the 1.24 demuxer. It has not been compared with this one.
