# Dolby Vision profile 7 to 8.1 without LG's library

`src/dovi-rpu-p81.h` compared with LG's `librpu_m.so` and with `dovi_tool` 2.3.4. The host tests
(`run-tests.sh`, section 18) run the small set in this folder. No TV has run the conversion yet.

## The files here

Each holds RPUs as two bytes of length and the NAL unit (`7c 01 19 ...`). In `rpus.bin` a length of
0 starts another film.

- `rpus.bin`: 14 RPUs from `dovi_tool`'s tests (`assets/tests/`, MIT licence, © quietvoid) in
  profiles 5, 7, 8.1 and 8.4, and 15 made from two of them: no active area, a changing one, RPUs that
  refer to an earlier mapping or leave out the sequence information, and no display metadata.
- `lg.bin`: what LG's library makes of them in `dovi-rpu-normalize.h`.
- `dovi_tool.bin`: what `dovi_tool -m 2` makes of them, without zeros at the end. Length 0 where it
  can't say: it doesn't add an active area and knows no earlier RPU.

## Larger comparisons

LG's 32-bit library ran under `qemu-arm` with the same conversion code as on the TV.

| Input | LG's library | `dovi_tool -m 2` |
|---|---|---|
| all RPUs of two FEL films (5183 and 2876), and the same as MEL (`dovi_tool -m 1`): 16,118 | the same bytes, with each of the builds from webOS 24 (`ceafbc07`), 25 (`a7434cf3`), 26 (`0b9a2d14`) and the C6 (`172be3da`) | the same bytes |
| one of the films as MKV and M2TS, 20 s of it as MP4, through our readers and `libgstvideoparsersbad.so` | the whole video stream is the same | MKV: the whole stream is the same as `convert --discard` in `base` mode |

Known differences, in input no film of ours has:

- Compressed display metadata and floating point coefficients: ours leaves such an RPU as it is.
- A reference to an RPU that never came: LG's library writes an identity mapping, ours leaves it.
- Metadata blocks of an unknown level: ours keeps them, LG's library drops or reorders them.

The library of a C1 (webOS 6) is laid out differently. With it `dovi-rpu-normalize.h` leaves the mapping of
a FEL film as it is, where ours and `dovi_tool` make it identity. MEL comes out the same.

## Damaged input

`test-dovi-rpu-p81.c` cuts and flips RPUs under ASan and UBSan. It is a libFuzzer target too, and
repairs the checksum so that the changes get past it:

```sh
clang -std=c99 -O1 -g -DDOVI_FUZZ -fsanitize=fuzzer,address,undefined \
  -o fuzz webos25/restore/src/test/test-dovi-rpu-p81.c && ./fuzz corpus/
```
