# Silent tracks in an MKV: GAP event test

`matroskademux` tells the player that a silent track has nothing yet. LG's sends that for nearly
every block of the other tracks, and a film with dozens of subtitle tracks then plays slowly.
[patch-mkv-gaps.py](../../../patch-mkv-gaps.py) limits it to two a second for each track. `run.py`
makes such a film, plays it through `probe.c` and checks the number of events and that every
subtitle and sound block still comes out.

It needs an armel compiler with the GStreamer headers, `qemu-arm` and a TV's root folder (`ROOT`):

```sh
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -o /tmp/probe probe.c \
  $(pkg-config --cflags --libs gstreamer-1.0) -Wl,--allow-shlib-undefined
python3 -B run.py --probe /tmp/probe --plugin /path/libgstmatroska.so \
  --core ROOT/usr/lib/gstreamer-1.0/libgstcoreelements.so --qemu "qemu-arm -L ROOT -E LD_LIBRARY_PATH=/usr/lib:/lib"
```
