---
name: add-tv-generation
description: Add support for a new LG TV generation or model to dts_restore_plus — inspect its firmware without owning the TV, decide which restore mechanism applies, build any binary it needs, gate it exactly, and carry over the fixes the other TVs already have (such as the MKV reader fix for films with many tracks), and ship it without regressing a working profile. Use when someone reports an unsupported TV, when widening an existing profile to another firmware, when deciding whether a generation is viable at all, or when a new fix has to reach every TV.
---

# Add a TV generation to `dts_restore_plus`

Most of this is answerable from the **firmware image alone**, before anyone tests
anything. Do that first: it is faster than a round-trip with an owner, and it stops
you shipping a profile that could never have worked.

Read [`webos25/docs/MULTI-MODEL.md`](../../../webos25/docs/MULTI-MODEL.md) §1–2 for
the existing decision matrix and per-target recipes before adding a new row.

## 1. Get the firmware

The archive index is `https://tv.slada.sk/processed_fw.json` (~4 MB).

- **Match on `firmwareotaID`, never the version string.** LG reuses version numbers
  across boards: `23.25.55` is a C2/CS `HE_DTV_W22O_AFABATPU` build in the UK/US
  mirrors *and* a Realtek B3 `W23H` build in the JP mirror. Same number, different TV.
- Download from LG first: **`https://gscs-b2c.lge.com/downloadFile?fileId=<id>`**, where
  `<id>` is the file name in `relativePath` up to `---`. Probe it once with `-r 0-3` and
  **no `-L`**: 206 and the bytes `504b0304` (a zip) mean LG serves it; 302 means LG no
  longer does. `-L` follows that 302 to an HTML "no authority" page that looks like a
  download.
- Otherwise use the mirror, **`https://tv.slada.sk/<relativePath>`**. One file at a time,
  one connection: parallel ranges or repeated downloads get HTTP 429 and then refused
  connections for this machine's IP. On a 429 or a refused connection, stop and tell the
  user. Retrying or opening it in a browser (same IP) does not help.
- `lg.slada.sk` is a SvelteKit SPA that builds links client-side, so they are absent from
  the served HTML and every path guess returns the same ~25 KB page. If you need to see a
  link, use `agent-browser` and read the `href`s.
- `curl` needs **`--globoff`** for the mirror: its filenames contain parentheses.
- Verify the download against the index's `zipFileSha256` before trusting anything
  you read out of it.

```sh
curl -sS -r 0-3 -o probe -w '%{http_code}\n' 'https://gscs-b2c.lge.com/downloadFile?fileId=<id>'; xxd probe
curl -fsS -o fw.zip 'https://gscs-b2c.lge.com/downloadFile?fileId=<id>'
curl -fsS --globoff -o fw.zip 'https://tv.slada.sk/mirror2/UK/<id>---Software_File(Version_<v>).zip'   # if LG refused it
unzip -q fw.zip -d unz && ./epk2extract unz/*.epk
```

`epk2extract` (github.com/openlgtv/epk2extract, `./build.sh`) must print
**`Trying AES Key`** lines. None means it loaded no keys, not that the image can't be
opened. It reads `AES.key` only from the binary's own folder, so for a CMake build run
`cp -f epk2extract/keys/* epk2extract/build/src/`. The rootfs is **zstd** squashfs, so use
Homebrew `squashfs`; the bundled unsquashfs silently emits only `.pak`.

**`unsquashfs -l rootfs.pak` lists the whole tree without extracting**, which answers
most questions below for the price of the download alone.

## 1b. The kernel for the HDMI module (`webos25/kmod`)

