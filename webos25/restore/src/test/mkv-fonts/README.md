# MKV with very large fonts: streaming test

LG's `matroskademux` gives up on a web stream when the subtitle fonts in the file are over 50 MB.
[patch-mkv-large-fonts.py](../../../patch-mkv-large-fonts.py) jumps over them. `run.py` makes such
films, streams them through `probe.c` and checks that every block comes out and that the player
sees no flush.

It needs the same tools as [mkv-gaps](../mkv-gaps/README.md) and takes the same options.
