# Licensing notice: DTS Enabler / dts_restore_plus

This package ships several independently licensed components. Each keeps its own license; nothing
here relicenses anything. The full texts are alongside this file: [`LGPL-2.1.txt`](LGPL-2.1.txt),
[`GPL-2.0.txt`](GPL-2.0.txt) and [`MIT-qrcode-generator.txt`](MIT-qrcode-generator.txt).

`payload/` paths are the app's. "CLI" is the folder of the same file in `webos25/restore/` and in
the command line archive. Sources and scripts are in `webos25/` of the repository.

FFmpeg is n4.4.4 in every row, configured **without** `--enable-gpl`, `--enable-version3` and
`--enable-nonfree`.

### Project code

| Shipped artifact | License | Upstream / how it is built |
|---|---|---|
| App (`index.html`, `js/`, `css/`), JS service, `install.sh`, `init_dts25.sh`, `uninstall.sh`, `report-tv.sh`, `payload/4.4/init_4.4.sh` | LGPL-2.1-or-later | this project |
| `js/vendor/qrcode.js` | MIT | [qrcode-generator](https://github.com/kazuhikoarase/qrcode-generator) 2.0.4 by Kazuhiko Arase, unchanged |

### webOS 25 and 26 firmware

| Shipped artifact | License | Upstream / how it is built |
|---|---|---|
| `payload/webos25/libgstdtsdec.so` (CLI: `out/`) | LGPL-2.1-or-later | gst-plugins-bad `ext/dts` plugin with FFmpeg's `dca` decoder and `spdif` muxer linked in statically; built by `restore/build.sh` |
| `payload/webos25/lgroute-control` (CLI: `out/`) | LGPL-2.1-or-later | this project, `restore/src/lgroute-control.c`; built by `restore/build.sh` |
| `payload/webos25/libgstadecswitch.so` (CLI: `switch-out/`) | LGPL-2.1-or-later | this project, `restore/src/gstadecswitch.c`; built by `restore/build-switch.sh` |
| `payload/webos25/libedidaudio.so`, `libearcdtsx.so` (CLI: `edid-out/`) | LGPL-2.1-or-later | this project, `restore/src/edidaudio.c` and `restore/src/earcdtsx.c`; built by `restore/build-edid.sh` |
| `payload/webos25-demux/libgstisomp4.so` (CLI: `demux-out/`) | LGPL-2.1-or-later | gst-plugins-good, `dts_support` default flipped to TRUE, with MP4 TrueHD and Dolby Vision profile 7 patches; built by `restore/build-demux.sh` |
| `payload/webos25-demux/libgstmpegtsdemux.so` (CLI: `demux-out/`) | LGPL-2.1-or-later | gst-plugins-bad, `dts_support` default flipped to TRUE, with DTS and TrueHD/AC-3 patches; built by `restore/build-demux.sh` |
| `payload/webos25-demux/libgstmpegpsdemux.so` (CLI: `demux-out/`) | LGPL-2.1-or-later | gst-plugins-bad, `dts_support` default flipped to TRUE; upstream offers this source under MPL 1.1 or the LGPL, and it is used here under the LGPL; built by `restore/build-demux.sh` |
| `payload/webos25-demux/libgstmatroska.so` (CLI: `demux-out/`) | LGPL-2.1-or-later | gst-plugins-good, `dts_support` default flipped to TRUE, with a Dolby Vision profile 7 patch and fewer GAP events for silent tracks; links the system libbz2; built by `restore/build-demux.sh` |
| `payload/webos25-demux/libgstvideoparsersbad.so` (CLI: `demux-out/`) | LGPL-2.1-or-later | gst-plugins-bad with Dolby Vision profile 7 RPU normalization (`restore/patch-p7-rpu-state.py`); uses the TV's installed RPU library; built by `restore/build-demux.sh` |
| `payload/webos25-demux/libgstdovifel.so` (CLI: `fel-out/`) | LGPL-2.1-or-later | this project, `restore/src/gstdovifel.c` and `restore/src/felshvc.c`; uses the TV's installed RPU library; built by `restore/build-fel.sh` |
| `payload/webos25-truehd/libgstlibav.so` (CLI: `truehd-out/`) | LGPL-2.1-or-later | gst-libav; built by `restore/build-truehd.sh` |
| `payload/webos25-truehd/libavcodec.so*`, `libavformat.so*`, `libavfilter.so*`, `libavutil.so*`, `libswresample.so*` (CLI: `truehd-out/`) | LGPL-2.1-or-later | FFmpeg, with a make-up-gain/DRC patch to `libavcodec/mlpdec.c`; built by `restore/build-truehd.sh` |
| `payload/webos25-hdmi/earc_route-5.4.ko`, `earc_route-6.12.ko`, `earc-route-load.sh` (CLI: `kmod-out/`) | GPL-2.0-only | kernel module and its loader, derived from Glasshouse's `native/dts-forwarding` and lg-g5-dts, with an optical rule from mihir-io's LG-C5-DTS-Passthrough (see `kmod/NOTICE`); module built by `kmod/build.sh` |

### OLED A1, C1 and G1 (webOS 6)

| Shipped artifact | License | Upstream / how it is built |
|---|---|---|
| `payload/c1/libgstdtsdec.so` (CLI: `gst116-out/`) | LGPL-2.1-or-later | gst-plugins-bad `ext/dts` ported to GStreamer 1.16 (`restore/src/gst116/gstdtsdec-c1.c` and `gstdtsdec116.c`), with FFmpeg's `dca` decoder linked in statically; built by `restore/build-gst116.sh` |
| `payload/c1-lm21u/libgstdtsdec.so` (CLI: `lm21u-out/`) | LGPL-2.1-or-later | gst-plugins-bad `ext/dts` ported to GStreamer 1.16 and this project's `restore/src/gst116/gstdtsdeclm21u.c`, with FFmpeg's `dca` decoder and `ac3_fixed` encoder linked in statically; built by `restore/build-lm21u.sh` |
| `payload/c1-lm21u/libgstdovip7.so` (`p7-lm21u-out/`) | LGPL-2.1-or-later | this project, `restore/src/gst116/gstdovip7lm21u.c`, with its own RPU conversion (`restore/src/dovi-rpu-p81.h`); built by `restore/build-p7-lm21u.sh` |
| `payload/c1/libgsttruehddec.so` (CLI: `gst116-out/`) | LGPL-2.1-or-later | this project, `restore/src/gst116/gsttruehddec116.c`, with FFmpeg's `truehd` and `mlp` decoders linked in statically; built by `restore/build-gst116.sh` |
| `payload/c1/libgstdovip7.so`, `libgstmatroska.so` (CLI: `p7-114-out/`) | LGPL-2.1-or-later | Dolby Vision profile 7 HEVC wrapper (`restore/src/gstdovip7.c`, with the RPU conversion `restore/src/dovi-rpu-p81.h`) and LG GStreamer 1.14.4 gst-plugins-good matroskademux with Dolby Vision profile 7 patches, fewer GAP events for silent tracks and the right name for Blu-ray style Dolby Digital Plus tracks (`restore/src/matroska-ddp-core.h`); built by `restore/build-p7-114.sh` |
| `payload/c1/libgstdovifel.so` (CLI: `fel-114-out/`) | LGPL-2.1-or-later | this project, the same sources as `payload/webos25-demux/libgstdovifel.so` with `restore/src/compat-fel-114.h` and the RPU conversion `restore/src/dovi-rpu-p81.h`; built by `restore/build-fel-114.sh` |
| `payload/c1/libnettle-fast.so` (CLI: `https-out/`) | LGPL-2.1-or-later | GNU Nettle 2.7.1 with the ARMv8 AES-GCM patch by GitHub user altheus (`restore/src/https/nettle-2.7.1-armv8.patch`); built by `restore/build-https.sh` |
| `payload/c1/libgstsoup.so` (CLI: `https-out/`) | LGPL-2.1-or-later | this project, `restore/src/https/gstsoupfast.c`: loads the library above and hands out LG's own plugin; built by `restore/build-https.sh` |

### DTS-HD on kernel 4.4 (webOS 5 and 6)

| Shipped artifact | License | Upstream / how it is built |
|---|---|---|
| `payload/4.4/libgstdtsdec.so` (CLI: `4.4-out/`) | LGPL-2.1-or-later | gst-plugins-bad `ext/dts` plugin and this project's `restore/src/gstdtsddp.c`, with FFmpeg's `dca` decoder and `spdif` muxer linked in statically; built by `restore/build-4.4.sh` |
| `payload/4.4/libedidhdmi.so` (CLI: `edid-out/`) | LGPL-2.1-or-later | this project, `restore/src/edidhdmi.c`; built by `restore/build-edid.sh` |
| `payload/4.4/earc_route-4.4.ko`, `earc_route-4.4-cx.ko`, `earc-route-load.sh` (CLI: `kmod-out/`) | GPL-2.0-only | same module source and loader as above; module built by `kmod/build.sh` |

### OLED CX (webOS 5), C2, G2 and CS

| Shipped artifact | License | Upstream / how it is built |
|---|---|---|
| `payload/cx/libgstmatroska.so`, `libgstisomp4.so`, `libgstisomp4_1_8.so` (repository: root `gst/`) | LGPL-2.1-or-later | prebuilt files inherited from [`lgstreamer/dts_restore`](https://github.com/lgstreamer/dts_restore), LG GStreamer 1.14.4 gst-plugins-good; DTS demux restored, with the inherited Matroska Dolby Vision changes. The two isomp4 files are stripped of their debug info. `libgstmatroska.so` also sends fewer GAP events for silent tracks: machine code patched in by `restore/patch-cx-mkv-gaps.py`, the same change as `restore/patch-mkv-gaps.py` makes in the source |
| `payload/cx/libgstlibav.so` (repository: root `gst/`) | LGPL-2.1-or-later | prebuilt file inherited from `lgstreamer/dts_restore`, LG GStreamer 1.14.4 gst-libav, stripped of its debug info; dca decode with the inherited forced stereo-integer downmix |
| `payload/cx-p7/libgstdovip7.so`, `libgstdovifel.so` (CLI: `p7-cx-out/`) | LGPL-2.1-or-later | this project, the same sources as the two in `payload/c1/` with `restore/src/compat-p7-cx.h`; built by `restore/build-p7-cx.sh` |
| `payload/cx-p7/libgstmatroska.so` (CLI: `p7-114-out/`) | LGPL-2.1-or-later | the same file as `payload/c1/libgstmatroska.so` |
| `payload/cx-truehd/libgsttruehddec.so` (CLI: `gst114-out/`) | LGPL-2.1-or-later | the same `gsttruehddec116.c` built against LG's GStreamer 1.14.4 headers, with FFmpeg's `truehd` and `mlp` decoders linked in statically; built by `restore/build-gst114.sh` |
| `payload/cx-dts/libgstdtsdec.so` (CLI: `gst114-out/`) | LGPL-2.1-or-later | gst-plugins-bad `ext/dts` plugin and this project's `gstdtsdec114.c`, built against LG's GStreamer 1.14.4 headers, with FFmpeg's `dca` decoder linked in statically; built by `restore/build-gst114.sh` |
| `payload/cx-eac3/libgstdtseac3.so` (CLI: `gst114-out/`) | LGPL-2.1-or-later | this project, `restore/src/gst114/gstdtseac3.c`, with FFmpeg's `dca` decoder, `eac3` encoder and libswresample linked in statically; built by `restore/build-gst114.sh` |
| `payload/c2-51/libgstdtsdec51.so`, `libgsttruehddec51.so` (CLI: `gst118-out/`) | LGPL-2.1-or-later | this project, `restore/src/gst118/gstpcm51dec.c`, built twice, with FFmpeg's `dca`, `truehd` and `mlp` decoders linked in statically; built by `restore/build-gst118.sh` |
| `payload/c2-ts/libgstmpegtsdemux.so` (CLI: `ts114-out/`) | LGPL-2.1-or-later | LG GStreamer 1.14.4 gst-plugins-bad, unpatched; built by `restore/build-ts114.sh` |

Every `libgstdtsdec.so`, `libgsttruehddec.so`, `libgstdtseac3.so`, `libgstdtsdec51.so` and `libgsttruehddec51.so` here contains a statically linked copy of FFmpeg
(LGPL-2.1-or-later). As LGPL-2.1 section 6 requires, the complete source of the plugin and of
FFmpeg, and the script that builds and links them, are available under the offer below, so you can
modify FFmpeg and relink the plugin.
Releases before webos25-2.43 linked libdca instead, which made that plugin GPL-2.0-or-later.

## Written offer for corresponding source

The complete corresponding source for every binary here, together with the exact scripts used to
control compilation and installation, is published at:

  https://github.com/josippapez/dts_restore_plus

The tables above name the source and the build script of each file. The scripts run in containers
and need only that repository and the public sources they fetch or are given: LG's and upstream
GStreamer, gst-libav, FFmpeg and, for `build-gst116.sh`, glib, zlib and libffi.

The `payload/cx/` files are not rebuilt here: they are copied from the repository's root
`gst/`. The code of `libgstmatroska.so` differs from upstream's by the patch named above. The other
three are upstream's without the debug info. Their sources are LG's GStreamer 1.14.4 repositories at https://github.com/lgstreamer. See
also `webos25/app/payload/cx/README`.

FFmpeg is not vendored. The build scripts fetch n4.4.4 from https://git.ffmpeg.org/ffmpeg.git or
https://github.com/FFmpeg/FFmpeg, and only `build-truehd.sh` patches it. That source is part of
this offer: request it via the repository above and it will be provided.

This offer is valid for at least three years from the last distribution of this package. If you
received this package without access to that repository, request the corresponding source by opening
an issue there, or contact the distributor who gave you the package.

LG's GStreamer sources for webOS are published by LG at https://opensource.lge.com/ and mirrored
under https://github.com/orgs/lgstreamer/repositories; this project builds against those.

## Not endorsed by LG

This is an unofficial community project. It is not affiliated with, endorsed by, or supported by
LG Electronics. Provided "AS IS" without warranty of any kind.
