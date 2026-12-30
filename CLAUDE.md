# CLAUDE.md — project guidance for `dts_restore_plus`

Fork of [`lgstreamer/dts_restore`](https://github.com/lgstreamer/dts_restore). The CX
(webOS 3–6) tool is carried over from upstream; the active work is under `webos25/`: webOS 25
and 26, plus the C1/G1 (webOS 6), CX (webOS 5) and C2-family profiles in the same app.

## Layout

- `webos25/restore/` — the CLI: prebuilt binaries (`out/` and every `*-out/` folder) +
  `install.sh`/`uninstall.sh` + `build*.sh`. One-command
  install on the TV: `sh install.sh`.
- `webos25/app/` — the "DTS Enabler" Homebrew app. Its `payload/**/*.so` are **git-ignored** and vendored from
  `webos25/restore/**` at packaging time.
- `webos25/kmod/`: self-adapting eARC/HDMI passthrough kernel module (GPL-2.0-only,
  experimental). Its 5.4, 6.12, 4.4 and 4.4-cx builds are vendored in
  `webos25/restore/kmod-out/` and ship in the app with `earc-route-load.sh`. The 4.4 build and
  `restore/4.4-out/` are the webOS 6 DTS-HD opt-in, run by testers on C1s, not on the C5. The
  4.4-cx build has run on one CX. See its README.
- `gst/` — upstream CX binaries without their debug info. Only `libgstmatroska.so` is changed, by
  `webos25/restore/patch-cx-mkv-gaps.py`, and that one is never stripped.

## Non-negotiable rules

1. **Prebuilt binaries are vendored + on-device-verified.** The committed files in
   `webos25/restore/out` and every `webos25/restore/*-out` folder are the source of truth. If you change
   a binary-affecting file (any of the C sources in `webos25/restore/src/`, the `dts_support`
   patch or pins in `build-demux.sh`, any `build*.sh`, or the module sources and build
   scripts in `webos25/kmod/`; full list in `RELEASING.md`), you MUST rebuild, **verify on a real
   TV of the generation it runs on**, and re-commit the binary in the same change. See
   [`.claude/rules/releasing.md`](.claude/rules/releasing.md) and [`RELEASING.md`](RELEASING.md).
2. **Release by tagging.** After any change to be shipped, cut a release:
   `git tag webos25-<X.Y.Z> && git push origin webos25-<X.Y.Z>` → the **Release (webOS 25)**
   Action packages the CLI tarball + builds the `.ipk` and publishes. Agents: use the
   `release-webos25` skill. Don't let the release drift behind the committed binaries.
   `main` is always ready to release: a change that a tester has to prove waits on its own branch
   and goes out as a test build. See [`.claude/rules/branches.md`](.claude/rules/branches.md) and
   the `test-build` skill.
3. **Keep the app mechanism in sync with `install.sh`.** `webos25/app/service/` (`service.js` and `lib/`)
   mirrors `webos25/restore/install.sh` + `init_dts25.sh`. Change both together.
4. **Homebrew Channel exec bridge:** its `/exec` returns `stdoutString`/`stderrString`
   (not `stdout`/`stderr`). Read the `*String` fields. Run decode/inspect with
   `GST_REGISTRY_FORK=no` so the plugin-scanner fork doesn't hold the exec pipe open.

## On-device testing

The C5 (root SSH) checks decoding, the app and the boot script. Sound at a receiver needs the
C2 or a tester, and the C1 and CX binaries need a tester with that TV: see the `tv-testing`
skill. Prefer the CLI `install.sh` path for ground-truth; the app delegates the same shell to
the exec bridge.
