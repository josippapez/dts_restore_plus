# Dual-track Dolby Vision profile 7 in MP4

Run on Linux or WSL with Python 3, `qemu-arm`, the webOS SDK for the seek
probe, an ARM soft-float sysroot with
glibc 2.34 or newer for the FEL plugin, and LG GStreamer 1.24 with its ARM
`gst-launch-1.0` and core elements. Use the same prefix as for the
[MP4 TrueHD tests](../mp4-truehd/README.md).

```sh
python3 webos25/restore/src/test/mp4-p7/run-qemu.py \
  --sysroot /path/to/arm-sysroot --gst-prefix /path/to/lg-gstreamer \
  --sdk /path/to/arm-webos-linux-gnueabi_sdk-buildroot
```

The test uses the committed MP4 reader and FEL plugin. Pass `--plugin` to
check another `libgstisomp4.so`. The P7 marker, registry and MP4 files live
in a temporary directory.

In pull and push mode, a pair of HEVC tracks with different timescales must
give one profile 7 video pad. Check every byte, including the type 63 wrapper
and the unchanged RPU. A malformed sample, a gap and an early end of the
enhancement track must leave the corresponding base pictures intact.
With the FEL parser absent or at rank zero, or with two-byte NAL lengths,
both tracks must come out separately with LG's compositor caps.
With `/run/dts25/p7-own-rpu` at `base` they are joined without the FEL parser too.

The `hvc1` + `dvh1` fixture keeps the enhancement layer's VPS, SPS and PPS
only in `hvcC`. Each must appear wrapped in a type 63 NAL before the first
enhancement picture. The [shared probe](../m2ts-p7/probe.c) seeks to 1 s.
The same headers must appear once again on picture 24. The extra SEI array
in `hvcC` must stay out of the samples.
