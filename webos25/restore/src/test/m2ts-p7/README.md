# Dolby Vision profile 7 in M2TS: join test

A UHD Blu-ray stream has the main video and the enhancement layer on two PIDs. Our `tsdemux`
must give out one video track with both. `run.py` makes such streams with random bytes in the
NAL units, plays them through the library in `probe.c`, and compares every buffer with a join
written in Python. It covers discs, tsMuxeR files and Dolby's own layout, layers that start
late, end early or have gaps, different coding orders, the clock wrap, seeks, and streams that
must be given out as before.

Run it in the demux build container, as described for the
[HDMV TrueHD/AC-3 test](../hdmv-ac3/README.md#run-in-the-demux-build-container), with these
two commands in place of `run-qemu.py`:

```sh
apt-get install -y --no-install-recommends qemu-user
python3 -B webos25/restore/src/test/m2ts-p7/run.py --plugin /out/libgstmpegtsdemux.so \
  --gst-libdir /opt/gst/lib --pkgconfig /opt/gst/lib/pkgconfig \
  --pkgconfig /usr/lib/arm-linux-gnueabi/pkgconfig --sysroot /
```

It writes `/run/dts25/p7-dv`, the file that turns profile 7 on, so use a container and not a
machine that needs it. For a build of LG's GStreamer for your own machine, add `--cc cc --qemu ""`.
