#!/usr/bin/env sh
#
# run-tests.sh — host unit test for the webOS 25 dtsdec DRC core.
#
# Covers BOTH decoders: gstdtsdec.c (DTS) and the mlpdec.c patch embedded in
# ../build-truehd.sh (TrueHD). Needs nothing but a C compiler, libc and libm:
# no GStreamer, no libdca, no cross-toolchain, no TV, no network. It:
#
#   1. Extracts the DRC CORE block from ../gstdtsdec.c (everything between the
#      DRC-CORE-BEGIN and DRC-CORE-END markers) into drc-core.inc, so the
#      assertions run against the code that actually ships rather than a copy.
#   2. Builds and runs test-drc.c (warnings are errors).
#   3. Checks structural invariants that unit tests cannot express: the
#      per-sample apply loop stays free of transcendentals, the
#      inert/make-up-gain output loop is still token-for-token what HEAD ships,
#      no silence gate has crept back, and the make-up-gain clamps go through
#      the NaN-safe path.
#   4. DRIFT GUARD: diffs the DTS DRC core against the copy embedded in
#      build-truehd.sh's patch heredoc. The two decoders share this block
#      byte-for-byte; this is the single mechanism that stops them silently
#      diverging, so it FAILS the run rather than living in a comment.
#   5. Extracts the TrueHD HOST BINDING out of the same heredoc and builds two
#      more tests against it (test-mlp-drc.c, test-window.c).
#   6. Checks the patch heredoc is internally well-formed (every @@ hunk header
#      matches the body it heads). `git apply --check` against a pristine
#      ffmpeg n4.4.4 tree is the real gate, but that needs the network and a
#      checkout; this catches the failure mode that actually happens — editing
#      the patch body and forgetting the line counts — with neither.
#
# Usage: sh run-tests.sh          (exit 0 = everything passed)
#        sh run-tests.sh --docker modern|legacy (full host suite in Docker)

set -eu

HERE="$(cd "$(dirname "$0")" && pwd)"
# Docker is optional; the default path below uses the host's own toolchain.
if [ "$#" -ne 0 ]; then
  if [ "$#" -ne 2 ] || [ "$1" != --docker ]; then
    echo "Usage: $0 [--docker modern|legacy]" >&2
    exit 2
  fi
  case "$2" in
    modern) BASE_IMAGE=ubuntu:24.04; LEGACY=no ;;
    legacy) BASE_IMAGE=debian/eol:bullseye-slim; LEGACY=yes ;;
    *) echo "Usage: $0 [--docker modern|legacy]" >&2; exit 2 ;;
  esac

  ROOT="$(cd "$HERE/../../../.." && pwd)"
  IMAGE="dts25-host-tests-$2"
  CTX="$(mktemp -d)"
  trap 'rm -rf "$CTX"' EXIT

  # Use an empty context, like the production build scripts.
  docker build --build-arg BASE_IMAGE="$BASE_IMAGE" \
    -t "$IMAGE" -f - "$CTX" <<'DOCKERFILE_EOF'
