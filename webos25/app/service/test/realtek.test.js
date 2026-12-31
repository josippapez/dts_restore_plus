"use strict";
/* A Realtek webOS 5 TV (sound card Mars, #129): DTS passthrough with LG's gains held at 0 dB. The app's
 * steps and the boot script run against a temporary root, with a small amixer that keeps LG's gains. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var {service, sh, INSTALLED} = require("./helpers");
var {C1, CX, call, c1App} = require("./c1-tv");
var {aaudio} = require("./renderer-tv");
var V = require("../../js/view.js");

var U = "8388608", LG_IN = "5938679", LG_ARC = "11849223"; // measured on a 55NANO916NA
var MARS = " 0 [Mars           ]: Mars - Mars\n                      Mars 1\n";
var FLAG = INSTALLED + "/dtsc1/passthrough";

function realtek(t, cards) {
  var tv = c1App(t, CX), exe = function (name, body) { tv.write("bin/" + name, "#!/bin/sh\n" + body + "\n", 0o755); };
  tv.gst116 = tv.cx + "/gst116";
  tv.write(tv.app + "/cx-dts/libgstdtsdec.so", "dtsdec-114");
  tv.write("etc/gst/gstcool.conf", "[sw_decoder]\navdec_dca=0\n");
  tv.write("proc/asound/cards", cards || MARS);
  tv.write("proc/self/stat", "999999 (sh) S\n");
  tv.gains = function (in0, in1, arc) {
    // A sound card's gain is never empty, and a file being written is for a moment.
    if (in0 !== undefined) [["in0", in0], ["in1", in1], ["arc", arc]].forEach(function (gain) {
      tv.write("mixer/new", gain[1]);
      fs.renameSync(tv.path("mixer/new"), tv.path("mixer/" + gain[0]));
    });
    return [tv.read("mixer/in0"), tv.read("mixer/in1"), tv.read("mixer/arc")].join(" ");
  };
  tv.gains(U, U, U);
  // The layout both dumps in #129 show. `stuck`: a write is refused, as with numid there.
  exe("amixer", [
    'd="' + tv.r + '/mixer"; while [ "${1#-}" != "$1" ]; do [ "$1" != -c ] || shift; shift; done',
    'in0=$(cat "$d/in0") in1=$(cat "$d/in1") arc=$(cat "$d/arc") U=' + U,
    'case "$1 $2" in',
    '  "cget iface=MIXER,name=\'Gain Input\'") n=64 k=24; v="0,$in0,1,$in1,255,$U,255,$U,0,$U,1,$U,2,$U,3,$U,4,$U,5,$U,6,$U,7,$U" ;;',
    '  "cget iface=MIXER,name=\'Gain Output\'") n=65 k=9; v="$U,$U,$U,$U,$U,$arc,$U,$U,$U" ;;',
    '  "cset iface=MIXER,name=\'Gain Input\'"|"cset iface=MIXER,name=\'Gain Output\'") [ ! -f "$d/stuck" ] || exit 1; echo "$2 $3" >> "$d/writes"',
    '    case "$3" in 1,0,*) f=in0 v=${3##*,} ;; 1,1,*) f=in1 v=${3##*,} ;; 32,*,0) f=arc v=${3#*,} v=${v%,0} ;; *) exit 1 ;; esac; printf %s "$v" > "$d/$f"; exit 0 ;;',
    '  *) exit 1 ;;',
    'esac',
    '[ ! -f "$d/layout" ] || v=${v#*,}',
    'echo "numid=$n,iface=MIXER,name=x"; echo "  ; type=INTEGER,access=rw------,values=$k,min=0,max=2147483647,step=1"; echo "  : values=$v"'
  ].join("\n"));
  exe("usleep", "exec sleep 0.02");
  exe("luna-send", 'echo \'{"settings":{"soundOutput":"external_arc","soundOutputDigital":"passThrough"}}\'; exec sleep 2');
  tv.press = function (on) { return tv.steps(service.c1PassthroughSteps(on, true)); };
  tv.on = function () { tv.steps(service.cxEnable(false)); assert.match(tv.press(true), /^OK$/m); };
  // A film: dtsdec's process and its decision line.
  tv.film = function (pid, text) { tv.write("proc/" + pid + "/maps", ""); tv.decide(text || "passthrough external_arc, passThrough #" + pid + ".1"); };
  tv.decide = function (line) { tv.write("run/dtsc1/last-decision", "1700000000 " + line + "\n"); };
  tv.close = function (pid) { fs.rmSync(tv.path("proc/" + pid), {recursive: true}); };
  tv.until = function (what, ok) {
    for (var i = 0; i < 200 && !ok(); i++) sh("sleep 0.05");
    assert.ok(ok(), what + "\ngains " + tv.gains() + "\ngains-ok " + tv.read("run/dtsc1/gains-ok") + "\n" + tv.read("tmp/dtsenabler.log"));
  };
  tv.open = function () { return tv.read("run/dtsc1/gains-ok"); };
  return tv;
}

test("only a Realtek TV whose sound card has both gains, and where the decoder loads, is offered passthrough", async function (t) {
  assert.equal((await realtek(t).status()).passthroughAvailable, true);
  assert.equal((await realtek(t, " 0 [LXAUDIO        ]: lxaudio - LXAUDIO\n").status()).passthroughAvailable, false, "a CX");
  var layout = realtek(t);
  layout.write("mixer/layout", "");
  assert.equal((await layout.status()).passthroughAvailable, false, "gains with another layout");
  var cannotLoad = realtek(t);
  cannotLoad.write("bin/gst-inspect-1.0", "#!/bin/sh\nexit 1\n", 0o755);
  assert.equal((await cannotLoad.status()).passthroughAvailable, false, "a decoder that doesn't load");
});

test("Turn on alone stages no passthrough decoder, and a CX refuses the switch before it changes anything", function (t) {
  var tv = realtek(t);
  tv.steps(service.cxEnable(false));
  assert.equal(tv.has(tv.gst116), false);
  assert.doesNotMatch(tv.read("tmp/gstcool.conf"), /^dtsdec=/m);
  var cx = realtek(t, " 0 [LXAUDIO        ]: lxaudio - LXAUDIO\n");
  cx.steps(service.cxEnable(false));
  assert.match(cx.press(true), /^ERROR=Sending DTS to a receiver is not available on this TV\.$/m);
  assert.equal(cx.has(FLAG) || cx.has(cx.gst116), false);
  // A marker the SSH installer or a C1 left behind changes nothing there either.
  cx.write(FLAG, "");
  cx.steps(service.cxEnable(false));
  assert.equal(cx.has(cx.gst116) || cx.has("run/dtsc1/watcher.pid"), false);
});

test("the switch needs DTS on, survives Turn on again, and off takes all of it out", async function (t) {
  var tv = realtek(t);
  assert.match(tv.press(true), /^ERROR=Turn on DTS first\.$/m);
  assert.equal(tv.has(FLAG), false);
  tv.on();
  function staged() { return [tv.read(tv.gst116 + "/libgstdtsdec.so"), tv.has(tv.gst116 + "/gains"), tv.has(FLAG), /^dtsdec=300$/m.test(tv.read("tmp/gstcool.conf")), /gst116\/libgstdtsdec\.so/.test(tv.read("lg/registry.bin"))]; }
  assert.deepEqual(staged(), ["dtsdec-114", true, true, true, true]);
  tv.steps(service.cxEnable(false));
  assert.deepEqual(staged(), ["dtsdec-114", true, true, true, true], "after an app update");
  assert.equal((await tv.status()).passthroughRequested, true);
  assert.match(tv.press(false), /^OK$/m);
  assert.equal(tv.has(FLAG) || tv.has(tv.gst116) || tv.has("run/dtsc1/watcher.pid") || tv.has("run/dtsc1/sound-output"), false);
  // A registry that names a deleted decoder would leave DTS films without sound.
  assert.doesNotMatch(tv.read("lg/registry.bin"), /gst116/);
});

test("while DTS goes to the receiver, the Dolby Digital Plus converter stays out of LG's registry", function (t) {
  var tv = realtek(t);
  tv.write(tv.app + "/cx-eac3/libgstdtseac3.so", "dtseac3");
  function listed() { var r = tv.read("lg/registry.bin"); return [/gst116\/libgstdtsdec\.so/.test(r), /eac3\/libgstdtseac3\.so/.test(r)]; }
  tv.steps(service.cxEnable(false));
  assert.match(tv.steps(service.cxEac3Steps(true)), /^EAC3_REG=1\nOK$/m);
  assert.deepEqual(listed(), [false, true]);
  // A parser goes before every decoder, so with both listed no DTS would reach dtsdec.
  assert.match(tv.press(true), /^OK$/m);
  assert.deepEqual(listed(), [true, false]);
  tv.steps(service.cxEnable(false));
  assert.deepEqual(listed(), [true, false], "after an app update");
  assert.match(tv.press(false), /^OK$/m);
  assert.deepEqual(listed(), [false, true], "the choice comes back");
});

test("LG's gains go to 0 dB for a film, the bitstream may go out only then, and they come back after it", function (t) {
  var tv = realtek(t);
  tv.on();
  tv.gains(LG_IN, U, LG_ARC);
  sh("sleep 0.5");
  assert.equal(tv.gains(), [LG_IN, U, LG_ARC].join(" "), "touched while nothing plays");
  tv.film(4242);
  tv.until("no go-ahead", function () { return tv.open() === "999999 4242.1\n"; });
  assert.equal(tv.gains(), [U, U, U].join(" "));
  // LG sets them again mid-film, on the other decoder input this time (seen after Netflix).
  tv.gains(U, "6000000", "11000000");
  tv.until("not put back to 0 dB mid-film", function () { return tv.gains() === [U, U, U].join(" "); });
  assert.equal(tv.open(), "999999 4242.1\n", "one correction must not end the passthrough");
  tv.close(4242);
  tv.until("LG's gains did not come back", function () { return tv.gains() === [LG_IN, "6000000", "11000000"].join(" "); });
  assert.equal(tv.open(), "");
  assert.match(tv.read("tmp/dtsenabler.log"), /LG gains 5938679 8388608 11849223 -> 0 dB/);
});

test("the go-ahead of one film never opens the next one, and while LG keeps setting its gains there is none", function (t) {
  var tv = realtek(t);
  tv.on();
  tv.film(4242);
  tv.until("no go-ahead", function () { return tv.open() === "999999 4242.1\n"; });
  // The next film in the same process, with LG setting its gains over and over.
  tv.write("bin/usleep", "#!/bin/sh\nprintf " + LG_IN + " > '" + tv.path("mixer/in0") + "'\nexec sleep 0.02\n", 0o755);
  tv.decide("passthrough external_arc, passThrough #4242.2");
  tv.until("the old go-ahead stayed", function () { return tv.open() === ""; });
  sh("sleep 1");
  assert.equal(tv.open(), "");
  tv.write("bin/usleep", "#!/bin/sh\nexec sleep 0.02\n", 0o755);
  tv.until("no go-ahead for the next film", function () { return tv.open() === "999999 4242.2\n"; });
});

test("no go-ahead when a gain can't be set, and it is withdrawn when that starts mid-film", function (t) {
  var tv = realtek(t);
  tv.on();
  tv.gains(LG_IN, U, LG_ARC);
  tv.write("mixer/stuck", "");
  tv.film(4242);
  tv.until("not reported", function () { return /WARN: LG gains stay at 5938679 8388608 11849223, so DTS is decoded/.test(tv.read("tmp/dtsenabler.log")); });
  assert.equal(tv.open(), "");
  fs.rmSync(tv.path("mixer/stuck"));
  tv.until("no go-ahead", function () { return tv.open() !== ""; });
  tv.write("mixer/stuck", "");
  tv.gains(LG_IN, U, U);
  tv.until("not withdrawn", function () { return tv.open() === ""; });
});

test("gains with a layout the boot script doesn't know are left alone, and DTS is decoded", function (t) {
  var tv = realtek(t);
  tv.on();
  tv.write("mixer/layout", ""); // a firmware update after the switch was turned on
  tv.gains(LG_IN, U, LG_ARC);
  tv.film(4242);
  tv.until("not reported", function () { return /WARN: LG gains stay at/.test(tv.read("tmp/dtsenabler.log")); });
  assert.equal(tv.open(), "");
  assert.equal(tv.has("mixer/writes"), false);
  assert.equal(tv.gains(), [LG_IN, U, LG_ARC].join(" "));
});

test("when dtsdec turns to decoding, or LG set the next film's gains, only LG's own values are left", function (t) {
  var tv = realtek(t);
  tv.on();
  tv.gains(LG_IN, U, LG_ARC);
  tv.film(4242);
  tv.until("no go-ahead", function () { return tv.open() !== ""; });
  tv.decide("decode sound output is tv_speaker #4242.1");
  tv.until("LG's gains did not come back", function () { return tv.gains() === [LG_IN, U, LG_ARC].join(" "); });
  assert.equal(tv.open(), "");
  tv.film(4243);
  tv.until("no go-ahead", function () { return tv.open() !== ""; });
  // The film closes and LG sets another gain for the next source before the watcher looks.
  tv.write("bin/usleep", "#!/bin/sh\n[ ! -d '" + tv.path("proc/4243") + "' ] || { rm -r '" + tv.path("proc/4243") + "'; printf 7000000 > '" + tv.path("mixer/in0") + "'; }\nexec sleep 0.02\n", 0o755);
  tv.until("ARC did not come back", function () { return tv.gains().split(" ")[2] === LG_ARC; });
  assert.equal(tv.gains(), ["7000000", U, LG_ARC].join(" "), "LG's newer gain was overwritten");
});

// A tester's USB film after a restart: dtsdec loaded in the player, last-decision empty, LG's gains on (#129).
test("a player with dtsdec loaded that leaves no word gets 0 dB too, on ARC only and until it closes", function (t) {
  var tv = realtek(t), lg = [LG_IN, U, LG_ARC].join(" "), unity = [U, U, U].join(" ");
  var player = function (pid, maps) { tv.write("proc/" + pid + "/maps", maps); tv.write("player", String(pid)); };
  tv.write("bin/pidof", "#!/bin/sh\n[ \"$1\" = starfish-media-pipeline ] && cat '" + tv.path("player") + "' 2>/dev/null\n", 0o755);
  tv.on();
  tv.gains(LG_IN, U, LG_ARC);
  player(4242, "/usr/lib/gstreamer-1.0/libgstmatroska.so\n");
  sh("sleep 1");
  assert.equal(tv.gains(), lg, "a film without DTS");
  player(4242, "/x/gst116/libgstdtsdec.so\n");
  tv.until("not held", function () { return tv.gains() === unity; });
  tv.gains(LG_IN, U, LG_ARC);
  tv.until("not put back to 0 dB mid-film", function () { return tv.gains() === unity; });
  tv.close(4242);
  tv.until("LG's gains did not come back", function () { return tv.gains() === lg; });
  // dtsdec's own word wins: this one decodes.
  tv.decide("decode passthrough not enabled #4243.1");
  player(4243, "/x/gst116/libgstdtsdec.so\n");
  sh("sleep 1");
  assert.equal(tv.gains(), lg, "a decoding player");
  // The sound goes to the TV speakers mid-film.
  player(4244, "/x/gst116/libgstdtsdec.so\n");
  tv.until("not held", function () { return tv.gains() === unity; });
  tv.write("run/dtsc1/sound-output", "999999 tv_speaker passThrough\n");
  tv.until("held on the TV speakers", function () { return tv.gains() === lg; });
});

test("Turn off mid-film puts LG's gains back", function (t) {
  var tv = realtek(t);
  tv.on();
  tv.gains(LG_IN, U, LG_ARC);
  tv.film(4242);
  tv.until("no go-ahead", function () { return tv.open() !== ""; });
  tv.steps(service.cxDisable());
  tv.until("LG's gains did not come back", function () { return tv.gains() === [LG_IN, U, LG_ARC].join(" "); });
});

test("a C1's boot script holds no gains", function (t) {
  var tv = c1App(t, C1);
  tv.write("bin/amixer", "#!/bin/sh\necho x >> '" + tv.path("amixer.ran") + "'\n", 0o755);
  tv.write("proc/asound/cards", MARS);
  tv.write("proc/self/stat", "999999 (sh) S\n");
  tv.steps(service.cxEnable(true));
  assert.match(tv.steps(service.c1PassthroughSteps(true)), /^OK$/m);
  tv.write("proc/4242/maps", "");
  tv.write("run/dtsc1/last-decision", "1700000000 passthrough external_arc, passThrough\n");
  sh("sleep 1");
  assert.equal(tv.has("amixer.ran") || tv.has("run/dtsc1/gains-ok"), false);
});

// A C1's noise guard, for LG's PCM renderer. These TVs have none, and the gains are held instead.
test("a Realtek TV runs no guard for LG's PCM renderer", function (t) {
  var tv = realtek(t), ren = aaudio(tv.r);
  t.after(ren.done);
  tv.on();
  tv.film(4242);
  tv.until("no go-ahead", function () { return tv.open() === "999999 4242.1\n"; });
  assert.equal(ren.cmd(), "");
  assert.deepEqual(ren.printed(), []);
});

test("setPassthrough on a Realtek TV counts only an ARC receiver", async function () {
  var arc = await call(CX, "PT_OUT=external_arc passThrough\nOK\n", "setPassthrough", {enabled: true});
  assert.equal(arc.receiver, true, arc.errorText);
  var optical = await call(CX, "PT_OUT=external_optical passThrough\nOK\n", "setPassthrough", {enabled: true});
  assert.equal(optical.receiver, false);
  assert.match(optical.summary, /an ARC or eARC receiver/);
  assert.equal((await call(CX, "ERROR=Turn on DTS first.\n", "setPassthrough", {enabled: true})).errorText, "Turn on DTS first.");
});

test("the Sound screen offers DTS on a Realtek TV and nothing new on a CX", function () {
  var cx = Object.assign({}, require("./fixtures/cx.json"), {hookInstalled: true});
  assert.ok(V.receiver(cx).tiles[1].disabled);
  assert.equal(V.choiceOf(Object.assign({}, cx, {passthroughRequested: true})), "off", "a stray marker on a CX");
  var tv = Object.assign({}, cx, {passthroughAvailable: true}), r = V.receiver(tv);
  assert.equal(r.tiles[1].disabled, false);
  assert.deepEqual([true, false].map(function (v) { return V.testedRows(Object.assign({}, tv, {verified: v}))[1].state; }), ["ok", "warn"]);
  assert.equal(r.tiles[2].disabled, true, "no DTS-HD");
  assert.deepEqual(V.planChoice(tv, "dts").steps, [{method: "setPassthrough", params: {enabled: true}}]);
  assert.equal(V.receiver(Object.assign({}, tv, {active: false})).tiles[1].disabled, true, "DTS off");
  var on = Object.assign({}, tv, {passthroughRequested: true, passthroughOutput: "external_optical passThrough"});
  assert.equal(V.choiceOf(on), "dts");
  assert.deepEqual(V.planChoice(on, "off").steps, [{method: "setPassthrough", params: {enabled: false}}]);
  assert.deepEqual(V.receiver(on).checks[0], {label: "Sound output", value: "Optical. This needs HDMI ARC or eARC", ok: false});
  var arc = V.receiver(Object.assign({}, on, {passthroughOutput: "external_arc passThrough", passthroughToReceiver: true}));
  assert.equal(arc.checks[0].value, "Receiver on HDMI ARC or eARC");
  assert.equal(arc.now.text, "DTS goes to the receiver.");
});
