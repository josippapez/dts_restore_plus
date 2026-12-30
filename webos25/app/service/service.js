/* =====================================================================
 * DTS Enabler (universal) - privileged backend JS service
 * ---------------------------------------------------------------------
 * One app, every rooted LG generation. This service:
 *   1. DETECTS the TV at runtime (arch / float-ABI / GStreamer / how LG
 *      disabled DTS) and derives a machine profile.
 *   2. BRANCHES on that profile to apply the correct DTS-restore
 *      mechanism.
 *
 * It holds NO elevation of its own. Every privileged action is executed
 * as root by shelling the command out to the Homebrew Channel (HBC) exec
 * service:
 *
 *     luna://org.webosbrew.hbchannel.service/exec  { "command": "<sh>" }
 *
 * which returns { stdout, stderr, returnValue }.
 *
 * SUPPORTED PROFILES (see MULTI-MODEL.md / EPIC.md):
 *
 *   webos25-armel-gst124  (LG C5 etc.)  -- VERIFIED mechanism (DTS + TrueHD).
 *       "decoder-inject": stage TWO payloads --
 *         DTS:    patched libgstdtsdec.so (FFmpeg dca linked in statically,
 *                 S32LE output) to installed/dts25 in the app's folder.
 *         TrueHD: our libgstlibav.so (avdec_truehd/avdec_mlp) + minimal ffmpeg
 *                 libs to installed/truehd.
 *       Then apply THREE bind-mounted overrides + regenerate the registry:
 *         (1) bind our libgstlibav over LG's TrueHD-less one;
 *         (2) add TRUEHD+MLP to the umediaserver codec capability config
 *             (edit the TV's live /etc file with awk -- ship no LG config);
 *         (3) add avdec_truehd/mlp=310 to gstcool.conf [sw_decoder] (the SW-rank
 *             lever that makes LG autoplug the SW decoder, not its HW path);
 *             and adecswitch=320 to [rank] with adecswitch=0 in [sw_decoder],
 *             which keeps adecswitch out of LG's static players (web apps);
 *         (4) regenerate the media GStreamer registry (dtsdec + avdec_truehd,
 *             LD_LIBRARY_PATH=truehd/libs) and bind it over
 *             /mnt/flash/data/gst_1_0_registry.arm.bin.
 *       All four are bind-mounts, so nothing of ours is on disk outside the app's
 *       folder. A bind whose target is busy (a live mapping such
 *       as WebAppMgr holding the .so) is detached lazily rather than left
 *       applied. Both codecs proven on a real LG C5.
 *       Mirrors webos25/install.sh + webos25/init_dts25.sh exactly.
 *
 *   cx-armv7-gst114       (OLED CX class) -- UNVERIFIED (no CX hardware).
 *       "demuxer-override": bind-mount rebuilt LG demuxer/libav .so's over
 *       /usr/lib/gstreamer-1.0/, refresh the registry, and bump
 *       avdec_dca 0->290 (+ [downmix]) in gstcool.conf. Mirrors the
 *       repo-root install.sh / init_dts.sh.
 *
 *   webos6-armel-gst116   (OLED C1 class, GStreamer 1.16) -- UNVERIFIED by this
 *       project. Same demuxer-override mechanism and payload as CX. Upstream
 *       dts_restore 2.0, whose four plugins payload/cx is made from,
 *       was field-reported working on a C1 running 1.16.2 (issue #3). Adds a
 *       GStreamer 1.16 dtsdec (payload/c1) ranked above avdec_dca, with an
 *       optical/ARC passthrough opt-in a contributor verified on one C1.
 *
 *   unknown / unknown-*   -- REFUSE. We never apply an ABI-mismatched
 *       mechanism (applying CX 1.14 libs on a 1.24 TV would break MKV/MP4
 *       playback -- see MULTI-MODEL.md sec 3.1).
 *
 * SECURITY MODEL
 *   - Everything handed to exec runs as ROOT.
 *   - This app takes NO caller-controlled shell input: there are no
 *     free-form parameters on any method. Every path, filename, rank and
 *     downmix coefficient below is a hardcoded constant validated at
 *     author time. Nothing user-, network-, or client-supplied is ever
 *     interpolated into a command string, so the injection surface is
 *     empty by construction.
 *   - The detected profile is the ONLY value that steers behaviour, and
 *     it is matched against a fixed allowlist (PROFILE_* constants) before
 *     any mechanism runs; an unrecognised profile is refused, never
 *     interpolated.
 *   - Generated init scripts are written via `base64 -d` heredocs so no
 *     content survives the write as shell syntax.
 *   - ONE method takes a caller-settable value: `enable {force: true}`, the
 *     explicit opt-in for a TV that is not in the verified-fingerprint table.
 *     It is validated as `payload.force === true` (the literal boolean only --
 *     no truthy strings, no numbers) and is NEVER interpolated into a command
 *     string. It selects between two author-constant script texts, `FORCE=1`
 *     and `FORCE=0`, and is honoured only when the read-only probe already
 *     reported COMPAT_CANFORCE=1 with the loader gate passing. So the statement
 *     above still holds literally: no caller-supplied value reaches the shell.
 *
 * COMPATIBILITY GATE (webOS 25)
 *   Our .so are bind-mounted over LG's system-wide -- the overrides propagate
 *   into every app jail (27 jail-side binds per library, measured on a C5) --
 *   so "probably compatible" is not good enough. Enable and the boot hook both
 *   refuse unless:
 *     (1) the GStreamer major.minor still matches the build (ABI guard, never
 *         overridable);
 *     (2) the md5s of the three stock plugins we shadow are in init_dts25.sh's
 *         verified-sets table -- or the user opted in and they have not changed
 *         since (stock.fp). A change UNDER an existing install is "drift" and is
 *         refused unconditionally: FORCE cannot override it, because uninstall
 *         clears the baseline and puts the TV back in the unverified flow, which
 *         already has a consented opt-in;
 *     (3) every payload object's dynamic dependencies resolve on THIS TV. The
 *         check asserts OUR deps resolve, NOT that our sonames match LG's:
 *         stock libav on the verified C5 is ffmpeg 5.x while ours is 4.4, so
 *         soname equality would refuse a TV where the payload demonstrably
 *         works;
 *     (4) after binding, the regenerated registry still carries dtsdec,
 *         avdec_truehd, qtdemux, tsdemux and matroskademux -- otherwise the
 *         binds are dropped and the registry is not committed.
 *   Every refusal path binds nothing, exits 0, AND repairs the media registry if
 *   one of ours is still live (it is `cp -f`'d, not bind-mounted, so it survives
 *   any unmount and would keep our dtsdec registered by absolute path). The gate
 *   is authored once, in W25_COMPAT_SH, and spliced into the probe, Enable,
 *   Disable and the boot script alike.
 * ===================================================================== */

/* The code lives in lib/, one module per section of what used to be this one file.
 * Each methods-*.js registers its Luna methods when it is required; the other modules
 * are the helpers they share. */

"use strict";

/* webOS 4 (a C9) runs Node 0.12, which has neither of these. Node 4's Buffer.from is Uint8Array's. */
if (!Buffer.from || Buffer.from === Uint8Array.from) Buffer.from = function (v, encoding) { return new Buffer(v, encoding); };
if (!Object.assign) {
  Object.assign = function (to) {
    for (var i = 1; i < arguments.length; i++) for (var k in arguments[i]) to[k] = arguments[i][k];
    return to;
  };
}

require("./lib/methods-core");
require("./lib/methods-clips");
require("./lib/methods-switches");
require("./lib/methods-gain");
require("./lib/methods-report");
require("./lib/methods-update");