The eARC/HDMI kernel module is built per kernel release, so a new release needs its
kernel image, not just the userspace plugins. Use the same archive index: each EPK
entry has a `kernelVersion` field, so find firmwares on the user's release (from
`uname -r`, or `KERNEL_RELEASE=` in `report-tv.sh` output) and match their boards by
`firmwareotaID`. After the download and `zipFileSha256` check above, the kernel is
`/boot/Image.lz4-<release>` in the extracted rootfs. On 33.22.x the EPK has no
`kernel.pak`, so the rootfs is the only place. The remaining steps (LZ4P unpacking,
symbol table, stock module, capture directory, tests) are in
[`webos25/kmod/README.md`](../../../webos25/kmod/README.md#adding-a-kernel).

In auto mode, building or running `epk2extract` may be blocked. Ask the user to
approve it, or to run it themselves.

## 2. Decide the mechanism from the image

Three things decide everything. Extract them and stop guessing.

| Check | Command on the extracted rootfs | Meaning |
|---|---|---|
| Is there a DTS decoder? | `strings usr/lib/gstreamer-1.0/libgstlibav.so \| grep -c 'Invalid number of primary audio channels'` | decoder-internals string, not a descriptor. 0 means absent even if `avdec_dca` appears in config |
| Is LG's decoder DTS-capable? | `strings usr/lib/gstreamer-1.0/libgstlgaudiodec.so \| grep -i 'x-dts\|LGADEC_CODEC_DTS'` | present = native path exists (C3/C4); absent = it was removed (C5) |
| Are the demuxers nerfed? | `strings usr/lib/gstreamer-1.0/libgstmatroska.so \| grep -c 'audio/x-dts'` | 0 = nerfed (CX). Non-zero = fine, the decoder is the problem |
| What does config claim? | `grep -E 'dts_audiodec\|avdec_dca' etc/gst/gstcool.conf` | a rank entry is **not** proof of a decoder. C2 lists `avdec_dca=0` for a decoder that is not in the build |

Beware the **false-capability trap**: `device_codec_capability_config.json` still lists
`DTS`/`DTSE`/`DTSH` on sets where LG removed the decoder entirely, and a registered
`dts_audiodec` element is not proof either. Trust decoder-internals strings.

Then pick:

- **decoder present, demuxer nerfed** → demuxer-override (CX).
- **decoder absent, demuxers fine** → inject a decoder (C2, webOS 25).
- **decoder present and working, only a demuxer gate off** → flip the gate (C3).
- **no decoder anywhere and no loadable payload** → refuse with a diagnostic profile.
  A GStreamer version match alone never justifies inheriting another family's mechanism.

## 3. The plugin ABI rule — this is what makes reuse possible

`gst_plugin_check_version()` rejects a plugin only when
`major != GST_VERSION_MAJOR || minor > GST_VERSION_MINOR`
(`gstplugin.c:487` in the webOS-25 tree).

**An older-minor plugin loads on a newer core.** That is why 1.14.4 binaries run on a
1.18.5 C2, and it usually means you do **not** need that generation's LG source.

**Loading is not the same as behaving.** An older plugin brings older behaviour with
it: the C2's 1.14.4 `libgstlibav.so` loads perfectly and also carries LG's forced
stereo downmix. Weigh the behavioural delta, not just whether it loads. Check
what LG actually publishes before assuming you need it: the `lgstreamer` org has only
1.14.4 (CX) and 1.24.0 (webOS 25) — **no 1.18 tree exists**.

Also check whether the feature is even gated in the older tree. LG's `dts_support`
gate around TS DTS exists in 1.24 but **not** in 1.14.4, so the 1.24 build needs a
source patch and the 1.14.4 build is a plain compile of published source.

## 4. Build, if you need to

Model on the closest existing script rather than writing a new one:

- `webos25/restore/build-demux.sh` — demuxers, meson, `debian:11-slim`, armel
- `webos25/restore/build-truehd.sh` — a `libgstlibav.so` with its own shared ffmpeg libraries
- `webos25/restore/build.sh` — a decoder with ffmpeg linked in statically (webOS 25)
- `webos25/restore/build-gst116.sh`, `build-gst114.sh`, `build-gst118.sh` — the same for
  GStreamer 1.16 (C1), 1.14.4 (CX) and 1.18 (C2/G2/CS)
- `webos25/restore/build-4.4.sh` — the webOS 6 DTS-HD decoder
- `webos25/restore/build-ts114.sh` — a 1.14.4 tree built for an older ABI

Target ABI for these sets: ELF32 ARM EABI5, `e_flags 0x05000200` (soft-float),
`/lib/ld-linux.so.3`. Verify with `file`, `od -An -tx4 -j36 -N4`, `readelf -d`, and
compare max GLIBC (`objdump -T | grep -oE 'GLIBC_[0-9.]+' | sort -uV | tail -1`) against
a binary already known to run on that TV.

**Era-appropriate tooling matters.** meson 1.4.2 cannot configure a 1.14.4 tree; use
bullseye's meson 0.56.2 or autotools. Expect a few upstream defects in old trees and
fix them at build level, never by patching the vendored source.

## 4b. Carry the shared fixes over

LG's bugs are usually in every generation, and a new reader or decoder built from LG's source brings
them back. Before you ship, go through this table for the new TV. For each row, the TV gets the fix,
or the docs say that it doesn't and why.

| Fix | What it does | Where it is | How to check it |
|---|---|---|---|
| Silent MKV tracks | LG's `matroskademux` sends a GAP event for each silent track on nearly every sound block. A TrueHD film with 40 subtitle tracks then plays at a fraction of its speed | built from source: `patch-mkv-gaps.py`, called by `build-demux.sh` and `build-p7-114.sh`. Prebuilt `gst/libgstmatroska.so` (CX, C2, G2, CS): `patch-cx-mkv-gaps.py`. LG's own reader, patched on the TV by an app switch: `app/service/lib/mkv-readers.json` (below) | `src/test/mkv-gaps/run.py` fails on LG's file and passes on ours |
| MKV fonts over 50 MB | LG's `matroskademux` gives up on a web stream whose fonts are over 50 MB ("Fail To Demultiplex"). Ours jumps over them | built from source: `patch-mkv-large-fonts.py`, called by `build-demux.sh` and `build-p7-114.sh`. Not in the prebuilt `gst/libgstmatroska.so` (CX, C2, G2, CS), and TVs with LG's own reader don't have it | `src/test/mkv-fonts/run.py` |
| Dolby Vision profile 7 | MKV, MP4 and M2TS play as Dolby Vision, only while our RPU parser is bound | the same build scripts, `patch-m2ts-p7.py`, `gstdovip7.c`. webOS 22 to 24, MKV only, as an app switch: the C1's reader and `build-fel-118.sh`, `app/service/lib/dv-mkv.js` (no TV has run it) | a profile 7 MKV shows the Dolby Vision badge, an 8.1 one still does |
| Blu-ray style Dolby Digital Plus | such a track has a Dolby Digital core first, so LG calls it `ac3` and the receiver doesn't get Dolby Digital Plus | webOS 25: `adecswitch` corrects LG's label. C1/G1, MKV only: `patch-mkv-ddp-core.py`, called by `build-p7-114.sh`; works on a C1 (#151). The CX and C2 family don't have it and nobody has checked them | `src/test/mkv-ddp-core/run.py` |
| TrueHD and DTS in the readers | tracks that LG hides | `build-demux.sh`, `patch-hdmv-truehd-ac3.py`, `patch-mp4-truehd.py` | the app's self-tests |
| MP4 subtitles | LG's GStreamer 1.24 `qtdemux` cuts the first two bytes off every line. The 1.14 readers in `gst/` don't | `patch-mp4-text.py`, called by `build-demux.sh` | `src/test/mp4-text/run.py` |

- **A TV that keeps LG's own reader has none of these**, except that the app's **Smoother MKV
  films** switch gives it the silent-track fix, if its file is in the table, and **Dolby Vision in MKV
  films** (webOS 22 to 24) gives it the C1's reader. Check LG's file with
  `src/test/mkv-gaps/run.py` before you say it's fine.
- **Adding a TV to the switch** is one entry in `app/service/lib/mkv-readers.json`; the app needs
  no other change. Take `libgstmatroska.so` from that firmware (never commit it), find the
  registers and addresses `regs` names in its `gst_matroska_demux_sync_streams` (inlined code;
  `patch-lg-mkv-gaps.py` says what each is), then
  `python3 webos25/restore/patch-lg-mkv-gaps.py --build <file> ctx=r4 ... 'moved=<instruction>'`
  (needs llvm; `LLVM` sets its folder) prints the entry. Add it with a `tvs` text, run
  `src/test/mkv-gaps/run.py` on the file it makes, and update the docs that list the TVs.
- **A new fix goes the other way:** apply it to every committed copy of that file (`git ls-files
  '*libgstmatroska.so'` for the MKV reader). Then add a row here.
- **A TV that has the app already must get it.** After an update the app runs Enable by itself when a
  staged file differs from the one it ships. A new file needs its `w25_pd_cmp` line in
  `app/service/lib/detect.js`, or such a TV keeps the old one, and a test like "an app update with a new MKV reader asks for Apply" in
  `app/service/test/app-folder.test.js`.
- **Describe it for that TV too:** the file's row in `app/licenses/NOTICE.md`, the TV's section in
  `app/README.md`, and `webos25/README.md`, with what has run on a real TV and what hasn't.

## 5. Gate it exactly

Copy the C2 posture (`C2_EXPECTED_SETS` in `app/service/lib/cx-constants.js`). A gate is a **list of known
images**, not a loosened range:

- accept known webOS + GStreamer **pairs**, so a mixed pair never matches. Don't list firmware
  numbers: LG ships the same plugins under several, and a C2 was refused for that alone (#139);
- match the three stock plugin hashes as a **set**, never field-by-field across sets, or
  a chimera of two firmwares passes;
- name the failing gate in the refusal. "One of seven gates mismatched" is unactionable
  and cost several round-trips before it was fixed;
- adding a set to the list does **not** promote the profile. Hardware verification
  is separate.

## 6. Never regress a working profile

The single most important rule when widening an existing profile.

- Anything unproven on the target is an **optional** bind: if it cannot stage, or its
  loader trace reports `not found`, record a skip reason and **return success**. The
  mandatory set keeps working. See the TS handling of `c2_payload` in `app/service/lib/c2-shell.js`.
- Add a new element to the registry proof list **only when it actually bound**.
- Put per-generation payloads in their **own** directory. `payload/cx/` is shared with
  the CX profile; adding a file there changes CX behaviour.
- Every enable/disable path must stay reversible, and `Disable` must not depend on the
  state being tidy.
- Cover all four paths in `app/service/test/c2-ts.test.js`: not shipped,
  dependency unresolved, usable, and no stock target to override. Then make the change
  hard-fail locally and confirm the test goes red. A guard that cannot fail is not a guard.

## 6b. Walk the whole KV chain, and run the checks

Most of the bugs in the C2 TS work were one shape: **a value changed in one place and
not the others**. A single fact crosses five hand-synced points, and missing any one
of them fails silently:

```
shell variable -> echo "KEY=" -> JS reads kv.KEY -> status/UI field -> self-test asserts it
```

When you add a value, walk all five. Then run the guards:

```sh
node webos25/restore/check-kv-sync.js      # every emitted key is consumed, and vice versa
sh   webos25/restore/check-init-sync.sh
sh   webos25/restore/check-revert-sync.sh
sh   webos25/restore/check-report-sync.sh
sh   webos25/restore/check-manifest-floor.sh
sh   webos25/restore/check-glibc-floor.sh
node --test 'webos25/app/service/test/*.test.js'
cd webos25/restore && sh src/test/run-tests.sh
```

`check-kv-sync.js` catches produced-but-unread and read-but-unproduced for the
UPPER_SNAKE probe keys. It **cannot** judge short lowercase keys (`mp4`, `ts`) — those
need a real assertion in `app/service/test/profile.test.js`; see the self-test-map test there.

### Every place a new generation touches

- `app/service/lib/`:
  - `constants.js`, `cx-constants.js`: profile, payload folder and accepted firmware
  - `detect.js`: probe, profile selection and verdict
  - `w25-shell.js`, `c2-shell.js`, `cx-shell.js`: staging, apply, detach and cleanup
  - `state-probe.js`: the status probe. `methods-core.js`: the `status` and `enable` handlers
  - `self-test.js`: the self-test. `logging.js`: the log fields
- `app/js/view.js` (what each TV shows) and `app/js/render-status.js`
- `.github/workflows/release.yml`: staging the payload into the `.ipk`
- `app/service/test/helpers.js` (the fixture) and the matching `*.test.js` (new-path tests)
- docs: the list in [`.claude/rules/releasing.md`](../../rules/releasing.md), `MULTI-MODEL.md` and
  the profile's design doc

## 7. Make failures diagnosable before asking an owner to test

Every round-trip costs hours. Aggregate messages cost several.

- Log the **inputs** behind a verdict, not just the verdict: the measured values, the
  mount states, and the raw `REFUSED=`/`REASON=` output of the apply.
- Name the specific file and missing library, never "one of four failed".
- The log lives at `installed/log/dtsenabler.log` in the app's folder. Do not use `/tmp`;
  it is cleared on these TVs, which is why an owner asked for a log and found nothing.
- Remember the UI toast auto-hides after ~5s, so anything only shown there is lost.

## 8. Ship and verify

Follow [`.claude/rules/releasing.md`](../../rules/releasing.md) and the
`release-webos25` skill. A binary that has not run on real hardware ships **off by default**:
behind an opt-in or as an optional bind, and never called verified.

For an unverified generation, the honest sequence is: build → gate → optional bind →
release → owner tests → only then promote wording, self-test coverage, and docs.

## Mistakes this project has actually made

Each of these cost real time; none is hypothetical.

1. Trusting a **descriptor or config entry** as proof of a decoder. Use decoder-internals strings.
2. Assuming a registered element means a working codepath. On C2, `dts_audiodec` is registered over a 128 KB stub.
3. Letting a **behavioral guess override an exact match** — a registered `dts_audiodec` relabelled an exact-matched C2 as `native-dts-gated` and hid its opt-in.
4. Making a value expand in one generated script and forgetting the others. Every C2 script runs under `set -u`; an unbound variable kills the probe and everything after it silently returns empty.
5. Verifying a change against one generated script only. Generate **all** of them and `sh -n` each.
6. Deriving a mount's expected source from the **longest** mountpoint prefix. If `/var` is its own filesystem, that is the wrong device and your own mounts read `foreign`.
7. Comparing an unresolved path against a mount table that records **resolved** paths.
8. Shipping a new payload file as mandatory. It takes away a working install on any TV that lacks its dependencies.
