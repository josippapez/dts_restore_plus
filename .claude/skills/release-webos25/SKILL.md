---
name: release-webos25
description: Cut a webOS 25 release for this fork (dts_restore_plus) — verify the committed prebuilt binaries are current, rebuild + re-verify them on-device if any binary-affecting source changed, then tag to trigger the release-on-tag GitHub Action that packages the CLI tarball + builds the .ipk. Use whenever publishing a release, or after changing the DTS/TrueHD/demuxer sources, build scripts, install.sh/init_dts25.sh, or the app.
---

# Release a webOS 25 build (`dts_restore_plus`)

Authoritative details live in [`RELEASING.md`](../../../RELEASING.md). This skill is
the checklist to follow.

## Core rule

The shipped binaries are **vendored + on-device-verified**, committed under
`webos25/restore/out` and every `webos25/restore/*-out` folder. The release Action **packages** these
committed binaries — it does **not** rebuild from source. So they must be current
before you tag. The app's `webos25/app/payload/**` `.so` are git-ignored and copied
from `webos25/restore/**` at package time.

## Decide: do the binaries need a rebuild?

Rebuild, re-verify and re-commit when the change touches anything on the
**binary-affecting list** in [`.claude/rules/releasing.md`](../../rules/releasing.md). Check
that list every time: it covers every decoder, demuxer, helper and kernel module, and one
source file can feed two binaries (`gstdtsdec.c` is also compiled into
`4.4-out/libgstdtsdec.so`).

Edits to `install.sh` / `init_dts25.sh` / the app (JS/HTML/CSS) do **not** need a
rebuild — but still cut a release so the assets carry the change.

## Steps

1. **If binaries affected:** rebuild with the script for each one, as written in the
   "Rebuild + verify" section of `RELEASING.md`. Confirm each ABI report shows **ARM EABI5 soft-float `0x05000200`, `ld-linux.so.3`, GLIBC ≤ 2.35**.
2. **If binaries affected:** verify on a **real TV of that generation**. On webOS 25: install and play a
   DTS MKV, an mp4/ts/m2ts DTS file, a TrueHD MKV, **and a TrueHD `.ts`/`.m2ts`**.
   Commit the new `.so` only after it plays.

   The TrueHD `.ts`/`.m2ts` case can fool you: BD TrueHD carries an AC-3
   compatibility substream on the **same PID**, so if the TrueHD pad is not exposed
   the AC-3 core decodes and it sounds perfectly normal. Confirm a TrueHD track is
   actually offered, or that the decoder negotiates the **side**-pair channel mask
   (`0x0c0f`) not AC-3's **rear** pair (`0x003f`). Do not test this with an
   ffmpeg-muxed TS — no BD PES substream framing, so TrueHD reports 2 channels and
   decodes to nothing.
3. Pick MAJOR.MINOR.PATCH (fix → PATCH, feature → MINOR, breaking → MAJOR; a merged
   branch that had test builds → MINOR, see [`branches.md`](../../rules/branches.md)) and set
   it in `webos25/app/appinfo.json` and `webos25/app/service/package.json`; the tag
   is `webos25-` plus the same number. The workflow refuses a mismatch. Check the docs
   match what ships, per the docs rule in `.claude/rules/releasing.md`: the
   `README.md` tables, `webos25/app/README.md`, `webos25/README.md`, `RELEASING.md`.
4. Ensure everything is committed and on `main`, and that nothing on it still waits for a tester.
5. **Tag to release:**
   ```sh
   git tag webos25-<X.Y.Z>    # e.g. webos25-2.82.1
   git push origin webos25-<X.Y.Z>
   ```
6. Watch the **Release (webOS 25)** Action. When green, confirm the release has
   both assets: `dts_restore_plus-restore-webos25-<X.Y.Z>.tar.gz` and
   `io.github.josippapez.dtsenabler_*_all.ipk`.
7. **Free the disk space.** Containers remove themselves (`--rm`), but the images the
   builds and tests create stay, 13 GB in December 2026. Once the release is green and
   no other build or agent is using them, remove them. The next build recreates what it
   needs.
   ```sh
   for i in demux-armel ts114-armel dts-gst116-build dts-kmod-native earc-fw \
     dts25-dtsdec-build dts25-dtsdec-4.4-build dts25-gst114-armel dts25-gst118-armel dts25-p7-114-armel \
     dts25-fel-armel dts25-fel-test dts25-ddp-test dts25-host-tests-legacy dts25-host-tests-modern; do
     docker image rm "$i" >/dev/null 2>&1 || true
   done
   echo y | docker image prune
   ```
   Also delete firmware downloads and unpacked files made for the release.

## Verify locally without tagging (optional)

Package the `.ipk` locally per the "Package the `.ipk` locally" section of
`RELEASING.md` to sanity-check before tagging.