ARG BASE_IMAGE
FROM $BASE_IMAGE
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get -o APT::Update::Error-Mode=any update && \
    apt-get install -y --no-install-recommends \
      build-essential git pkg-config ffmpeg libavformat-dev libavcodec-dev libavutil-dev \
      libglib2.0-dev libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev \
      gstreamer1.0-plugins-base gstreamer1.0-plugins-bad linux-libc-dev && \
    rm -rf /var/lib/apt/lists/*
DOCKERFILE_EOF

  # In a git worktree, .git is a file naming the main repository's git directory
  # by its host path: mount that directory at the same path so git works inside.
  set -- -v "$ROOT:/src:ro"
  if [ -f "$ROOT/.git" ]; then
    COMMON="$(cd "$ROOT" && cd "$(git rev-parse --git-common-dir)" && pwd -P)"
    set -- "$@" -v "$COMMON:$COMMON:ro"
  fi
  # Docker's own profile blocks unshare(), which luna-call.h needs. TVs allow it.
  # Apple's container has neither the profile nor the option.
  if docker run --help 2>&1 | grep -q -- --security-opt; then
    set -- "$@" --security-opt seccomp=unconfined
  fi
  docker run --rm -i "$@" -w /src -e LEGACY="$LEGACY" "$IMAGE" \
    bash -euo pipefail -s <<'CONTAINER_EOF'
git config --global --add safe.directory /src
echo "=== Dependency versions ==="
pkg-config --modversion glib-2.0 gstreamer-1.0 libavcodec libavformat
if [ "$LEGACY" = yes ]; then
  pkg-config --exists "gstreamer-1.0 < 1.20"
else
  pkg-config --exists "gstreamer-1.0 >= 1.20"
fi

LOG="$(mktemp)"
trap 'rm -f "$LOG"' EXIT
sh webos25/restore/src/test/run-tests.sh | tee "$LOG"

# dtsddp uses GStreamer < 1.20 and is covered by the legacy environment.
# No other host-test skip is expected.
awk -v legacy="$LEGACY" '
  tolower($1) == "skip" &&
    !(legacy == "no" && $0 == "skip  Linux, GStreamer 1.14-1.18 and FFmpeg development files required") {
      print "Unexpected skipped test: " $0
      failed = 1
    }
  END { exit failed }
' "$LOG"
CONTAINER_EOF
  exit 0
fi

SRC="$HERE/../gstdtsdec.c"
TRUEHD="$HERE/../../build-truehd.sh"
[ -f "$TRUEHD" ] || { echo "ERROR: $TRUEHD not found" >&2; exit 1; }
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

CC="${CC:-cc}"

# Body of the inlined mlpdec patch (everything between the heredoc delimiters).
extract_patch () {
  awk '/^cat > \/tmp\/mlpdec-webos25-loudness\.patch <<.PATCH_EOF.$/{f=1;next}
       /^PATCH_EOF$/{f=0} f' "$TRUEHD"
}

echo "=== 0. extract the DRC core from $SRC ==="
sed -n '/<<<DRC-CORE-BEGIN>>>/,/<<<DRC-CORE-END>>>/p' "$SRC" > "$WORK/drc-core.inc"
if [ ! -s "$WORK/drc-core.inc" ]; then
  echo "ERROR: DRC-CORE markers not found in $SRC" >&2
  exit 1
fi
echo "extracted $(wc -l < "$WORK/drc-core.inc" | tr -d ' ') lines -> drc-core.inc"

echo
echo "=== 1. compile + run the unit test ==="
$CC -std=c99 -O2 -Wall -Wextra -Werror -I"$WORK" \
    -o "$WORK/test-drc" "$HERE/test-drc.c" -lm
"$WORK/test-drc" "$WORK"

echo
echo "=== 2. structural check: no transcendental in the per-sample loop ==="
sed -n '/BEGIN DRC per-sample apply/,/END DRC per-sample apply/p' "$SRC" \
  > "$WORK/apply.txt"
if [ ! -s "$WORK/apply.txt" ]; then
  echo "ERROR: per-sample apply markers not found in $SRC" >&2
  exit 1
fi
if grep -nE '\b(powf?|log10f?|logf?|expf?|sqrtf?)[[:space:]]*\(' "$WORK/apply.txt"; then
  echo "FAIL: transcendental call inside the per-sample loop" >&2
  exit 1
fi
echo "ok   no powf/logf/expf/sqrtf in the per-sample apply loop"
if grep -nE 'gdouble[[:space:]]+(g|step|chan_scale)\b' "$WORK/apply.txt"; then
  echo "FAIL: gain arithmetic promoted to double in the per-sample loop" >&2
  exit 1
fi
echo "ok   the gain ramp stays float (armel soft-float budget)"

echo
echo "=== 3. structural check: the make-up-gain output loop is unchanged ==="
extract_convert () {
  # The whole nested output loop of the drc-off path -- both `for` headers, the
  # comment, the make-up-gain multiply and the S32 scale/clamp/store -- so loop
  # ORDER and nesting are compared, not just the conversion statement.
  # Indentation is stripped because the loop is now nested one level deeper
  # under the `else if (gain_only)` branch; that re-indent is the intended
  # change and must not read as a difference.
  # `q` after the terminator keeps this to the FIRST range: the worktree now
  # has a second `for (n = 0; ...)` in the DRC branch, and without the quit sed
  # would restart the range there and run to EOF.
  # The loop runs over `bs` samples since the FFmpeg backend (DRC blocks can be
  # shorter than 256 at a frame's end); before that it was a literal 256.
  sed -n "/for (n = 0; n < bs; n++) {/,/reorder_map\[c\]\] = (gint32) s;/{p;/reorder_map\[c\]\] = (gint32) s;/q;}" \
    | sed 's/^[[:space:]]*//'
}
if git -C "$HERE" rev-parse --is-inside-work-tree >/dev/null 2>&1; then
  REL="$(git -C "$HERE" ls-files --full-name "$SRC" 2>/dev/null || true)"
  [ -n "$REL" ] || REL="webos25/restore/src/gstdtsdec.c"
  git -C "$HERE" show "HEAD:$REL" | extract_convert > "$WORK/head.txt"
  extract_convert < "$SRC" > "$WORK/now.txt"
  if [ ! -s "$WORK/head.txt" ]; then
    echo "skip  HEAD has no make-up-gain loop to compare against"
  elif diff -u "$WORK/head.txt" "$WORK/now.txt"; then
    echo "ok   drc-off output loop (both for-headers + gain + convert) is"
    echo "     token-identical to HEAD, modulo the one extra indent level"
    echo "     => at gain 0 dB it multiplies by an exact 1.0f, so output is"
    echo "        bit-identical to the shipped build (unit test [8] proves the"
    echo "        multiply itself is lossless)."
  else
    echo "FAIL: the drc-off output loop changed; bit-exactness is not proven" >&2
    exit 1
  fi
else
  echo "skip  not a git work tree"
fi

echo
echo "=== 4. structural check: no silence gate reintroduced ==="
# Amendment F retired the silence gate: it made the worst case WORSE (a hard cut
# from an established high gain froze that gain, so the next cue peaked at
# -0.42 dBFS vs -12.01 dBFS with no gate). Amendment D's boost decay is what
# handles silence now. The unit tests exercise the EXTRACTED core, so a hold
# re-added to the HOST BINDING would slip past them entirely -- hence this grep
# over the whole file, not just the core markers.
if grep -nE 'GATE_DB|gate_holds|drc_gate' "$SRC" >&2; then
  echo "FAIL: a silence gate was reintroduced (amendment F retired it)" >&2
  exit 1
