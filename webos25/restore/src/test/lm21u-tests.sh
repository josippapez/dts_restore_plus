#!/bin/bash
#
# lm21u-tests.sh -- tests of the LM21U dtsdec (src/gst116/gstdtsdeclm21u.c)
# against lmfakesink, the stand-in for LG's sink (gstlmfakesink.c).
#
# Run by build-lm21u.sh under qemu on the ARM plugin, and by run-lm21u-host.sh
# on a host build with AddressSanitizer. Not run by hand: it writes to /run.
#
# Environment:
#   GST_LAUNCH, GST_INSPECT  how to run gst-launch-1.0 and gst-inspect-1.0
#   SEEK                     how to run test-lm21u-seek
#   FFMPEG                   a host ffmpeg with the dca and ac3 decoders, the
#                            dca encoder and the dca_core bitstream filter
#   TESTFILES                the folder with DTS-in-mp4.mp4
#   T                        scratch folder (default /tmp/lm21u)
#   TESTS                    the tests to run (default: all)
#
# A failure prints "FAIL: <test>: <why>" and exits 1.
set -euo pipefail

: "${GST_LAUNCH:?}" "${GST_INSPECT:?}" "${SEEK:?}" "${FFMPEG:?}"
HERE="$(cd "$(dirname "$0")" && pwd)"
T=${T:-/tmp/lm21u}
REF=$T/ref
MP4=${TESTFILES:-/testfiles}/DTS-in-mp4.mp4
STATE=/run/dts25/home/dtsc1
RUN=/run/dtsc1
ALL="t1 t2 t3 t4 t5 t6 t7 t8 t9 t10 t11"
NOW=setup

fail() { echo "FAIL: $NOW: $*"; exit 1; }
# qemu-user sometimes aborts a pipeline with "The futex facility returned an
# unexpected error code", also with none of our plugins in it, and sometimes
# crashes without a word. A crash of the program it runs always leaves "uncaught
# target signal" on stderr. Only those two are retried. A CRITICAL or WARNING on
# stderr is a failure.
GL() { local n r
       for n in 1 2 3 4 5 6; do
         r=0; $GST_LAUNCH -q "$@" 2>"$T/gl.err" || r=$?
         [ $r != 0 ] || break
         if [ $n -lt 6 ]; then
           grep -q "futex facility" "$T/gl.err" && { echo "(qemu futex abort, run again)" >&2; continue; }
           case $GST_LAUNCH in qemu-*)
             [ $r -gt 128 ] && [ ! -s "$T/gl.err" ] && { echo "(qemu itself crashed, status $r, run again)" >&2; continue; };; esac
         fi
         grep -m1 "ERROR: AddressSanitizer" "$T/gl.err" >&2; tail -n 5 "$T/gl.err" >&2; echo "exit status $r" >&2; return 1
       done
       ! grep -qE "CRITICAL|WARNING|ERROR: AddressSanitizer|LeakSanitizer" "$T/gl.err" || { head -n 40 "$T/gl.err" >&2; return 1; }; }
FF() { "$FFMPEG" -nostdin -v error -y "$@"; }
last() { cut -d' ' -f2- $RUN/last-decision 2>/dev/null || true; }
flags() { rm -f $STATE/passthrough $STATE/passthrough-dd $STATE/passthrough-core
          local f; for f in "$@"; do touch "$STATE/$f"; done; }
# play NAME SOURCE...: SOURCE ! dtsdec ! lmfakesink, the bitstream forced on.
play() { local name=$1; shift
         rm -f "$T/$name".* $RUN/last-decision
         DTSDEC_OUTPUT=passthrough GL "$@" ! dtsdec ! lmfakesink location="$T/$name"; }
