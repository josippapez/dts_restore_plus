"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var {service, C, sh, write, exe, fixture, run, ok} = require("./helpers");

/* Issue #78: a 75UR91006LA (HE_DTV_W23M_AFADATAA, board M23_DVB) on 23.25.55 reports
 * the same three stock plugin hashes as the C2/G2 23.25.55 set. It was refused as an
 * unknown 1.18 hardware ID, then relabelled native-dts-gated. It must reach the
 * C2 profile's two-step "Try anyway" and never be marked verified. */
var UR91 = {hw: "HE_DTV_W23M_AFADATAA", pid: "75UR91006LA", board: "M23_DVB",
  fw: "23.25.55", webos: "9.2.2", gst: "1.18.5"};
var SET = C.sets.filter(function (t) { return /23\.25\.55/.test(t.label); })[0];

var probe = service.DETECT_PROBE;
var block = probe.slice(probe.indexOf("# --- PROFILE SELECTION ---"), probe.indexOf('echo "PROFILE=$PROFILE"'));
function select(v) {
  var r = sh(["set -u", "GST_VERSION=" + v.gst, 'GST_MM=$(printf "%s" "$GST_VERSION" | cut -d. -f1-2)',
    "HARDWARE_ID=" + v.hw, "PRODUCT_ID=" + v.pid, "BOARD_TYPE=" + v.board,
    "WEBOS_RELEASE=" + v.webos, "WEBOS_MANUFACTURING_VERSION=" + v.fw, "LOADER=ld-linux.so.3", "FLOAT_ABI=soft",
    "HAS_DTS_AUDIODEC=yes", "DCA_RANK=0"].join("\n") + "\n" + block + '\nprintf "%s" "$PROFILE"');
  assert.equal(r.status, 0, r.stderr);
  var kv = {};
  r.stdout.split("\n").forEach(function (l) { var i = l.indexOf("="); if (i > 0) kv[l.slice(0, i)] = l.slice(i + 1); });
  return {profile: r.stdout.trim().split("\n").pop().trim(), gateFail: kv.C2_GATE_FAIL};
}
function with_(o) { return Object.assign({}, UR91, o); }

test("the UR91 identity reaches the C2 profile, and only through the exact gates", function () {
  assert.ok(SET, "the 23.25.55 set exists");
  assert.equal(select(UR91).profile, C.C2);
  // A firmware number nobody reported yet is fine, the hashes decide (#139).
  assert.equal(select(with_({fw: "23.99.99"})).profile, C.C2);
  // Each gate still bites: no firmware, wrong webOS or GStreamer, or another model on this board.
  assert.equal(select(with_({fw: "unknown"})).profile, "webos22-o22-c2-diagnostic");
  assert.equal(select(with_({webos: "10.2.1"})).profile, "webos22-o22-c2-diagnostic");
  assert.equal(select(with_({gst: "1.18.2"})).profile, "webos22-o22-c2-diagnostic");
  var other = select(with_({pid: "55QNED80T6LA"}));
  assert.equal(other.profile, "webos22-o22-c2-diagnostic");
  assert.match(other.gateFail, /model\(55QNED80T6LA\)/);
  // The new hardware ID does not extend the profile to a sibling hardware ID.
  assert.notEqual(select(with_({hw: "HE_DTV_W23H_AFADATAA"})).profile, C.C2);
});

test("a UR91 with the C2 23.25.55 hashes is Try anyway, never verified", function () {
  var cv = service.compatVerdict(C.C2, {C2_HASH_TOOL: "1", C2_GSTCOOL_SHA256: "a".repeat(64),
    C2_LIBAV_SHA256: SET.libav, C2_ISOMP4_SHA256: SET.iso, C2_MATROSKA_SHA256: SET.mkv});
  assert.equal(cv.verdict, "unverified");
  assert.equal(cv.canForce, true);
  var bad = service.compatVerdict(C.C2, {C2_HASH_TOOL: "1", C2_GSTCOOL_SHA256: "a".repeat(64),
    C2_LIBAV_SHA256: SET.libav, C2_ISOMP4_SHA256: SET.iso, C2_MATROSKA_SHA256: "b".repeat(64)});
  assert.equal(bad.canForce, false, "a different plugin build stays refused");
  assert.equal(bad.verdict, "refused");
});

test("the boot/enable shell identity check accepts the UR91 and nothing else new", function () {
  function enable(id, mkv) {
    var f = fixture();
    exe(f.command("nyx-cmd"), 'case "$*" in *hardware_id) echo ' + id.hw + ';; *product_id) echo ' + id.pid + ';; *board_type) echo ' + id.board + ';; *webos_manufacturing_version) echo ' + id.fw + ';; *webos_release) echo ' + id.webos + ';; esac');
    exe(f.command("sha256sum"), 'case "$1" in *libgstlibav.so) h="' + SET.libav + '";; *libgstisomp4.so) h="' + SET.iso + '";; *libgstmatroska.so) h="' + (mkv || SET.mkv) + '";; *gstcool.conf) h="' + "a".repeat(64) + '";; *) exec /usr/bin/shasum -a 256 "$1";; esac; echo "$h  $1"');
    exe(f.command("gst-inspect-1.0"), '[ "$1" = --version ] && { echo "GStreamer ' + id.gst + '"; exit 0; }; if [ -n "${GST_REGISTRY_1_0:-}" ] && [ "$#" -eq 0 ]; then printf registry > "$GST_REGISTRY_1_0" || exit 1; fi; exit 0');
    return run(f, service.c2Enable(true, f.overrides()));
  }
  var good = enable(UR91);
  ok(good, "UR91 enable");
  assert.match(good.stdout, /^OK$/m, good.stdout);
  var newFirmware = enable(with_({fw: "23.99.99"}));
  assert.match(newFirmware.stdout, /^OK$/m, newFirmware.stdout);
  var otherFiles = enable(with_({fw: "23.99.99"}), "b".repeat(64));
  assert.match(otherFiles.stdout, /REFUSED=/, "a new firmware with other LG files");
  assert.doesNotMatch(otherFiles.stdout, /^OK$/m);
  var noFirmware = enable(with_({fw: ""}));
  assert.match(noFirmware.stdout, /REFUSED=/);
  var wrongModel = enable(with_({pid: "55QNED80T6LA"}));
  assert.match(wrongModel.stdout, /REFUSED=/);
  assert.doesNotMatch(wrongModel.stdout, /^OK$/m);
});