fi
echo "ok   no silence gate in gstdtsdec.c (amendment F holds)"

echo
echo "=== 5. structural check: make-up gain uses the NaN-safe clamp ==="
# The DTS make-up-gain setter used to hand-roll `if (g > MAX) ... else if
# (g < MIN)`, which is exactly the pair that lets a NaN through -- and a NaN
# there makes every output sample (gint32) NaN, i.e. undefined behaviour. It
# now delegates to dts_drc_clampf(). Unit tests cannot see this function (it
# takes a GstDtsDec), so assert it structurally.
sed -n '/^gst_dtsdec_apply_makeup_gain_db (/,/^}/p' "$SRC" > "$WORK/makeup.txt"
if [ ! -s "$WORK/makeup.txt" ]; then
  echo "ERROR: gst_dtsdec_apply_makeup_gain_db not found in $SRC" >&2
  exit 1
fi
if ! grep -q 'dts_drc_clampf' "$WORK/makeup.txt"; then
  echo "FAIL: the make-up-gain setter no longer uses the NaN-safe clamp" >&2
  exit 1
fi
if grep -qE '<[[:space:]]*DTS_MAKEUP_GAIN_DB_MIN' "$WORK/makeup.txt"; then
  echo "FAIL: the NaN-permeable '< MIN' clamp is back in the make-up-gain setter" >&2
  exit 1
fi
echo "ok   gst_dtsdec_apply_makeup_gain_db() clamps via dts_drc_clampf()"

echo
echo "=== 6. DRIFT GUARD: the DTS and TrueHD DRC cores are byte-identical ==="
# The two decoders ship the SAME DSP block. build-truehd.sh carries its copy
# inside a patch heredoc, so nothing but this check couples them: without it,
# a fix to one decoder silently leaves the other wrong (which is precisely how
# this file's own NaN bug would have half-shipped).
sed -n '/<<<DRC-CORE-BEGIN>>>/,/<<<DRC-CORE-END>>>/p' "$SRC" > "$WORK/dts-core.inc"
extract_patch \
  | sed -n 's/^+//p' \
  | sed -n '/<<<DRC-CORE-BEGIN>>>/,/<<<DRC-CORE-END>>>/p' > "$WORK/thd-core.inc"
# Both sides must be non-empty AND non-trivial: an extraction that silently
# matched nothing would otherwise diff clean and read as a pass.
for f in dts-core thd-core; do
  n="$(wc -l < "$WORK/$f.inc" | tr -d ' ')"
  if [ "$n" -lt 100 ]; then
    echo "ERROR: $f.inc extracted only $n lines — markers moved or renamed" >&2
    exit 1
  fi
done
if diff -u "$WORK/dts-core.inc" "$WORK/thd-core.inc"; then
  echo "ok   both cores are $(wc -l < "$WORK/dts-core.inc" | tr -d ' ') lines /" \
       "$(wc -c < "$WORK/dts-core.inc" | tr -d ' ') bytes, byte-for-byte equal"
else
  echo "FAIL: the DTS and TrueHD DRC cores have DRIFTED (diff above)." >&2
  echo "      Re-port the change into build-truehd.sh's patch heredoc." >&2
  exit 1
fi

echo
echo "=== 7. patch heredoc: every @@ hunk header matches its body ==="
# Editing the patch body without fixing the hunk line counts produces a patch
# that `git apply` rejects -- and that failure only surfaces inside the podman
# cross-build, minutes later. Check the arithmetic here instead.
extract_patch > "$WORK/mlp.patch"
if [ ! -s "$WORK/mlp.patch" ]; then
  echo "ERROR: could not extract the mlpdec patch from $TRUEHD" >&2
  exit 1
fi
if ! awk '
  /^@@ / {
    if (h && (o != oc || n != nc)) {
      printf "hunk %s: header says -%d,%d +%d,%d but body has %d/%d\n",
             hdr, os, oc, ns, nc, o, n; bad++
    }
    hdr = $0; h = 1; o = n = 0
    split($2, a, ","); os = -a[1]; oc = a[2]
    split($3, b, ","); ns =  b[1]; nc = b[2]
    next
  }
  h && /^\+/ { n++; next }
  h && /^-/  { o++; next }
  h          { o++; n++ }
  END {
    if (h && (o != oc || n != nc)) {
      printf "hunk %s: header says -%d,%d +%d,%d but body has %d/%d\n",
             hdr, os, oc, ns, nc, o, n; bad++
    }
    if (!h) { print "no @@ hunk headers found in the patch"; bad++ }
    exit bad ? 1 : 0
  }' "$WORK/mlp.patch"; then
  echo "FAIL: patch hunk headers are inconsistent with the patch body" >&2
  exit 1
fi
echo "ok   $(grep -c '^@@ ' "$WORK/mlp.patch") hunk headers agree with the body"