mp4() { echo "filesrc location=$MP4 ! qtdemux"; }
es() { echo "filesrc location=$1 blocksize=1000 ! audio/x-dts"; }
caps() { grep '^caps ' "$T/$1.log" | tr '\n' '|'; }
peak() { od -An -v -td2 -w2 "$1" | awk '{v=$1<0?-$1:$1; if(v>m)m=v} END{print m+0}'; }
bursts() { od -An -v -tx1 -w2048 "$1" | grep -c "^ 72 f8 1f 4e" || true; }
size() { stat -c%s "$1"; }
# stream GOT REF: GOT is REF, or REF without its last frame. The C1 parser this
# element inherits waits for the four bytes after a core to see whether an
# extension follows, so the last frame of a core-only stream stays in it.
stream() { local n; n=$(size "$1")
           [ "$n" -gt 0 ] && [ $(($(size "$2") - n)) -le 4096 ] && cmp -n "$n" "$1" "$2"; }
# stamps NAME SAMPLES RATE: every buffer of the log is SAMPLES long (or a
# multiple of it) and starts where the one before it ended.
stamps() { grep '^buf ' "$T/$1.log" | sed 's/pts=//; s/dur=//' | awk -v s="$2" -v r="$3" '
  { pts=$3; dur=$4; n=dur*r/1e9/s; k=int(n+0.5)
    if (k < 1 || n-k > 0.001 || k-n > 0.001) { print "buffer " NR ": duration " dur; bad=1; exit }
    if (NR > 1 && (pts-next_pts > 2000 || next_pts-pts > 2000)) { print "buffer " NR ": pts " pts ", expected " next_pts; bad=1; exit }
    next_pts=pts+dur }
  END { exit bad }'; }

mkdir -p "$T" "$REF" $STATE $RUN
rm -f $RUN/sound-output $RUN/last-decision
flags

# --- reference material, made once --------------------------------------------
if [ ! -f "$REF/done" ]; then
  # the track as it is in the file: DTS-HD MA, a core and an extension per frame
  GL filesrc location="$MP4" ! qtdemux name=d d.audio_0 ! filesink location="$REF/hd.dts"
  # its cores only, and what they decode to
  FF -i "$MP4" -map 0:a:0 -c copy -bsf:a dca_core -f dts "$REF/core.dts"
  FF -core_only 1 -i "$REF/core.dts" -f s16le "$REF/core.raw"
  # other tracks, encoded from that PCM: stereo, 5.1 at 44.1 kHz, stereo at 24 kHz
  FF -f s16le -ar 48000 -ac 2 -i "$REF/core.raw" -t 3 -c:a dca -strict -2 -b:a 768k -f dts "$REF/stereo.dts"
  FF -i "$REF/stereo.dts" -f s16le "$REF/stereo.raw"
  FF -f s16le -ar 44100 -ac 6 -i "$REF/core.raw" -c:a dca -strict -2 -b:a 1411k -f dts "$REF/c441.dts"
  FF -f s16le -ar 24000 -ac 2 -i "$REF/core.raw" -t 3 -c:a dca -strict -2 -b:a 384k -f dts "$REF/s24.dts"
  cat "$REF/core.dts" "$REF/c441.dts" > "$REF/mixed.dts"
  # the stereo decode the C1 element makes of the track
  GL filesrc location="$MP4" ! qtdemux ! dtsdec output=decode ! filesink location="$REF/decode.raw"
  [ "$(peak "$REF/decode.raw")" -gt 1000 ] || fail "the reference decode is silent"
  touch "$REF/done"
fi
FRAMES=$(($(size "$REF/decode.raw") / 2048))   # 512 samples a frame

t1() { # the element loads and offers both forms
  $GST_INSPECT dtsdec > "$T/inspect.txt" 2>/dev/null || fail "gst-inspect could not load the plugin"
  grep -q "audio/x-dts" "$T/inspect.txt" || fail "sink caps"
  grep -q "audio/x-raw(mode:passthrough)" "$T/inspect.txt" || fail "no bitstream caps on the source pad"
  grep -E "Version|Rank|Description" "$T/inspect.txt"
}

t2() { # DTS-HD MA goes out whole, one frame a buffer, in LG's form
  flags
  play t2 $(mp4) || fail "pipeline"
  [ "$(caps t2)" = "caps 0 DTS rate=48000 channels=1 format=S8 bitstream=1|" ] || fail "caps: $(caps t2)"
  cmp "$T/t2.0.DTS" "$REF/hd.dts" || fail "the sink did not get the stream byte for byte"
  n=$(grep -c '^buf ' "$T/t2.log"); [ "$n" = "$FRAMES" ] || fail "$n buffers for $FRAMES frames"
  [ "$(grep '^buf ' "$T/t2.log" | grep -vc 'head=7ffe8001')" = 0 ] || fail "a buffer does not start with a DTS frame"
  stamps t2 512 48000 || fail "timestamps"
  case $(last) in "dts-native forced, accepted by the sink") ;; *) fail "decision: $(last)";; esac
  echo "$n frames, $(size "$T/t2.0.DTS") bytes, identical to the stream: $(last)"
}

