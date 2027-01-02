# Full Dolby Vision (FEL): test clips, and the decoders of webOS 5 and 6

`film.hevc` and `mel.hevc` are for `test-dovifel.c` (`run-tests.sh`, section 20): moving boxes with
metadata of our own, one with a full and one with a minimal enhancement layer.

## LG's decoder in a simulator

Before the app offers FEL with a TV firmware, the code of its video decoder plays our streams. It is
the driver in the firmware and runs on a computer, with a stand-in for the chip that follows
pictures, references and buffers but makes no picture. LG's files can't be in this repository, so the
programs aren't either. On 2027-01-02, for the `vdec.bin` of each firmware:

| TV | Firmware | `vdec.bin` starts with | Played on a TV |
|---|---|---|---|
| C1, G1 | 03.15.95 | `712d657d` | no |
| C1, G1 | 03.21.20 | `253fc09e` | no |
| C1, G1 | 03.36.50 | `96eab299` | no |
| C1, G1 | 03.40.87 | `a1742bc3` | no |
| C1, G1 | 03.51.15, 03.53.31, 03.53.45 | `25564df1` | two C1s on 03.53.45 |
| CX, GX | 03.21.22 | `9e8b4677` | no |
| CX, GX | 04.30.61 | `162c661e` | no |
| CX, GX | 04.40.76 | `d9718202` | no |
| CX, GX | 04.50.56 | `36315902` | no |
| CX, GX | 04.63.25, 04.64.00 | `dc79ac91` | no |

Each played 13 clips, two of real films and eleven made for one thing each (open GOPs, deep reordering,
several slices, temporal layers and so on), with the 4 and with the 2 picture buffers that the driver can add,
and 48 skips. Every picture came out once and in order, in 4K, none of the small layer, and none lost
its reference. At most 18 of the 19 buffers of the chip were in use, and 206 MB of memory. The last two or
three pictures of a file are missing, as on any TV.

If the plugin counts on 2 added buffers where the driver adds 4, the two clips with the deepest reordering
need more than 19 and the others still play. If it counts on 4 where the driver adds 2, every clip with
ordinary B pictures stands still after 2 to 5 pictures. So the boot script says 2 when it can't read the
driver's setting. The kernels of a C1 (03.53.45) and a CX (04.64.00) both have it. A wrong number shows in
a report as `fel_buffers` beside `vdec_lite_model`.

## LG's player on a CX

The player there sends the stream through `libdv_ves_dmx_m.so` (dvsplitter) and `dvmdparse` first,
and joins picture and metadata by their time afterwards. In QEMU, with the files of 04.64.00, a FEL
clip of 289 pictures went through both: 289 pictures, 289 metadata, every one with its own. The
same for the other kinds (one layer, MEL, profile 8.1), and after skips.