echo
echo "=== 8. TrueHD host binding: extract + unit test ==="
# The DSP core is shared (check 6 proves it); what is NOT shared is the
# interleaved-integer detector, the interleaved apply loop and the legacy
# double-precision make-up-gain reader. Test those against the code that ships,
# extracted from the patch rather than copied.
sed -n 's/^+//p' "$WORK/mlp.patch" \
  | sed -n '/^static double mlp_read_makeup_gain_db(void)$/,/END DRC per-sample apply/p' \
  > "$WORK/mlp-binding.inc"
for sym in mlp_read_makeup_gain_db mlp_makeup_gain_db_to_linear \
           mlp_apply_makeup_gain mlp_drc_sum_squares_ilv mlp_drc_apply; do
  if ! grep -q "$sym" "$WORK/mlp-binding.inc"; then
    echo "ERROR: $sym missing from the extracted binding (extraction broke)" >&2
    exit 1
  fi
done
echo "extracted $(wc -l < "$WORK/mlp-binding.inc" | tr -d ' ') lines -> mlp-binding.inc"

$CC -std=c99 -O2 -Wall -Wextra -Werror -I"$WORK" \
    -DMLP_MAKEUP_GAIN_CONF_PATH="\"$WORK/truehd-gain.conf\"" \
    -o "$WORK/test-mlp-drc" "$HERE/test-mlp-drc.c" -lm
"$WORK/test-mlp-drc"

echo
echo "=== 9. TrueHD detector window vs the DTS reference ==="
$CC -std=c99 -O2 -Wall -Wextra -Werror -I"$WORK" \
    -DMLP_MAKEUP_GAIN_CONF_PATH="\"$WORK/truehd-gain.conf\"" \
    -o "$WORK/test-window" "$HERE/test-window.c" -lm
"$WORK/test-window"

echo
echo "=== 10. DTS passthrough: IEC 61937 bursts vs ffmpeg's spdif muxer ==="
# Both packers: webOS 25 and the webOS 6 copy (core only).
for PT_SRC in "$SRC" "$HERE/../gst116/gstdtsdec116.c"; do
  echo "--- $(basename "$PT_SRC")"
  {
    sed -n '/^#define DTS_SYNC_CORE_BE/,/^#define DTS_MIN_CORE_SIZE/p' "$PT_SRC"
    for f in dts_read_be16 dts_core_size dts_exss_size dts_frame_size dts_iec61937_pack dts_hd_period_ok; do
      awk -v f="$f" 'prev ~ /^static/ && $0 ~ "^" f " \\(" { p = 1; print prev }
                     p { print } p && /^}/ { p = 0 } { prev = $0 }' "$PT_SRC"
    done
  } > "$WORK/iec61937.inc"
  CORE_ONLY=
  grep -q '^dts_hd_period_ok (' "$PT_SRC" || CORE_ONLY=-DIEC61937_CORE_ONLY
  $CC -std=c99 -O2 -Wall -Wextra -Werror -Wno-unused-function -I"$WORK" $CORE_ONLY \
      -o "$WORK/test-iec61937" "$HERE/test-iec61937.c"
  "$WORK/test-iec61937" "$HERE"
done

echo
echo "=== 11. DTS-HD passthrough: detect oversized-frame core fallback ==="
if command -v ffmpeg >/dev/null && pkg-config --exists libavformat 2>/dev/null; then
  ffmpeg -v error -y -i "$HERE/../../testfiles/DTS-HD-MA-5.1.m2ts" -map 0:a:0 \
      -c copy -f dts "$WORK/sample.dts"
  $CC -O2 -Wall -o "$WORK/test-spdif-hd" "$HERE/test-spdif-hd.c" \
      $(pkg-config --cflags --libs libavformat libavcodec libavutil)
  "$WORK/test-spdif-hd" "$WORK/sample.dts"
else
  echo "skip  needs ffmpeg + libavformat dev files"
fi

echo
echo "=== 12. LG eARC mixer state, Pass Through only (Linux only) ==="
if [ "$(uname -s)" = Linux ]; then
  $CC -std=c11 -O2 -Wall -Wextra -Werror \
      -DLGROUTE_RUN="\"$WORK/lgroute\"" \
      -o "$WORK/test-lgroute-control" "$HERE/test-lgroute-control.c"
  "$WORK/test-lgroute-control"
  $CC -std=c11 -O2 -Wall -Wextra -Werror -o "$WORK/test-lgroute-delay" "$HERE/test-lgroute-delay.c"
  "$WORK/test-lgroute-delay"
else
  echo "skip  Linux ALSA UAPI required (run test-lgroute-control.c and test-lgroute-delay.c on Linux)"
fi