t3() { # a core-only stream, and the core-only switch on DTS-HD
  flags
  play t3a $(es "$REF/core.dts") || fail "pipeline"
  stream "$T/t3a.0.DTS" "$REF/core.dts" || fail "core stream differs"
  flags passthrough-core
  play t3b $(mp4) || fail "pipeline"
  cmp "$T/t3b.0.DTS" "$REF/core.dts" || fail "the core-only switch did not send the cores alone"
  case $(last) in "dts-native forced, core only, accepted by the sink") ;; *) fail "decision: $(last)";; esac
  echo "core stream identical; core-only switch: $(size "$T/t3b.0.DTS") of $(size "$REF/hd.dts") bytes"
}

# ac3 NAME: what a host FFmpeg makes of the Dolby Digital the sink got.
ac3() { "$FFMPEG" -nostdin -i "$T/$1.0.AC3" 2>&1 | grep "Audio:" || true; }

t4() { # Dolby Digital 5.1: FFmpeg decodes it back with every channel in place
  flags passthrough-dd
  play t4 $(mp4) || fail "pipeline"
  [ "$(caps t4)" = "caps 0 AC3 rate=48000 channels=1 format=S8 bitstream=1|" ] || fail "caps: $(caps t4)"
  [ "$(grep '^buf ' "$T/t4.log" | grep -vc 'head=0b77')" = 0 ] || fail "a buffer does not start with an AC-3 frame"
  want=$((FRAMES * 512 / 1536 * 2560))          # 640 kb/s: 2560 bytes for 1536 samples
  [ "$(size "$T/t4.0.AC3")" = "$want" ] || fail "$(size "$T/t4.0.AC3") bytes, expected $want"
  stamps t4 1536 48000 || fail "timestamps"
  a=$(ac3 t4); echo "$a"
  case $a in *"ac3, 48000 Hz, 5.1(side),"*"640 kb/s"*) ;; *) fail "not 5.1 at 640 kb/s";; esac
  FF -i "$T/t4.0.AC3" -f s16le "$T/t4.raw"
  python3 "$HERE/lm21u-channels.py" "$REF/core.raw" "$T/t4.raw" 6 || fail "channels"
  case $(last) in "dolby-digital forced, 5.1(side) 48000 Hz at 640 kb/s, accepted by the sink") ;; *) fail "decision: $(last)";; esac
  echo "$(last)"
}

