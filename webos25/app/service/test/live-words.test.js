"use strict";
/* The Live view's words, against what testers' reports hold (31 December 2026 and earlier). */
var test = require("node:test");
var assert = require("node:assert");
var w = require("../lib/live-words");

var NOW = Date.UTC(2026, 11, 31, 20, 0, 0);
var ARC = { output: "external_arc", mode: "passThrough" };
// The newest line is one second old.
function log() { return w.stamp([].slice.call(arguments).join("\n") + "\n", NOW - 1000); }
function route() { return w.readRoute(log.apply(null, arguments), NOW); }
function sound(o) {
  return w.sound(Object.assign({ word: null, on: true, driver: "", settings: ARC, input: null, route: route("") }, o,
    typeof o.word === "string" ? { word: w.parseWord(o.word) } : {}));
}
function film(o) {
  return w.view(Object.assign({ word: w.parseWord("2,1,0,0,1"), earcOn: true, driver: "", settings: ARC, input: null, receiver: null, film: null, logBusy: false,
    video: { on: true, from: "film", width: 3840, height: 2160, rate: 24, range: "HDR10" }, fel: { profile: 0, both: null }, lines: [], logs: true, tv: "" }, o), NOW);
}
function value(v, name) { return (v.sound.concat(v.picture).filter(function (r) { return r[0] === name; })[0] || [])[1]; }

test("LG's output word: read from amixer's answer, or not at all", function () {
  var amixer = "numid=80,iface=MIXER,name='Sndout EARC Outputtype'\n  ; type=INTEGER,access=rw------,values=5,min=0,max=192000,step=0\n  : values=2,1,8,0,0\n";
  assert.deepStrictEqual(w.parseWord(amixer), { set: 2, codec: 1, channels: 8, rate: 0, mixed: false });
  assert.strictEqual(w.wordText(w.parseWord("2,11,0,0,1")), "2,11,0,0,1");
  ["", "1", "2,1", "amixer: Cannot find the given element from control hw:0", "2,1,8,0,0,9"].forEach(function (t) { assert.strictEqual(w.parseWord(t), null, t); });
});

// Every word in the reports we have, and what leaves the TV when nothing else is known.
test("the output word in words", function () {
  [
    ["2,1,0,0,0", "PCM stereo"], ["2,1,0,0,1", "PCM stereo"], ["2,1,2,0,1", "PCM stereo"],
    ["2,1,6,0,0", "PCM, 6 channels"], ["2,1,6,0,1", "PCM, 6 channels"], ["2,1,8,0,0", "PCM, 8 channels"],
    ["2,2,0,0,0", "Dolby Digital, untouched"], ["2,2,0,0,1", "Dolby Digital, made by the TV"],
    ["2,4,0,0,0", "DTS, untouched"], ["2,4,0,0,1", "Not DTS itself: LG mixes the sound. As what is unknown"],
    ["2,5,0,0,0", "Dolby Digital Plus, untouched"], ["2,5,0,0,1", "Dolby Digital Plus, made by the TV"],
    ["2,6,0,0,0", "Dolby TrueHD, untouched"],
    ["2,7,0,0,0", "Dolby MAT, untouched"], ["2,7,0,0,1", "Dolby MAT, made by the TV (it can carry Dolby Atmos)"],
    ["2,8,0,0,0", "DTS-HD, untouched"], ["2,10,0,0,0", "DTS-HD Master Audio, untouched"], ["2,11,0,0,0", "DTS:X, untouched"],
    ["2,10,0,0,1", "Not DTS-HD Master Audio itself: LG mixes the sound. As what is unknown"],
    ["2,12,0,0,0", "Unknown"], ["1,2,0,0,0", "Unknown"], ["", "Unknown"]
  ].forEach(function (c) { assert.strictEqual(sound({ word: c[0] }).leaves, c[1], c[0]); });
});

test("LG's sndout file: the [ARC] codec, as the file has it and as the report prints it", function () {
  assert.strictEqual(w.parseDriver("[SPK]\nOutputCodec=PCM\n\n[ARC]\nOpen=1\nArcMode=BYPASS\nOutputCodec=Pass-Through\nOutputChannel=2\n\n[EARC]\nEArcOnOff=On\n"), "Pass-Through");
  assert.strictEqual(w.parseDriver("[ARC] Open=1 Connect=1 ArcOnOff=0 ArcMode=NONE OutputCodec=MAT OutputChannel=0"), "MAT");
  assert.strictEqual(w.parseDriver("[ARC]\nOutputCodec=http://x\n"), "");
  assert.strictEqual(w.parseDriver(""), "");
});

