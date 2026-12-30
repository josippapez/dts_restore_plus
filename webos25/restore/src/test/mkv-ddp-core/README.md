# Blu-ray style Dolby Digital Plus in an MKV: name test

Such a track starts with a Dolby Digital core, and LG's `ac3parse` on webOS 6 names it by that first
frame. The TV then sends plain Dolby Digital to the receiver.
[matroska-ddp-core.h](../../matroska-ddp-core.h) gives it the right name. `run.py` makes a film with
five kinds of Dolby tracks, plays it twice through `probe.c`, and checks each name and that no frame
is missing.

It needs an armel compiler with the GStreamer headers, `qemu-arm`, a TV's root folder (`ROOT`) and
the GStreamer 1.16 files of a webOS 6 TV in it:

```sh
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -o /tmp/probe probe.c \
  $(pkg-config --cflags --libs gstreamer-1.0) -Wl,--allow-shlib-undefined
P=ROOT/usr/lib/gstreamer-1.0
python3 -B run.py --probe /tmp/probe --qemu "qemu-arm -L ROOT -E LD_LIBRARY_PATH=/usr/lib:/lib" \
  $P/libgstcoreelements.so $P/libgstaudioparsers.so /path/libgstmatroska.so
```

With `--keep FILE` it writes what came out. Only the first track may differ between a reader with the
change and one without it.