t5() { # stereo stays stereo, 44.1 kHz stays 44.1 kHz, and 24 kHz is decoded
  flags passthrough-dd
  play t5a $(es "$REF/stereo.dts") || fail "pipeline"
  a=$(ac3 t5a); echo "$a"
  case $a in *"ac3, 48000 Hz, stereo,"*"320 kb/s"*) ;; *) fail "stereo track is not stereo at 320 kb/s";; esac
  FF -i "$T/t5a.0.AC3" -f s16le "$T/t5a.raw"
  python3 "$HERE/lm21u-channels.py" "$REF/stereo.raw" "$T/t5a.raw" 2 || fail "stereo channels"
  play t5b $(es "$REF/c441.dts") || fail "pipeline"
  [ "$(caps t5b)" = "caps 0 AC3 rate=44100 channels=1 format=S8 bitstream=1|" ] || fail "caps: $(caps t5b)"
  a=$(ac3 t5b); echo "$a"
  case $a in *"ac3, 44100 Hz, 5.1(side),"*"640 kb/s"*) ;; *) fail "44.1 kHz track";; esac
  play t5c $(es "$REF/s24.dts") || fail "pipeline"
  [ "$(caps t5c)" = "caps 0 PCM rate=24000 channels=2 format=S16LE bitstream=0|" ] || fail "caps: $(caps t5c)"
  case $(last) in "decode Dolby Digital cannot carry this track") ;; *) fail "decision: $(last)";; esac
  [ "$(peak "$T/t5c.0.PCM")" -gt 1000 ] || fail "24 kHz decode is silent"
  flags
  play t5d $(es "$REF/c441.dts") || fail "pipeline"
  [ "$(caps t5d)" = "caps 0 DTS rate=44100 channels=1 format=S8 bitstream=1|" ] || fail "caps: $(caps t5d)"
  stream "$T/t5d.0.DTS" "$REF/c441.dts" || fail "44.1 kHz stream differs"
  play t5e $(es "$REF/s24.dts") || fail "pipeline"
  case $(last) in "decode not a DTS core at 32, 44.1 or 48 kHz") ;; *) fail "decision: $(last)";; esac
  [ "$(caps t5e)" = "caps 0 PCM rate=24000 channels=2 format=S16LE bitstream=0|" ] || fail "caps: $(caps t5e)"
  echo "24 kHz: $(last)"
}

t6() { # each way back to the stereo decode
  local m codec lost
  for m in "" passthrough-dd; do
    flags $m
    codec=DTS; [ -z "$m" ] || codec=AC3
    # downstream cannot take the bitstream caps at all
    rm -f $RUN/last-decision
    DTSDEC_OUTPUT=passthrough GL $(mp4) ! dtsdec ! "audio/x-raw,format=S16LE" ! filesink location="$T/t6a.raw" || fail "pipeline"
    cmp "$T/t6a.raw" "$REF/decode.raw" || fail "refused caps: not the stereo decode"
    case $(last) in "decode DTS caps refused"|"decode Dolby Digital caps refused") ;; *) fail "decision: $(last)";; esac
    echo "caps refused -> $(last)"
    # the sink fails the caps when they arrive, as one does whose DSP will not open
    rm -f "$T"/t6b.* $RUN/last-decision
    DTSDEC_OUTPUT=passthrough GL $(mp4) ! dtsdec ! lmfakesink location="$T/t6b" refuse=$codec || fail "pipeline"
    grep -q '^refused' "$T/t6b.log" || fail "the sink was never asked"
    [ "$(caps t6b)" = "caps 0 PCM rate=48000 channels=2 format=S16LE bitstream=0|" ] || fail "caps: $(caps t6b)"
    case $(last) in "decode the sink refused the bitstream caps") ;; *) fail "decision: $(last)";; esac
    lost=$(( ($(size "$REF/decode.raw") - $(size "$T/t6b.0.PCM")) / 2048 ))
    [ "$lost" -ge 1 ] && [ "$lost" -le 3 ] || fail "$lost frames lost"
    [ "$(peak "$T/t6b.0.PCM")" -gt 1000 ] || fail "silent"
    [ "$(bursts "$T/t6b.0.PCM")" = 0 ] || fail "an IEC 61937 burst went out"
    echo "sink refused -> $(last), $lost frames lost"
  done
  # the stream changes to something the caps on the pad do not cover
  flags
  play t6c $(es "$REF/mixed.dts") || fail "pipeline"
  [ "$(caps t6c)" = "caps 0 DTS rate=48000 channels=1 format=S8 bitstream=1|caps 1 PCM rate=44100 channels=2 format=S16LE bitstream=0|" ] || fail "caps: $(caps t6c)"
  cmp "$T/t6c.0.DTS" "$REF/core.dts" || fail "first part differs"
  [ "$(peak "$T/t6c.1.PCM")" -gt 1000 ] || fail "second part silent"
  case $(last) in "decode stream changed mid-play, decoding instead") ;; *) fail "decision: $(last)";; esac
  echo "new rate mid-play -> $(last)"
}