test("a C5 with the lossless route: LG calls it 8-channel PCM, our log says what it is", function () {
  var hd = route("20:55:41.892 armed on ADEC1", "20:55:41.900 dts: HD, whole 2128-byte frames", "20:55:41.908 configured converter 0426012d of this renderer",
    "20:55:41.921 eARC unmixed, carrier passes; LG output: ArcMode=NONE OutputCodec=Pass-Through OutputChannel=0 Mute=0 Underflow=2513153",
    "20:55:42.125 described ADEC1 to LG as 8-channel PCM: accepted");
  var x = { word: "2,1,8,0,0", driver: "Pass-Through", input: { codec: "pcm", atmos: false } };
  assert.deepStrictEqual(sound(Object.assign({ route: hd }, x)), { track: "DTS-HD or DTS:X", what: "Goes to the receiver untouched",
    leaves: "DTS-HD or DTS:X, untouched", tone: "ok" });
  // TrueHD logs nothing of its own on the way through the module (a G5 with a Samsung bar).
  var thd = route("20:56:33.498 armed on ADEC1, sink has audio/x-raw", "20:56:34.041 eARC unmixed, carrier passes; LG output: OutputCodec=Pass-Through");
  assert.strictEqual(sound(Object.assign({ route: thd }, x)).leaves, "Dolby TrueHD, untouched");
  var atmos = route("13:30:34.244 truehd: native ES, opted in", "13:30:34.568 armed on ADEC0", "13:30:34.569 truehd: MAT carrier caps with Atmos",
    "13:30:34.616 eARC unmixed, carrier passes; LG output: OutputCodec=Pass-Through", "13:30:36.186 flush, converter 0423000b present");
  assert.strictEqual(sound(Object.assign({ route: atmos }, x)).track, "Dolby TrueHD with Dolby Atmos");
  // LG's driver mixes after all: not called untouched.
  var not = sound({ word: "2,1,8,0,0", driver: "PCM", route: thd });
  assert.deepStrictEqual([not.what, not.tone], ["Not clear yet", "warn"]);
  assert.match(not.leaves, /LG's sound driver says PCM$/);
  // The track ended, and LG plays the next one itself.
  var over = route("20:56:33.498 armed on ADEC1", "20:56:34.041 eARC unmixed, carrier passes", "20:56:40.978 disarmed");
  assert.strictEqual(over.way, "");
  assert.strictEqual(sound({ word: "2,5,0,0,0", input: { codec: "eac3", atmos: true }, route: over }).track, "Dolby Digital Plus with Dolby Atmos");
});

test("a G1 with a TrueHD film: LG's word says Dolby Digital Plus, our route log says what it carries", function () {
  var stats = "ddp: 10029 groups, 0 core-only and 0 bad frames; 10018 ES buffers (10018 swapped, 0 zeroed, 0 dropped, 1 with a repeated PTS), 30044 PCM; 11 queued, 0 skipped by LG, 0 lost";
  var r = route("19:04:48.330 ddp: armed on ADEC1, mode 2", "19:04:48.335 ddp: eARC output 2,7,0,0,0 (caps)", "19:11:28.082 " + stats);
  assert.deepStrictEqual(sound({ word: "2,5,0,0,0", driver: "Pass-Through", route: r }), { track: "DTS-HD or Dolby TrueHD",
    what: "Goes to the receiver untouched", leaves: "DTS-HD or Dolby TrueHD, untouched", tone: "ok" });
  // The log starts over at 64 KB, so a long film leaves only these lines. An old one is from an earlier film.
  assert.strictEqual(route("19:11:28.082 " + stats).way, "sent");
  assert.strictEqual(w.readRoute(w.stamp("19:11:28.082 " + stats, NOW - 60000), NOW).way, "");
  assert.strictEqual(route("19:04:48.330 ddp: armed on ADEC1, mode 2", "19:11:28.082 " + stats, "19:11:30.000 ddp: stopped after 32 groups (0 core-only)").way, "");
  // The same word without our route is a real Dolby Digital Plus track.
  assert.strictEqual(sound({ word: "2,5,0,0,0", driver: "Pass-Through" }).track, "Dolby Digital Plus");
  assert.strictEqual(sound({ word: "2,5,0,0,1", driver: "DDP" }).leaves, "Dolby Digital Plus, made by the TV");
});

test("a CS that decodes TrueHD while LG's word still says TrueHD (#61)", function () {
  var r = w.readRoute(w.stamp("2026-12-31 08:56:18 truehddec51: LG's eARC output: 2,6,0,0,0\n2026-12-31 08:56:25 truehddec51: 6 channels at 48000 Hz, stereo\n", NOW), NOW);
  assert.deepStrictEqual(sound({ word: "2,6,0,0,0", driver: "PCM", route: r }), { track: "Dolby TrueHD", what: "The TV decodes it", leaves: "PCM stereo", tone: "" });
  assert.strictEqual(sound({ word: "2,6,0,0,0", route: r }).leaves, "Unknown", "without the driver's word nothing is guessed");
  var six = w.readRoute(w.stamp("2026-12-31 08:56:25 dtsdec51: 6 channels at 48000 Hz, 5.1 to the receiver\n", NOW), NOW);
  assert.strictEqual(sound({ word: "2,1,6,0,0", route: six }).leaves, "PCM, 6 channels");
});

test("DTS that the TV decodes, and plain DTS", function () {
  var dec = route("20:55:41.805 dts: decoding, only TrueHD goes to the receiver", "20:55:41.807 pcm: 6 channels to the receiver");
  assert.deepStrictEqual(sound({ word: "2,1,6,0,0", route: dec }), { track: "DTS", what: "The TV decodes it", leaves: "PCM, 6 channels", tone: "" });
  var core = route("21:05:00.810 not armed: Full DTS-HD / TrueHD is off", "21:05:00.811 dts: HD route not armed, core only");
  assert.deepStrictEqual([core.way, core.trouble], ["core", null]);
  assert.strictEqual(sound({ word: "2,1,0,0,0", driver: "Pass-Through", route: core }).leaves, "DTS, untouched");
  assert.strictEqual(route("21:05:00.811 dts: HD route not armed, core only", "21:05:00.812 dts: plain DTS is noise on webOS 26, decoding").way, "decoded");
  // A C1's own file: seconds, then the decision.
  assert.strictEqual(w.readRoute([{ at: NOW, text: "passthrough external_arc, passThrough #25408.883708349" }], NOW).way, "core");
  var c1 = w.readRoute([{ at: NOW, text: "decode Digital Sound Output is auto" }], NOW);
  assert.deepStrictEqual([c1.way, c1.trouble.text], ["decoded", "Digital Sound Output is not on Pass Through, so the TV decodes"]);
  // The user changes to a Dolby track, which leaves no line in our logs: LG's word or its label says so.
  assert.strictEqual(sound({ word: "2,2,0,0,0", route: dec }).track, "Dolby Digital");
  assert.strictEqual(sound({ word: "2,1,0,0,1", input: { codec: "eac3", atmos: false }, route: dec }).track, "Dolby Digital Plus");
});

test("a C2 that sends DTS LG's own way, and a console's MAT", function () {
  var c2 = sound({ word: "2,10,0,0,0", driver: "Pass-Through" });
  assert.deepStrictEqual([c2.track, c2.what], ["DTS-HD Master Audio", "Goes to the receiver untouched"]);
  var ps5 = sound({ word: "2,7,0,0,0", driver: "Pass-Through" });
  assert.deepStrictEqual([ps5.track, ps5.leaves], ["Dolby MAT (TrueHD or Dolby Atmos)", "Dolby MAT, untouched"]);
  // An LG SN8Y without DTS:X in its list: LG mixes it on the way (#51).
  assert.strictEqual(sound({ word: "2,10,0,0,1", driver: "PCM" }).leaves, "PCM, made by the TV. Not DTS-HD Master Audio");
  // LG turns DD+ into plain DD for a track it named wrong (#151).
  assert.strictEqual(sound({ word: "2,2,0,0,0", input: { codec: "eac3", atmos: true } }).what, "LG changes it on the way to the receiver");
  // LG asks for DTS, its driver plays PCM (a G3's report): said, not guessed.
  assert.match(sound({ word: "2,4,0,0,0", driver: "PCM" }).leaves, /^Not clear yet\. LG asks for DTS untouched/);
});

test("other sound outputs: nothing is said about eARC", function () {
  var speakers = { output: "tv_speaker", mode: "auto" };
  var s = sound({ word: "2,7,0,0,1", settings: speakers, input: { codec: "truehd", atmos: false } });
  assert.deepStrictEqual([s.track, s.what, s.leaves], ["Dolby TrueHD", "The TV decodes it", "Nothing goes to a receiver over HDMI"]);
  assert.strictEqual(sound({ settings: speakers, route: route("20:00:00.000 truehd: LG's own decoder takes it") }).what, "LG's own decoder in the TV plays it");
  var optical = sound({ word: "2,1,0,0,1", settings: { output: "external_optical", mode: "passThrough" } });
  assert.deepStrictEqual([optical.what, optical.leaves], ["Unknown", "Unknown. The TV doesn't say what goes out over optical"]);
  // Plain ARC, OnOff 0: the eARC word doesn't count, LG's driver does.
  assert.strictEqual(sound({ word: "2,4,0,0,1", on: false, driver: "NONE" }).leaves, "Unknown");
  assert.strictEqual(sound({ word: "2,1,0,0,1", on: false, driver: "PCM" }).leaves, "PCM stereo");
  var none = sound({ settings: null });
  assert.deepStrictEqual([none.track, none.what, none.leaves], ["", "Unknown", "Unknown"]);
});

test("the logs' times: from the file's change time, over midnight, in any time zone", function () {
  var l = w.stamp("23:59:50.000 a\nno time here\n00:00:05.500 b\n", NOW);
  assert.deepStrictEqual(l, [{ at: NOW - 15500, text: "a" }, { at: NOW, text: "b" }]);
  assert.strictEqual(w.stamp("2026-12-30 23:00:00 a\n2026-12-31 01:00:00 b\n", NOW)[0].at, NOW - 2 * 3600000);
  assert.strictEqual(w.stamp("19:04:36 a line of a C1\n", NOW)[0].text, "a line of a C1", "no thousandths");
});

test("the last trouble, in words, with its age", function () {
  function last(line) { var t = route(line).trouble; return t && t.text; }
  assert.match(last("20:00:00.000 carrier slow: 260 ms of audio took 799 ms, sending silence (LG is slow); LG output: OutputCodec=Pass-Through"), /^The film came too slowly/);
  assert.match(last("20:00:00.000 failed, decoding instead: LG keeps the carrier in its mixer"), /the TV does it another way$/);
  assert.match(last("20:00:00.000 not armed: earc_route is not loaded"), /kernel module/);
  assert.match(last("20:00:00.000 ddp: 12 groups, 0 core-only and 0 bad frames; 1 queued, 0 skipped by LG, 3 lost"), /got lost/);
  assert.match(last("20:00:00.000 pcm: LG keeps mixing eARC, the receiver gets stereo"), /stereo$/);
  ["not armed: Full DTS-HD / TrueHD is off", "disarmed", "flush, converter 04230009 present", "dts: decoding, only TrueHD goes to the receiver",
    "ddp: 12 groups, 0 core-only and 0 bad frames; 1 queued, 0 skipped by LG, 0 lost"].forEach(function (s) { assert.strictEqual(w.troubleOf(s), null, s); });
  var v = film({ lines: w.stamp("20:00:00.000 failed, decoding instead: x\n20:03:00.000 disarmed\n", NOW) });
  assert.strictEqual(value(v, "Last trouble"), "Sending the track untouched stopped working, so the TV does it another way, 3 minutes ago");
  assert.strictEqual(value(film({}), "Last trouble"), "None seen in this film");
  assert.strictEqual(value(film({ logs: false }), "Last trouble"), "Unknown");
});

test("what the receiver takes: both of LG's lists, in words", function () {
  var cs = { arcActivation: "eARC", earcATMOS: true, earcCapability: ["DD", "DD+", "MAT2PCM", "TrueHD", "PCM"], advancedEarcCapability: [
    { audioCodingType: "DTS", maxChannelNumber: 8 }, { audioCodingType: "DTSX_P1" }, { audioCodingType: "DTSHD_MA" }, { audioCodingType: "PCM", maxChannelNumber: 8 }] };
  assert.strictEqual(value(film({ receiver: w.parseReceiver(cs) }), "The receiver takes"),
    "PCM up to 8 channels, Dolby Digital, Dolby Digital Plus, Dolby TrueHD, DTS, DTS-HD Master Audio, DTS:X, Dolby Atmos");
  assert.strictEqual(w.parseReceiver({ errorCode: 1 }), null);
  assert.strictEqual(value(film({ earcOn: false, receiver: w.parseReceiver({ arcActivation: "ARC", earcCapability: ["DTS", "DD", "PCM"] }) }), "Link"), "ARC");
});

test("LG's video decoder in the kernel log: size, rate, shown, dropped, both layers", function () {
  var v = new w.VideoLog(), n = 0;
  function feed(at, s) { v.feed("6," + (++n) + "," + at * 1e6 + ",-;vmcu: [ 1.0]    " + s, 2000); }
  assert.strictEqual(v.film(2000), null);
  feed(1000, "vdec NOT  (082)               init_codec 3235: vdec:506d2000, ch0,hevc,dovi,dovi_bl,tiled,4k_cont,shvc_el res 3840x2160 fr 6285171/262144 max_tid:-1");
  feed(1000, "vdisp NOT  (067)      vdisp_open_instance 1351: [VDISP0] dolby, clk_src:GSTC disp_offset:400ms 1st-pts(0) gav-repeat:off last-ts(18446744073709551615)");
  feed(1001, "vdisp NOT  (067)      vdisp_open_instance 1283: [VDISP3]  clk_src:GSTC,disp_offset:400ms,1st pts(0),gav repeat:off");
  feed(1002, "vdisp NOT *(000)                  monitor 1839: [VDISP3] 320x240p24.00,q4,m15,d7,n0,f0,o17");
  feed(1003, "vdisp NOT *(095)                  monitor 1908: [VDISP0] 3840x2160p23.97,q3,m4786,d2,n1,f0,o4776");
  assert.deepStrictEqual(v.film(2000), { width: 3840, height: 2160, interlaced: false, rate: 23.97, dropped: 2, refused: 1, shown: 4776, dolby: true, layers: 2, age: 3 },
    "the kernel's clock is 997 s behind here, as after a night in standby");
  // The record numbers say what is new when the log is read again from its start.
  v.feed("6,1,1000000000,-;vmcu: [ 1.0]    vdisp NOT  (067)      vdisp_open_instance 1351: [VDISP0] x", 2000);
  assert.strictEqual(v.film(2000).shown, 4776);
  feed(1010, "vdisp NOT  (023)     vdisp_close_instance 1374: [VDISP0] close vdisp:506ce000, out 2555, match 2570, drop 0, noack 0, freerun 0");
  assert.strictEqual(v.film(2000).width, 320);
  v.feed("LIVE busy", 2000);
  assert.deepStrictEqual([v.busy, v.film(2000)], [true, null]);
});

test("the picture rows, and nothing about pictures where the TV doesn't count them", function () {
  var full = film({ film: { width: 3840, height: 2160, rate: 23.97, dropped: 0, refused: 0, shown: 28391, dolby: true, layers: 0, age: 60 }, fel: { profile: 7, both: true },
    video: { on: true, from: "film", width: 1920, height: 1080, rate: 24, range: "Dolby Vision" } });
  assert.deepStrictEqual(full.picture, [["Size and rate", "3840 x 2160 (4K), 23.97 pictures a second", ""], ["Colour", "Dolby Vision, profile 7", "ok"],
    ["Second layer (FEL)", "Both layers play", "ok"], ["Pictures shown", "28 391 since the film started", ""], ["Pictures dropped", "0", "ok"]]);
  assert.match(full.note, /every 20 seconds/);
  var without = film({ video: { on: true, from: "film", width: 1920, height: 1088, rate: 25, range: "SDR" } });
  assert.deepStrictEqual(without.picture, [["Size and rate", "1920 x 1080 (Full HD), 25 pictures a second", ""], ["Colour", "SDR", ""]]);
  assert.strictEqual(value(film({ fel: w.readFel(log("20:00:00.000 profile 7: video/x-h265", "20:00:00.100 no FEL from 0:00:01.0: B-frames")),
    video: { on: true, from: "film", width: 3840, height: 2160, rate: 24, range: "Dolby Vision" } }), "Second layer (FEL)"), "Not used right now, only the main layer plays");
  assert.strictEqual(value(film({ video: { on: true, from: "film", width: 0, height: 0, rate: 0, range: "Dolby Vision" } }), "Colour"), "Dolby Vision, profile unknown");
});

test("LG's video service: the main screen, a channel's rate in hundredths, no app or stream name in the answer", function () {
  var reply = { video: [{ sink: "SUB", connected: true, width: 1 }, { sink: "MAIN", connected: true, connectedSource: "VDEC", appId: "com.stremio", context: "_0NnGjNmXZ1IZ53",
    width: 3840, height: 2160, frameRate: 23.9760246, videoInfo: { hdrType: "DolbyVision" } }] };
  var v = w.parseVideo(reply);
  assert.deepStrictEqual([v.on, v.from, v.width, v.rate, v.range], [true, "film", 3840, 23.9760246, "Dolby Vision"]);
  assert.strictEqual(w.parseVideo({ video: [{ sink: "MAIN", connected: true, connectedSource: "RF", frameRate: 2500 }] }).rate, 25);
  assert.strictEqual(w.parseVideo({ video: [{ sink: "MAIN", connected: false }] }).on, false);
  assert.strictEqual(w.parseVideo({ returnValue: false }), null);
  assert.doesNotMatch(JSON.stringify(film({ video: v })), /stremio|0NnGj/);
});

test("no film: says so, and keeps the rows about the setup", function () {
  var v = film({ video: { on: false, key: "" }, word: w.parseWord("2,6,0,0,0") });
  assert.strictEqual(v.title, "No film is playing");
  assert.deepStrictEqual(v.sound.map(function (r) { return r[0]; }), ["Sound output", "Digital Sound Output", "Link", "The receiver takes"]);
  assert.deepStrictEqual(v.picture, []);
});

test("the copied text has every row and LG's own numbers", function () {
  var v = film({ word: w.parseWord("2,1,8,0,0"), driver: "Pass-Through", tv: "OLED77C51LA, webOS 10.3.1, firmware 33.31.68, app 2.126.0",
    lines: log("20:55:41.892 armed on ADEC1", "20:55:41.921 eARC unmixed, carrier passes") });
  assert.match(v.copy, /^DTS Enabler live view, OLED77C51LA, webOS 10\.3\.1, firmware 33\.31\.68, app 2\.126\.0\nTrack: Dolby TrueHD\n/);
  assert.match(v.copy, /\nLG's own values: Outputtype 2,1,8,0,0, eARC on, driver Pass-Through$/);
});

/* Whatever a log, a service or the kernel says, only looked-up words and numbers come out. */
test("nothing private gets through, whatever the TV says", function () {
  var secret = "https://user:tok3n@stream.example/My.Film.2024.mkv?apikey=s3cret 192.168.1.44 a4:b1:c2:d3:e4:f5";
  var lines = w.stamp(["armed on " + secret, "dts: HD, whole " + secret, "eARC unmixed, carrier passes " + secret, "failed, decoding instead: " + secret,
    "not armed: " + secret, "new stream \"" + secret + "\"", "truehd: " + secret, "dts: " + secret + ", decoding", "profile 7: " + secret, "no FEL from " + secret,
    "audio label: LG reported codec=" + secret, "pcm: " + secret].map(function (l) { return "20:00:00.000 " + l; }).join("\n"), NOW);
  lines.forEach(function (l, i) {
    var log = new w.VideoLog();
    log.feed("6,1,1000000,-;vmcu: init_codec 1: vdec:0, ch0,hevc res " + secret, 5);
    log.feed("6,2,1000000,-;vdisp_open_instance 1: [VDISP0] " + secret, 5);
    var v = film({ lines: lines.slice(0, i + 1), fel: w.readFel(lines), film: log.film(5),
      settings: w.parseSettings({ settings: { soundOutput: secret, soundOutputDigital: secret } }) || ARC,
      input: w.parseInput({ audioInputProperty: [{ codec: secret, pipelineId: secret, immersive: secret }] }),
      receiver: w.parseReceiver({ arcActivation: secret, earcCapability: [secret, "DTS"], advancedEarcCapability: [{ audioCodingType: secret, maxChannelNumber: secret }] }),
      video: w.parseVideo({ video: [{ sink: "MAIN", connected: true, connectedSource: secret, appId: secret, context: secret, width: secret, height: secret, frameRate: secret,
        videoInfo: { hdrType: secret } }] }), driver: w.parseDriver("[ARC]\nOutputCodec=" + secret), word: w.parseWord(secret) });
    assert.doesNotMatch(JSON.stringify(v), /example|tok3n|s3cret|My\.Film|192\.168|a4:b1|https?:|apikey/);
  });
});