echo
echo "=== 13. TrueHD fallback switching (Linux + GStreamer development files) ==="
if [ "$(uname -s)" = Linux ] && pkg-config --exists gstreamer-1.0 2>/dev/null; then
  $CC -std=gnu11 -O2 -Wall -Wextra -Werror \
      -o "$WORK/test-luna-call" "$HERE/test-luna-call.c" $(pkg-config --cflags --libs glib-2.0)
  "$WORK/test-luna-call"
  $CC -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter \
      -DVERSION='"test"' -DPACKAGE='"test"' \
      -DGST_PACKAGE_NAME='"test"' -DGST_PACKAGE_ORIGIN='"test"' \
      -DLGROUTE_RUN="\"$WORK/adecswitch\"" -DMULTICH_MARKER="\"$WORK/adecswitch/multich\"" \
      -o "$WORK/test-adecswitch-fallback" "$HERE/test-adecswitch-fallback.c" \
      "$HERE/../lgroute-control.c" $(pkg-config --cflags --libs gstreamer-1.0)
  G_DEBUG=fatal-warnings "$WORK/test-adecswitch-fallback"
  $CC -std=c11 -O2 -Wall -Wextra -Werror \
      -o "$WORK/test-lgroute" "$HERE/test-lgroute.c" \
      $(pkg-config --cflags --libs gstreamer-1.0)
  G_DEBUG=fatal-warnings "$WORK/test-lgroute"
else
  echo "skip  Linux GStreamer development files required"
fi

echo
echo "=== 13a. TrueHD on LG's own decoder, for Atmos on the TV's speakers (Linux, GStreamer, FFmpeg) ==="
if [ "$(uname -s)" = Linux ] && command -v ffmpeg >/dev/null && pkg-config --exists gstreamer-1.0 2>/dev/null; then
  for RATE in 48000 96000; do
    ffmpeg -v error -y -f lavfi -i "aevalsrc=0.2*sin(440*2*PI*t)|0.2*sin(550*2*PI*t)|0.1*random(0)|0.2*sin(60*2*PI*t)|0.1*random(1)|0.2*sin(660*2*PI*t):c=5.1:s=$RATE:d=1" \
        -c:a truehd -strict -2 -f truehd "$WORK/$RATE.thd" </dev/null
  done
  # FFmpeg packs MAT frames by the stream's timing since 4.4.
  set -- "$WORK/48000.thd" "$WORK/96000.thd"
  if [ "$(ffmpeg -version | sed -n '1s/^ffmpeg version n\{0,1\}\([0-9]*\).*/\1/p')" -ge 5 ]; then
    ffmpeg -v error -y -f truehd -i "$WORK/48000.thd" -c copy -f spdif "$WORK/48000.spdif" </dev/null
    set -- "$@" "$WORK/48000.spdif"
  fi
  for LG_CF in "-O2" "-O1 -g -fsanitize=address,undefined -fno-sanitize=alignment -fno-sanitize-recover=undefined"; do
    # shellcheck disable=SC2086
    $CC -std=gnu11 $LG_CF -Wall -Wextra -Werror -Wno-unused-parameter \
        -DVERSION='"test"' -DPACKAGE='"test"' -DGST_PACKAGE_NAME='"test"' -DGST_PACKAGE_ORIGIN='"test"' \
        -DLGROUTE_RUN="\"$WORK/truehd-lg\"" -DTRUEHD_LG_MARKER="\"$WORK/truehd-lg/truehd-atmos\"" \
        -DLG_AUDIODEC="\"$WORK/truehd-lg/libgstlgaudiodec.so\"" \
        -o "$WORK/test-adecswitch-truehd-lg" "$HERE/test-adecswitch-truehd-lg.c" \
        "$HERE/../lgroute-control.c" $(pkg-config --cflags --libs gstreamer-1.0)
    G_DEBUG=fatal-warnings ASAN_OPTIONS=detect_leaks=0 "$WORK/test-adecswitch-truehd-lg" "$@"
    G_DEBUG=fatal-warnings ASAN_OPTIONS=detect_leaks=0 "$WORK/test-adecswitch-truehd-lg" unknown
    for TV in 643a536fb3a24892c4e0cad547492831c3ae243e:21 dc3c58c746aec9887c87cf74ae71641c53172884:22 \
              427c751d40eb69b641741eefa7eed51689245e97:21 2193f2863f61a63adc3a12f35b1ab97cde1b9546:22 \
              20e4527784998a18b8e23385654600188bafa666:21 e227dd20e371bba26d5997cd68a7ccd0c6a0ecd5:20; do
      G_DEBUG=fatal-warnings ASAN_OPTIONS=detect_leaks=0 "$WORK/test-adecswitch-truehd-lg" \
          tv "$WORK/48000.thd" "${TV%:*}" "${TV#*:}"
    done
  done
else
  echo "skip  Linux, GStreamer and ffmpeg required"
fi