t7() { # the C1 element's IEC 61937 bursts never leave this one
  flags passthrough
  rm -f $RUN/last-decision
  GL $(mp4) ! dtsdec output=passthrough ! "audio/x-raw,format=S16LE,rate=48000,channels=2" ! filesink location="$T/t7.raw" || fail "pipeline"
  [ "$(bursts "$T/t7.raw")" = 0 ] || fail "$(bursts "$T/t7.raw") IEC 61937 bursts in the PCM"
  cmp "$T/t7.raw" "$REF/decode.raw" || fail "not the stereo decode"
  echo "PCM-only downstream, bitstream forced: the stereo decode, no bursts"
}

t8() { # auto mode follows the flags and the live watcher
  local d W
  decide() { rm -f "$T"/t8.* $RUN/last-decision
    GL $(mp4) ! dtsdec ! lmfakesink location="$T/t8" >&2 || { echo "pipeline failed"; return; }
    last; }
  flags
  d=$(decide); echo "no opt-in      -> $d"; [ "$d" = "decode passthrough not enabled" ] || fail "$d"
  flags passthrough
  d=$(decide); echo "no watcher     -> $d"; [ "$d" = "decode no sound-output watcher" ] || fail "$d"
  sleep 600 & W=$!
  echo "$W external_arc passThrough" > $RUN/sound-output
  d=$(decide); echo "ARC+PT         -> $d"; [ "$d" = "dts-native external_arc, passThrough, accepted by the sink" ] || fail "$d"
  flags passthrough passthrough-dd
  d=$(decide); echo "ARC+PT, DD     -> $d"; [ "$d" = "dolby-digital external_arc, passThrough, 5.1(side) 48000 Hz at 640 kb/s, accepted by the sink" ] || fail "$d"
  flags passthrough-dd
  d=$(decide); echo "DD flag alone  -> $d"; [ "$d" = "decode passthrough not enabled" ] || fail "$d"
  flags passthrough
  echo "$W tv_speaker passThrough" > $RUN/sound-output
  d=$(decide); echo "tv speakers    -> $d"; [ "$d" = "decode sound output is tv_speaker" ] || fail "$d"
  [ "$(caps t8)" = "caps 0 PCM rate=48000 channels=2 format=S16LE bitstream=0|" ] || fail "caps: $(caps t8)"
  echo "$W external_arc auto" > $RUN/sound-output
  d=$(decide); echo "ARC+Auto       -> $d"; [ "$d" = "decode Digital Sound Output is auto" ] || fail "$d"
  echo "$W external_arc passThrough" > $RUN/sound-output; kill $W; wait $W 2>/dev/null || true
  d=$(decide); echo "dead watcher   -> $d"; [ "$d" = "decode watcher not running" ] || fail "$d"
  rm -f $RUN/sound-output
}

t9() { # the receiver goes away mid-play: stereo PCM within about a second
  local m W P i d
  for m in "" passthrough-dd; do
    flags passthrough $m
    sleep 600 & W=$!
    echo "$W external_arc passThrough" > $RUN/sound-output
    rm -f "$T"/t9.* $RUN/last-decision
    $GST_LAUNCH -q $(mp4) ! identity sleep-time=30000 ! dtsdec ! lmfakesink location="$T/t9" >/dev/null 2>&1 & P=$!
    i=0; until grep -q "accepted by the sink" $RUN/last-decision 2>/dev/null; do
      i=$((i + 1)); [ $i -lt 600 ] || { kill $P $W 2>/dev/null; fail "no bitstream decision"; }; sleep 0.1; done
    echo "$W tv_speaker passThrough" > $RUN/sound-output
    sleep 2.5; d=$(last)
    wait $P || { kill $W 2>/dev/null; fail "pipeline"; }
    kill $W; wait $W 2>/dev/null || true
    [ "$d" = "decode sound output is tv_speaker" ] || fail "2.5 s after the switch: $d"
    case $(caps t9) in "caps 0 "*" bitstream=1|caps 1 PCM rate=48000 channels=2 format=S16LE bitstream=0|") ;; *) fail "caps: $(caps t9)";; esac
    [ "$(peak "$T/t9.1.PCM")" -gt 1000 ] || fail "PCM after the switch is silent"
    [ "$(bursts "$T/t9.1.PCM")" = 0 ] || fail "an IEC 61937 burst went out"
    echo "${m:-dts-native}: 2.5 s after switching to TV speakers -> $d, $(size "$T/t9.1.PCM") bytes of PCM follow"
  done
  rm -f $RUN/sound-output
}

