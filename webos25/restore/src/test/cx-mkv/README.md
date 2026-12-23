# The CX and C2 MKV reader against upstream's

[patch-cx-mkv-gaps.py](../../../patch-cx-mkv-gaps.py) may change one thing in `gst/libgstmatroska.so`:
how many GAP events a silent track gets. `dump.c` plays a film through the reader and prints every
track's caps, every event, and the times, flags and SHA-1 of every buffer, from the start and after
four seeks. `compare.py` expects the same output from both files. For GAP events it checks that the
same tracks get them, that the first one stays, and that the last one ends at most 0.5 s earlier.

LG's reader needs LG's core (`gst_element_get_smart_properties`). For the CX, build GStreamer and
gst-plugins-base 1.14.4 from the commits in `build-p7-114.sh`. For the C2 family use a TV's root
folder (`ROOT`):

```sh
git show 730f00d:gst/libgstmatroska.so > old/libgstmatroska.so    # the file needs this name
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -o dump dump.c \
  $(pkg-config --cflags --libs gstreamer-1.0) -Wl,--allow-shlib-undefined
for k in old new; do
  GST_REGISTRY_FORK=no GST_PLUGIN_SYSTEM_PATH_1_0= qemu-arm -L ROOT -E LD_LIBRARY_PATH=/usr/lib:/lib \
    ./dump film.mkv ROOT/usr/lib/gstreamer-1.0/libgstcoreelements.so $k/libgstmatroska.so > $k.txt
done
python3 compare.py old.txt new.txt
```