echo
echo "=== 13b. TrueHD MAT carrier caps: the Atmos field per route, the native ES opt-in, track switch, first sync (Linux, GStreamer, FFmpeg) ==="
if [ "$(uname -s)" = Linux ] && pkg-config --exists gstreamer-audio-1.0 gstreamer-base-1.0 libavformat libavcodec libavutil 2>/dev/null; then
  # gstdtsdec.c is included by the test; lgroute.c is linked with its arm step renamed.
  THD_CF="-DVERSION=\"test\" -DPACKAGE=\"test\" -DGST_PACKAGE_NAME=\"test\" -DGST_PACKAGE_ORIGIN=\"test\" -DLGROUTE_RUN=\"$WORK/truehdmat\" -DTRUEHD_NATIVE_ES_MARKER=\"$WORK/truehdmat/truehd-native-es\""
  PKG="$(pkg-config --cflags --libs gstreamer-audio-1.0 gstreamer-base-1.0 libavformat libavcodec libavutil)"
  # shellcheck disable=SC2086
  $CC -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare -Wno-deprecated-declarations \
      $THD_CF -Dlgroute_arm=lgroute_arm_real -c -o "$WORK/lgroute.o" "$HERE/../lgroute.c" \
      $(pkg-config --cflags gstreamer-1.0)
  # shellcheck disable=SC2086
  $CC -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare -Wno-deprecated-declarations \
      $THD_CF -o "$WORK/test-truehdmat-caps" "$HERE/test-truehdmat-caps.c" "$WORK/lgroute.o" \
      "$HERE/../lgroute-control.c" "$HERE/../lgroute-delay.c" $PKG -lm -ldl
  G_DEBUG=fatal-warnings "$WORK/test-truehdmat-caps"
  echo "=== 13c. when dtsdec sends plain DTS: not on webOS 26, and for a receiver without DTS-HD ==="
  # shellcheck disable=SC2086
  $CC -std=gnu11 -O2 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-sign-compare -Wno-deprecated-declarations \
      $THD_CF -o "$WORK/test-dtsdec-plain" "$HERE/test-dtsdec-plain.c" "$WORK/lgroute.o" \
      "$HERE/../lgroute-control.c" "$HERE/../lgroute-delay.c" $PKG -lm -ldl
  "$WORK/test-dtsdec-plain"
else
  echo "skip  Linux, GStreamer and FFmpeg development files required"
fi

echo
echo "=== 14. HDMI EDID hook: find libhdmi-conn-protocol's edidType numbers ==="
$CC -std=c11 -O2 -Wall -Wextra -Werror -o "$WORK/test-edidaudio" "$HERE/test-edidaudio.c"
"$WORK/test-edidaudio"

echo
echo "=== 14a. C1 HDMI EDID hook: add DTS and DTS-HD to a receiver's list ==="
$CC -std=c11 -O2 -Wall -Wextra -Werror -o "$WORK/test-edidhdmi" "$HERE/test-edidhdmi.c"
"$WORK/test-edidhdmi"

echo
echo "=== 14b. eARC DTS:X hook: set the DTS:X bit on a DTS-HD SAD ==="
$CC -std=c11 -O2 -Wall -Wextra -Werror -o "$WORK/test-earcdtsx" "$HERE/test-earcdtsx.c"
"$WORK/test-earcdtsx"

echo
echo "=== 15. dtsdec decides passthrough again on a track switch ==="
$CC -std=c11 -O2 -Wall -Wextra -Werror -o "$WORK/test-dtsdec-track" "$HERE/test-dtsdec-track.c"
"$WORK/test-dtsdec-track"

echo
echo "=== 15b. TrueHD Atmos major sync profile ==="
if pkg-config --exists libavutil 2>/dev/null; then
  $CC -std=c11 -O2 -Wall -Wextra -Werror -o "$WORK/test-truehd-atmos" \
      "$HERE/test-truehd-atmos.c" $(pkg-config --cflags --libs libavutil)
  "$WORK/test-truehd-atmos"
else
  echo "skip TrueHD Atmos test (libavutil development files unavailable)"
fi

echo
echo "=== 16. webOS 6 route: log times, sink wait, no PCM carrier (Linux + GStreamer development files) ==="
# Debian buster's GStreamer 1.14 / GLib 2.58 is the closest to the C1's.
if [ "$(uname -s)" = Linux ] && pkg-config --exists gstreamer-1.0 2>/dev/null; then
  $CC -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter \
      -o "$WORK/test-lgroute-4.4" "$HERE/test-lgroute-4.4.c" \
      $(pkg-config --cflags --libs gstreamer-1.0)
  G_DEBUG=fatal-warnings "$WORK/test-lgroute-4.4"
else
  echo "skip  Linux GStreamer development files required"
fi

echo
echo "=== 17. webOS 6 DTS-HD over E-AC-3: dtsddp (Linux, GStreamer before 1.20, FFmpeg) ==="
# As step 16. compat-4.4.h defines the 1.20 register macros, so a newer GStreamer clashes.
if [ "$(uname -s)" = Linux ] && pkg-config --exists gstreamer-audio-1.0 "gstreamer-1.0 < 1.20" libavformat libavcodec libavutil 2>/dev/null; then
  $CC -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-sign-compare -Wno-unused-function \
      -D_GNU_SOURCE= -include "$HERE/../compat-4.4.h" -DVERSION='"test"' -DPACKAGE='"test"' \
      -DGST_PACKAGE_NAME='"test"' -DGST_PACKAGE_ORIGIN='"test"' \
      -o "$WORK/test-dtsddp" "$HERE/test-dtsddp.c" \
      $(pkg-config --cflags --libs gstreamer-audio-1.0 gstreamer-base-1.0 libavformat libavcodec libavutil) -lm -ldl
  G_DEBUG=fatal-warnings "$WORK/test-dtsddp" "$HERE"
  G_DEBUG=fatal-warnings "$WORK/test-dtsddp" "$HERE" cx
else
  echo "skip  Linux, GStreamer 1.14-1.18 and FFmpeg development files required"