t10() { # a seek: the bitstream goes on from the new position
  local m
  for m in "" passthrough-dd; do
    flags $m
    rm -f "$T"/t10.* $RUN/last-decision
    DTSDEC_OUTPUT=passthrough $SEEK "$(mp4) ! identity sleep-time=10000 ! dtsdec ! lmfakesink location=$T/t10" 800 2500 2>"$T/seek.err" \
      || { tail -n 5 "$T/seek.err"; fail "seek run"; }
    ! grep -qE "CRITICAL|WARNING|ERROR: AddressSanitizer|LeakSanitizer" "$T/seek.err" || { head -n 40 "$T/seek.err"; fail "seek run"; }
    grep -q '^flush' "$T/t10.log" || fail "no flush reached the sink"
    [ "$(grep -c '^caps ' "$T/t10.log")" = 1 ] || fail "caps: $(caps t10)"
    awk -v dd="${m:+1}" '
      /^flush/ { flushed=1; before=bufs; next }
      /^segment/ { if (flushed) { sub("start=", "", $2); start=$2 } next }
      /^buf/ { bufs++; sub("pts=", "", $3); sub("dur=", "", $4)
               if (substr($6, 1, 9) != (dd ? "head=0b77" : "head=7ffe")) { print "bad frame start " $6; bad=1 }
               if (flushed && !first) { first=$3 }
               end=$3+$4 }
      END { if (!flushed || !before) { print "nothing before the seek"; exit 1 }
            d=first-start; lim=dd ? 33000000 : 11000000   # one frame: the one the position is in
            if (d < -lim || d > lim) { print "first buffer " first " after a seek to " start; exit 1 }
            if (end < 3600000000) { print "stopped at " end; exit 1 }
            printf "%d buffers before the seek, first after it %.1f ms from the new position, played to %.2f s\n", before, d/1e6, end/1e9
            exit bad }' "$T/t10.log" || fail "after the seek"
  done
}

t11() { # found by rank, as a player finds it, and through upstream's playbin
  flags
  rm -f "$T"/t11a.* $RUN/last-decision
  DTSDEC_OUTPUT=passthrough GL filesrc location="$MP4" ! decodebin ! lmfakesink location="$T/t11a" || fail "decodebin pipeline"
  [ "$(caps t11a)" = "caps 0 DTS rate=48000 channels=1 format=S8 bitstream=1|" ] || fail "decodebin caps: $(caps t11a)"
  cmp "$T/t11a.0.DTS" "$REF/hd.dts" || fail "decodebin: not the stream"
  echo "decodebin: $(last)"
  # playbin with native-audio, the flag LG's player sets: no converter before the sink
  rm -f "$T"/t11b.* $RUN/last-decision
  DTSDEC_OUTPUT=passthrough $GST_LAUNCH -q playbin uri="file://$MP4" flags=0x22 \
    audio-sink="lmfakesink location=$T/t11b" >"$T/t11b.out" 2>&1 || { tail -n 5 "$T/t11b.out"; fail "playbin pipeline"; }
  [ "$(caps t11b)" = "caps 0 DTS rate=48000 channels=1 format=S8 bitstream=1|" ] || fail "playbin caps: $(caps t11b)"
  cmp "$T/t11b.0.DTS" "$REF/hd.dts" || fail "playbin: not the stream"
  echo "playbin, native-audio: $(last)"
}

for NOW in ${TESTS:-$ALL}; do
  echo "--- $NOW"
  $NOW
done
flags
echo "LM21U TESTS PASSED: ${TESTS:-$ALL}"
