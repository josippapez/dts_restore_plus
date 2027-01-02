# MP4 subtitles test

LG's `qtdemux` cut the first two bytes off every MP4 subtitle.
[patch-mp4-text.py](../../../patch-mp4-text.py) fixes that. `run.py` makes an MP4 with Latin, Greek
and Cyrillic subtitles, plays it through `probe.c` and checks each text and its time.

It needs FFmpeg and the same tools as [mkv-gaps](../mkv-gaps/README.md), and takes the same options.