fi

echo
echo "=== 18. Dolby Vision P7 RPU normalize, EL strip and C1 parser size (Linux + GStreamer development files) ==="
$CC -std=c99 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror \
    -o "$WORK/test-dovi-rpu-p81" "$HERE/test-dovi-rpu-p81.c"
"$WORK/test-dovi-rpu-p81" "$HERE/p7-rpu"
# The native reader/writer part needs LG's librpu_m.so on a TV (build-p7-rpu-tests.sh).
if [ "$(uname -s)" = Linux ] && pkg-config --exists gstreamer-1.0 2>/dev/null; then
  cat > "$WORK/mock-librpu.c" <<'MOCKRPU_EOF'
#include <stdlib.h>
int dv_md_parser_mem_query(void *conf) {
  const char *s = getenv("MOCK_RPU_SIZE");
  (void)conf;
  return s ? atoi(s) : 0;
}
int dv_md_parser_init(void *p, void *c) { (void)p; (void)c; return 0; }
int dv_md_parser_process(void *p, int t, void *c, void *d, int s, int f) {
  (void)p; (void)t; (void)c; (void)d; (void)s; (void)f; return 0;
}
void dv_md_parser_destroy(void *p) { (void)p; }
int rpu_writer_init(void **w, void **s, void *f) {
  (void)f; *w = (void *)1; *s = (void *)1; return 0;
}
int rpu_write(void *w, void *s, void **b, int *l) {
  (void)w; (void)s; (void)b; (void)l; return -1;
}
void rpu_writer_cleanup(void *w, void *s) { (void)w; (void)s; }
MOCKRPU_EOF
  $CC -std=c11 -O2 -shared -fPIC -Wall -Wextra -Werror \
      -o "$WORK/libmockrpu.so" "$WORK/mock-librpu.c"
  $CC -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function \
      -DDOVI_LIBRPU_PATH="\"$WORK/libmockrpu.so\"" \
      -o "$WORK/test-p7-rpu-normalize" "$HERE/test-p7-rpu-normalize.c" \
      $(pkg-config --cflags --libs gstreamer-1.0) -ldl
  G_DEBUG=fatal-warnings "$WORK/test-p7-rpu-normalize" --buffer-only
  MOCK_RPU_SIZE=17354416 G_DEBUG=fatal-warnings "$WORK/test-p7-rpu-normalize" --mock-size 8
  MOCK_RPU_SIZE=17082016 G_DEBUG=fatal-warnings "$WORK/test-p7-rpu-normalize" --mock-size 6
  MOCK_RPU_SIZE=1024     G_DEBUG=fatal-warnings "$WORK/test-p7-rpu-normalize" --mock-size 0
  $CC -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function \
      -DDOVI_STRIP_EL -DDOVI_LIBRPU_PATH="\"$WORK/libmockrpu.so\"" \
      -o "$WORK/test-p7-rpu-normalize-el" "$HERE/test-p7-rpu-normalize.c" \
      $(pkg-config --cflags --libs gstreamer-1.0) -ldl
  G_DEBUG=fatal-warnings "$WORK/test-p7-rpu-normalize-el" --buffer-only
  # The same without LG's library.
  $CC -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror \
      -Wno-unused-parameter -Wno-unused-function \
      -DDOVI_OWN_RPU_MARKER="\"$WORK/p7-own-rpu\"" -DDOVI_OWN_RPU_LOG="\"$WORK/p7.log\"" \
      -o "$WORK/test-dovi-rpu-own" "$HERE/test-dovi-rpu-own.c" $(pkg-config --cflags --libs gstreamer-1.0) -ldl
  ASAN_OPTIONS=detect_leaks=0 G_DEBUG=fatal-criticals "$WORK/test-dovi-rpu-own" "$HERE/p7-rpu/rpus.bin"
  # What webOS 5 and 6 make of it.
  $CC -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror \
      -Wno-unused-parameter -Wno-unused-function -Wno-deprecated-declarations -DDOVI_OWN_RPU_LOG="\"$WORK/p7.log\"" \
      -o "$WORK/test-p7-webos5-6" "$HERE/test-p7-webos5-6.c" $(pkg-config --cflags --libs gstreamer-1.0) -ldl
  ASAN_OPTIONS=detect_leaks=0 G_DEBUG=fatal-criticals "$WORK/test-p7-webos5-6" "$HERE/p7-rpu"
  # The parser for the LM21U TVs, with the same conversion.
  $CC -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror \
      -Wno-unused-parameter -Wno-unused-function \
      -DVERSION='"test"' -DPACKAGE='"test"' -DGST_PACKAGE_NAME='"test"' -DGST_PACKAGE_ORIGIN='"test"' \
      -DDOVI_OWN_RPU_MARKER="\"$WORK/p7-lm21u\"" -DDOVI_OWN_RPU_LOG="\"$WORK/p7-lm21u.log\"" \
      -o "$WORK/test-dovip7-lm21u" "$HERE/test-dovip7-lm21u.c" $(pkg-config --cflags --libs gstreamer-1.0) -ldl
  ASAN_OPTIONS=detect_leaks=0 G_DEBUG=fatal-criticals "$WORK/test-dovip7-lm21u" "$HERE/p7-rpu/rpus.bin"
else
  echo "skip  Linux GStreamer development files required"
fi

echo
echo "=== 19. C2 decoders with 5.1 PCM output: dtsdec51 and truehddec51 (Linux, GStreamer, FFmpeg) ==="
if [ "$(uname -s)" = Linux ] && command -v ffmpeg >/dev/null \
    && pkg-config --exists gstreamer-audio-1.0 gstreamer-base-1.0 libavformat libavcodec libavutil 2>/dev/null; then
  sh "$HERE/run-pcm51.sh"
else
  echo "skip  Linux, GStreamer, ffmpeg and FFmpeg development files required"
fi

echo
echo "=== 20. Dolby Vision profile 7 with its full enhancement layer: dovifelparse (Linux, GStreamer with h265parse) ==="
$CC -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror -Wno-unused-parameter \
    -Wno-unused-function -o "$WORK/test-felshvc-area" "$HERE/test-felshvc-area.c" -lm
"$WORK/test-felshvc-area"
$CC -std=gnu11 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Wall -Wextra -Werror -Wno-unused-parameter \
    -Wno-unused-function -o "$WORK/test-felshvc-kept" "$HERE/test-felshvc-kept.c" -lm
"$WORK/test-felshvc-kept" "$HERE/dovifel/film.hevc"
# The clips are pictures of moving boxes with metadata of our own, one with a full and one with a minimal enhancement layer.
if [ "$(uname -s)" = Linux ] && pkg-config --exists gstreamer-app-1.0 2>/dev/null; then
  printf 'old decoder' > "$WORK/vdec-old.bin"
  head -c 9000 /dev/zero > "$WORK/vdec-new.bin"
  printf 'vx_codec WAR' >> "$WORK/vdec-new.bin"
  for FEL_CF in "-O2" "-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined" "-O2 -DDOVIFEL_WEBOS26=1" \
      "-O2 -D_GNU_SOURCE= -include $HERE/../compat-fel-114.h" \
      "-O1 -g -D_GNU_SOURCE= -DP7_CX_FEL -include $HERE/../compat-fel-114.h -include $HERE/../compat-p7-cx.h -fsanitize=address,undefined -fno-sanitize-recover=undefined" \
      "-O2 -DDECODER_NEW=0 -DDOVIFEL_DECODERS=\"$WORK/vdec-old.bin\",\"$WORK/vdec-new.bin\"" \
      "-O2 -DDECODER_NEW=1 -DDOVIFEL_DECODERS=\"$WORK/none\",\"$WORK/vdec-new.bin\""; do
    # shellcheck disable=SC2086
    $CC -std=gnu11 $FEL_CF -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function \
        -DVERSION='"test"' -DPACKAGE='"test"' -DGST_PACKAGE_NAME='"test"' -DGST_PACKAGE_ORIGIN='"test"' \
        -DDOVIFEL_LOG="\"$WORK/fel.log\"" -DDOVIFEL_DECODER_COMMAND="\"$WORK/user_command\"" -DDOVIFEL_MEMORY_POOLS="\"$WORK/pools\"" \
        -o "$WORK/test-dovifel" "$HERE/test-dovifel.c" "$HERE/../felshvc.c" \
        $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-app-1.0) -ldl
    G_DEBUG=fatal-criticals ASAN_OPTIONS=detect_leaks=0 "$WORK/test-dovifel" "$HERE/dovifel/film.hevc" "$HERE/dovifel/mel.hevc"
  done
  # webOS 6: the boot script leaves the number of buffers the TV's decoder adds in a file.
  printf '#include "compat-fel-114.h"\nint main (void) { return SPARE_BUFFERS; }\n' \
    | $CC -std=gnu11 -x c -I"$HERE/.." -DWEBOS6_SPARE_FILE="\"$WORK/spare\"" -o "$WORK/spare-buffers" - $(pkg-config --cflags --libs gstreamer-1.0) -ldl
  for SPARE in "none 2" "2 2" "4 4"; do
    rm -f "$WORK/spare"; [ "${SPARE% *}" = none ] || echo "${SPARE% *}" > "$WORK/spare"
    GOT=0; "$WORK/spare-buffers" || GOT=$?
    [ "$GOT" = "${SPARE#* }" ] || { echo "FAIL  dovifelparse on webOS 6 counts on $GOT spare buffers with ${SPARE% *} in the file"; exit 1; }
  done
  echo "ok    dovifelparse on webOS 6 reads how many buffers the decoder adds"
else
  echo "skip  Linux GStreamer development files required"
fi

echo
echo "=== 21. DTS to Dolby Digital Plus 5.1: dtseac3parse (Linux, GStreamer, FFmpeg) ==="
if [ "$(uname -s)" = Linux ] && command -v ffmpeg >/dev/null \
    && pkg-config --exists gstreamer-1.0 libavcodec libavutil libswresample 2>/dev/null; then
  sh "$HERE/run-dtseac3.sh"
else
  echo "skip  Linux, GStreamer, ffmpeg and FFmpeg development files required"
fi

echo
echo "=== ALL CHECKS PASSED ==="
exit 0
