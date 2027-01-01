"use strict";
/* The Live view's sampler, server and start script. A TV here is a table of answers: what amixer,
 * luna-send and cat print, plus files in a temp folder for /run and the kernel log. */
var test = require("node:test");
var assert = require("node:assert");
var fs = require("node:fs");
var http = require("node:http");
var path = require("node:path");
var childProcess = require("node:child_process");
var EventEmitter = require("node:events");
var h = require("./helpers.js");
var live = require("../lib/live-sample");
var server = require("../live-server");

var SERVICE_DIR = path.join(h.ROOT, "webos25/app/service");
var TOKEN = "0123456789abcdef0123456789abcdef";
function wait(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }

function settings(out, mode) { return JSON.stringify({ returnValue: true, settings: { soundOutput: out, soundOutputDigital: mode } }) + "\n"; }
function values(v) { return "numid=80,iface=MIXER,name='x'\n  ; type=INTEGER,access=rw------,values=5,min=0,max=192000,step=0\n  : values=" + v + "\n"; }
function playing(size, hdr, context) {
  return JSON.stringify({ video: [{ sink: "MAIN", connected: true, connectedSource: "VDEC", appId: "com.example.films", context: context || "_id1", width: size[0], height: size[1],
    frameRate: 23.976, videoInfo: { hdrType: hdr } }] }) + "\n";
}
var STOPPED = JSON.stringify({ video: [{ sink: "MAIN", connected: false }] }) + "\n";
function kmsg(at, s, n) { return "6," + n + "," + at * 1e6 + ",-;vmcu: [ 1.0]    " + s + "\n"; }

/* answers: text by the first name found in the command line. A function gets the child. Missing: no such program. */
function fakeTv(answers, files) {
  var dir = h.tempDir("dts-live-"), tv = { calls: [], alive: 0, most: 0, dir: dir, killed: [], children: [], time: 1000000000000 };
  Object.keys(files || {}).forEach(function (f) { h.write(path.join(dir, f), files[f]); });
  tv.spawn = function (cmd, args) {
    var line = [cmd].concat(args).join(" "), child = new EventEmitter();
    var name = Object.keys(answers).filter(function (n) { return line.indexOf(n) !== -1; })[0];
    tv.calls.push(line);
    child.stdout = new EventEmitter();
    child.stdout.setEncoding = function () {};
    child.pid = -1;                       // process.kill(1) is refused, so child.kill gets it
    child.kill = function (sig) { tv.killed.push(line + " " + sig); if (!child.stuck) child.close(); };
    child.close = function () { if (!child.gone) { child.gone = true; child.emit("close", 0); } };
    child.say = function (t) { child.stdout.emit("data", t); };
    child.line = line;
    tv.children.push(child);
    setImmediate(function () {
      if (name === undefined) { child.emit("error", new Error("ENOENT")); return; }
      if (typeof answers[name] === "function") { answers[name](child); return; }
      child.say(answers[name]);
      if (args[0] !== "-i" && cmd !== "sh") child.close();
    });
    return child;
  };
  tv.sampler = new live.Sampler({ spawn: tv.spawn, run: path.join(dir, "run"), now: function () { return tv.time; }, uptime: function () { return 5000; }, tv: "OLED77C51LA" });
  tv.get = function () { return new Promise(function (r) { tv.sampler.get(r); }); };
  tv.count = function (s) { return tv.calls.filter(function (c) { return c.indexOf(s) !== -1; }).length; };
  return tv;
}
// The file's change time is what dates its lines.
function logged(tv, file, lines, ago) {
  var p = path.join(tv.dir, "run", file);
  h.write(p, lines.join("\n") + "\n");
  fs.utimesSync(p, (tv.time - ago) / 1000, (tv.time - ago) / 1000);
}
function row(v, name) { return (v.sound.concat(v.picture).filter(function (r) { return r[0] === name; })[0] || [])[1]; }

var ARC_STATE = JSON.stringify({ arcActivation: "eARC", earcATMOS: true, earcCapability: ["DD", "DD+", "TrueHD", "PCM"], advancedEarcCapability: [] }) + "\n";

test("webOS 25, a TrueHD film with both Dolby Vision layers to an eARC receiver", async function () {
  var tv = fakeTv({
    getSystemSettings: settings("external_arc", "passThrough"), "EARC Outputtype": values("2,1,8,0,0"), "EARC OnOff": values("1"),
    getAudioInputProperty: '{"returnValue":true,"audioInputProperty":[{"codec":"pcm","pipelineId":"_abc","immersive":"none"}]}\n',
    "getStatus": playing([1920, 1080], "DolbyVision"), getARCState: ARC_STATE, "/proc/lgtv-driver/audio/sndout": "[ARC]\nOutputCodec=Pass-Through\n\n[EARC]\n",
    "/dev/kmsg": kmsg(4940, "vdisp NOT  (067)      vdisp_open_instance 1283: [VDISP0] dolby, clk_src:GSTC", 1) +
      kmsg(5000, "vdisp NOT *(000)                  monitor 1839: [VDISP0] 3840x2160p23.97,q4,m1440,d0,n0,f0,o1442", 2)
  });
  logged(tv, "dts25/lgroute.log", ["20:00:00.000 dts: decoding, only TrueHD goes to the receiver", "20:09:58.000 armed on ADEC1", "20:09:58.100 truehd: MAT carrier caps with Atmos",
    "20:09:58.300 eARC unmixed, carrier passes; LG output: OutputCodec=Pass-Through"], 58000);
  logged(tv, "dts25/fel.log", ["2026-12-31 20:09:57 profile 7: video/x-h265", "2026-12-31 20:09:58 FEL from 0:00:00.000000000 (old decoder)"], 58000);
  var v = await tv.get();
  assert.deepStrictEqual([v.title, v.line, v.tone], ["Dolby TrueHD with Dolby Atmos", "Goes to the receiver untouched", "ok"]);
  assert.strictEqual(row(v, "Leaves the TV as"), "Dolby TrueHD with Dolby Atmos, untouched");
  assert.strictEqual(row(v, "Size and rate"), "3840 x 2160 (4K), 23.97 pictures a second");
  assert.strictEqual(row(v, "Second layer (FEL)"), "Both layers play");
  assert.strictEqual(row(v, "Pictures shown"), "1 442 since the film started");
  assert.strictEqual(row(v, "The receiver takes"), "PCM, Dolby Digital, Dolby Digital Plus, Dolby TrueHD, Dolby Atmos");
  tv.sampler.stop();
});

test("a C1: no list from LG, no decoder lines left in the kernel log, the DTS decoder's own file", async function () {
  var tv = fakeTv({ getSystemSettings: settings("external_arc", "auto"), "EARC Outputtype": values("2,1,6,0,1"), "EARC OnOff": values("1"),
    getAudioInputProperty: '{"returnValue":false,"errorCode":-1}\n', getStatus: playing([3840, 2160], "HDR10"), getARCState: ARC_STATE, "/dev/kmsg": "" });
  logged(tv, "dtsc1/last-decision", [], 0);
  h.write(path.join(tv.dir, "run/dtsc1/last-decision"), (tv.time / 1000 + 5) + " decode Digital Sound Output is auto\n");
  tv.time += 10000;
  var v = await tv.get();
  assert.deepStrictEqual([v.title, v.line, row(v, "Leaves the TV as")], ["DTS", "The TV decodes it", "PCM, 6 channels"]);
  assert.match(row(v, "Last trouble"), /^Digital Sound Output is not on Pass Through, so the TV decodes, /);
  assert.deepStrictEqual(v.picture, [["Size and rate", "3840 x 2160 (4K), 23.98 pictures a second", ""], ["Colour", "HDR10", ""]]);
  // LG has no such list there: three answers without one, and it isn't asked again.
  for (var i = 0; i < 5; i++) { tv.time += 10000; await tv.get(); }
  assert.strictEqual(tv.count("getAudioInputProperty"), 3);
  tv.sampler.stop();
});

test("a C2 that decodes to stereo, and a CX with nothing but LG's word", async function () {
  var c2 = fakeTv({ getSystemSettings: settings("external_arc", "passThrough"), "EARC Outputtype": values("2,1,0,0,1"), "EARC OnOff": values("1"),
    getStatus: playing([1920, 1080], "none"), getARCState: ARC_STATE, "/dev/kmsg": "" });
  c2.time += 60000;
  logged(c2, "dtsc2/51.log", ["2026-12-31 08:56:25 truehddec51: 6 channels at 48000 Hz, stereo"], 5000);
  var v = await c2.get();
  assert.deepStrictEqual([v.title, v.line, row(v, "Leaves the TV as"), row(v, "Colour")], ["Dolby TrueHD", "The TV decodes it", "PCM stereo", "SDR"]);
  c2.sampler.stop();
  var cx = fakeTv({ getSystemSettings: settings("external_arc", "passThrough"), "EARC Outputtype": values("2,5,0,0,0"), "EARC OnOff": values("1"), "/dev/kmsg": "" });
  v = await cx.get();
  assert.deepStrictEqual([v.title, v.line, row(v, "Leaves the TV as"), row(v, "Last trouble"), row(v, "The receiver takes")],
    ["Dolby Digital Plus", "Goes to the receiver untouched", "Dolby Digital Plus, untouched", "Unknown", "Unknown"]);
  assert.deepStrictEqual(v.picture, []);
  cx.sampler.stop();
});

test("a NU880 on a Bluetooth bar: no eARC question at all", async function () {
  var tv = fakeTv({ getSystemSettings: settings("bt_soundbar", "auto"), "EARC": values("2,1,0,0,1"), getStatus: playing([3840, 2160], "HLG"),
    getAudioInputProperty: '{"returnValue":true,"audioInputProperty":[{"codec":"true-hd","pipelineId":"_abc","immersive":"none"}]}\n', "/dev/kmsg": "", "sndout": "" });
  var v = await tv.get();
  tv.time += 5000; v = await tv.get();
  tv.time += 5000; v = await tv.get();
  assert.deepStrictEqual([v.title, v.line, row(v, "Leaves the TV as"), row(v, "Sound output")],
    ["Dolby TrueHD", "The TV decodes it", "Nothing goes to a receiver over HDMI", "Bluetooth"]);
  assert.deepStrictEqual([tv.count("amixer"), tv.count("sndout")], [0, 0]);
  tv.sampler.stop();
});

test("many phones, one sample: one run at a time and none within 2 s of the last", async function () {
  var tv = fakeTv({ getSystemSettings: settings("external_arc", "passThrough"), "EARC Outputtype": values("2,2,0,0,0"), "EARC OnOff": values("1"), getStatus: playing([1, 1], "none"),
    getAudioInputProperty: "{}\n", getARCState: ARC_STATE, "/dev/kmsg": "", sndout: "[ARC]\nOutputCodec=Pass-Through\n" });
  var all = await Promise.all(Array.from({ length: 20 }, tv.get));
  assert.ok(all.every(function (v) { return v === all[0]; }));
  assert.strictEqual(tv.count("Outputtype"), 1);
  tv.time += 1900;
  assert.strictEqual(await tv.get(), all[0]);
  assert.strictEqual(tv.count("Outputtype"), 1);
  tv.time += 100;
  assert.notStrictEqual(await tv.get(), all[0]);
  // The word each time, the settings and LG's list every 10 s, the followers once.
  assert.deepStrictEqual([tv.count("Outputtype"), tv.count("getSystemSettings"), tv.count("getAudioInputProperty"), tv.count("OnOff"), tv.count("-i luna"), tv.count("/dev/kmsg")], [2, 1, 1, 1, 2, 1]);
  tv.sampler.stop();
});

test("LG's sndout file is read once per state that has settled, not on a timer", async function () {
  var word = "2,2,0,0,0";
  var tv = fakeTv({ getSystemSettings: settings("external_arc", "passThrough"), "EARC Outputtype": function (c) { c.say(values(word)); c.close(); }, "EARC OnOff": values("1"),
    getStatus: playing([1920, 1080], "none"), getAudioInputProperty: "{}\n", getARCState: ARC_STATE, "/dev/kmsg": "", sndout: "[ARC]\nOutputCodec=Pass-Through\n" });
  async function run(n) { for (var i = 0; i < n; i++) { tv.time += 2000; await tv.get(); } }
  await run(2);
  assert.strictEqual(tv.count("sndout"), 0, "not while things may still move");
  assert.strictEqual(tv.sampler.last.pending, true, "the page holds the copy back until then");
  await run(200);
  assert.strictEqual(tv.count("sndout"), 1);
  assert.strictEqual(tv.sampler.last.pending, false);
  assert.match(tv.sampler.last.copy, /driver Pass-Through/);
  word = "2,5,0,0,0";
  await run(1);
  assert.strictEqual(tv.sampler.last.pending, true);
  await run(200);
  assert.strictEqual(tv.count("sndout"), 2);
  tv.sampler.stop();
});

test("nothing runs once no phone asks, and it starts again with the next question", async function () {
  var tv = fakeTv({ getSystemSettings: settings("tv_speaker", "auto"), getStatus: STOPPED, getARCState: ARC_STATE, "/dev/kmsg": "", getAudioInputProperty: "{}\n" });
  await tv.get();
  var before = tv.calls.length;
  tv.time += 19000;
  tv.sampler.rest();
  assert.strictEqual(tv.killed.length, 0);
  tv.time += 2000;
  tv.sampler.rest();
  assert.strictEqual(tv.killed.length, 3, "both subscriptions and the kernel log");
  tv.time += 3600000;
  tv.sampler.rest();
  assert.strictEqual(tv.calls.length, before);
  assert.strictEqual((await tv.get()).title, "No film is playing");
  assert.strictEqual(tv.count("/dev/kmsg"), 2);
  tv.sampler.stop();
});

test("a command that hangs is killed, reads as unknown and never runs twice", { timeout: 20000 }, async function () {
  var hung;
  var tv = fakeTv({ getSystemSettings: settings("external_arc", "passThrough"), "EARC Outputtype": function (c) { hung = c; c.stuck = true; }, "EARC OnOff": values("1"),
    getStatus: playing([1920, 1080], "none"), getAudioInputProperty: "{}\n", getARCState: ARC_STATE, "/dev/kmsg": "", sndout: "" });
  var started = Date.now(), v = await tv.get();
  assert.ok(Date.now() - started < 3500, "the answer waits for the limit only");
  assert.strictEqual(row(v, "Leaves the TV as"), "Unknown");
  assert.deepStrictEqual(tv.killed.filter(function (k) { return /Outputtype/.test(k); }).length, 1);
  // Stuck in the driver: SIGKILL didn't end it, so there is no second one behind it.
  for (var i = 0; i < 3; i++) { tv.time += 2000; await tv.get(); }
  assert.strictEqual(tv.count("Outputtype"), 1);
  hung.close();
  tv.time += 2000;
  tv.get();
  await wait(50);
  assert.strictEqual(tv.count("Outputtype"), 2);
  hung.close();
  tv.sampler.stop();
});

test("the last film's lines don't count for the next one", async function () {
  var video;
  var tv = fakeTv({ getSystemSettings: settings("tv_speaker", "auto"), getStatus: function (c) { video = c; c.say(playing([3840, 2160], "HDR10", "_one")); }, getARCState: ARC_STATE,
    "/dev/kmsg": "", getAudioInputProperty: "{}\n" });
  tv.time += 30000;
  logged(tv, "dts25/lgroute.log", ["20:00:00.000 dts: decoding, only TrueHD goes to the receiver"], 1000);
  assert.strictEqual((await tv.get()).title, "DTS");
  tv.time += 2000;
  video.say(STOPPED);
  assert.strictEqual((await tv.get()).title, "No film is playing");
  tv.time += 5000;
  await tv.get();
  tv.time += 60000;
  video.say(playing([3840, 2160], "HDR10", "_two"));
  assert.strictEqual((await tv.get()).title, "Sound track unknown");
  tv.sampler.stop();
});

/* Reading a module's status, lstatus or prop below /proc/aaudio sends LG's sound chip a print
 * command, which has crashed it during a play, and printing the graph can lock the driver. */
test("a film that ends takes its track along at once", async function () {
  var list = '{"returnValue":true,"audioInputProperty":[{"codec":"true-hd","pipelineId":"_id1","immersive":"none"}]}\n';
  var tv = fakeTv({ getSystemSettings: settings("tv_speaker", "auto"), getStatus: playing([3840, 2160], "DolbyVision"), getARCState: "", "/dev/kmsg": "",
    getAudioInputProperty: function (child) { child.say(list); child.close(); } });
  assert.strictEqual((await tv.get()).title, "Dolby TrueHD");
  tv.children.filter(function (c) { return /getStatus/.test(c.line); })[0].say(STOPPED);
  list = '{"returnValue":true,"audioInputProperty":[]}\n';
  tv.time += 2000;
  assert.strictEqual((await tv.get()).title, "No film is playing");
  tv.sampler.stop();
});

test("only known commands and files, and nothing below /proc/aaudio", async function () {
  var tv = fakeTv({ getSystemSettings: settings("external_arc", "passThrough"), "EARC Outputtype": values("2,2,0,0,0"), "EARC OnOff": values("1"),
    getStatus: playing([1920, 1080], "none"), getAudioInputProperty: "{}\n", getARCState: ARC_STATE, "/dev/kmsg": "", sndout: "[ARC]\nOutputCodec=Pass-Through\n" });
  for (var i = 0; i < 8; i++) { tv.time += 2000; await tv.get(); }
  tv.sampler.stop();
  var kernel = "sh -c " + live.kernelLog("/dev/kmsg");
  assert.deepStrictEqual(Array.from(new Set(tv.calls)).sort(), [
    "amixer -c0 cget name=Sndout EARC OnOff",
    "amixer -c0 cget name=Sndout EARC Outputtype",
    "cat /proc/lgtv-driver/audio/sndout",
    "luna-send -i luna://com.webos.service.arccontroller/getARCState {\"subscribe\":true}",
    "luna-send -i luna://com.webos.service.videooutput/getStatus {\"subscribe\":true}",
    "luna-send -n 1 -w 3000 luna://com.webos.service.audio/tv/getAudioInputProperty {}",
    "luna-send -n 1 -w 3000 luna://com.webos.settingsservice/getSystemSettings {\"category\":\"sound\",\"keys\":[\"soundOutput\",\"soundOutputDigital\"]}",
    kernel
  ].sort());
  assert.deepStrictEqual(tv.sampler.files.map(function (f) { return f.path.slice(tv.dir.length); }),
    ["/run/dts25/lgroute.log", "/run/dtsc2/51.log", "/run/dtsc1/last-decision", "/run/dts25/fel.log"]);
  // The code itself, without its comments, in every file of the live view.
  ["live-server.js", "live-page.html", "lib/live-sample.js", "lib/live-words.js", "lib/methods-live.js"].forEach(function (f) {
    var code = fs.readFileSync(path.join(SERVICE_DIR, f), "utf8").replace(/\/\*[\s\S]*?\*\//g, "").replace(/^\s*\/\/.*$/gm, "");
    assert.doesNotMatch(code, /aaudio|lstatus|dot_module|\/prop\b/, f);
    // Reads only: no control is set, and only the start script and the server's pid write, below /tmp.
    assert.doesNotMatch(code, /cset|setSystemSettings|setQualityAttribute|writeFile(?!Sync\(dir \+ "\/server\.pid")|appendFile|createWriteStream/, f);
  });
});

test("the kernel log's filter: LG's decoder lines only, a log that floods is given up", function () {
  var dir = h.tempDir("dts-live-"), file = path.join(dir, "kmsg");
  function run(text) {
    fs.writeFileSync(file, text);
    return h.sh(live.kernelLog(file).replace("$n -lt 5", "$n -lt 1").replace("sleep 2", ":")).stdout;
  }
  var monitor = kmsg(5, "vdisp NOT *(000)                  monitor 1908: [VDISP0] 3840x2160p23.97,q3,m4786,d0,n0,f0,o4776", 7);
  assert.strictEqual(run("6,5,4000000,-;something with https://example/token\n SUBSYSTEM=x\n" + monitor + "4,8,5000001,-;vmcu: monitor x\n"), monitor);
  function flood(from, n, step) { var s = ""; for (var i = 0; i < n; i++) s += "6," + i + "," + Math.round((from + i * step) * 1e6) + ",-;x\n"; return s; }
  assert.strictEqual(run(flood(500, 9000, 0.0001) + monitor), "LIVE busy\n");
  assert.strictEqual(run(flood(500, 9000, 0.01) + monitor), monitor, "100 lines a second are fine");
  assert.strictEqual(run(flood(5, 9000, 0.0001) + monitor), monitor, "so is a burst while the TV starts");
});

/* ---- The server ---- */
function get(url, method) {
  return new Promise(function (resolve, reject) {
    http.request(url, { method: method || "GET" }, function (res) {
      var body = "";
      res.setEncoding("utf8");
      res.on("data", function (c) { body += c; });
      res.on("end", function () { resolve({ status: res.statusCode, headers: res.headers, body: body }); });
    }).on("error", reject).end();
  });
}
function freePort() {
  return new Promise(function (resolve) {
    var s = require("node:net").createServer().listen(0, "127.0.0.1", function () { var p = s.address().port; s.close(function () { resolve(p); }); });
  });
}

test("only GET with the token, from a home network, gets an answer, and nothing is kept by the phone", async function () {
  var used = 0, from = "192.168.1.20";
  var handle = server.handler({ token: TOKEN, page: "<p>page</p>", onUse: function () { used++; }, sampler: { get: function (cb) { cb({ title: "x" }); } } });
  var s = http.createServer(function (req, res) { handle({ method: req.method, url: req.url, socket: { remoteAddress: from } }, res); });
  await new Promise(function (r) { s.listen(0, "127.0.0.1", r); });
  try {
    var base = "http://127.0.0.1:" + s.address().port + "/";
    var page = await get(base + TOKEN), now = await get(base + TOKEN + "/now.json");
    assert.deepStrictEqual([page.status, page.body, now.status, now.body, used], [200, "<p>page</p>", 200, '{"title":"x"}', 2]);
    [page, now].forEach(function (r) {
      assert.deepStrictEqual([r.headers["cache-control"], r.headers["referrer-policy"], r.headers["x-content-type-options"]], ["no-store", "no-referrer", "nosniff"]);
    });
    assert.match(page.headers["content-security-policy"], /^default-src 'none';.* connect-src 'self';/);
    var bad = [["", "GET"], ["now.json", "GET"], [TOKEN.replace("0", "1"), "GET"], [TOKEN + "/", "GET"], [TOKEN + "/../token", "GET"], [TOKEN + "/tv", "GET"], [TOKEN, "POST"], [TOKEN, "HEAD"], [TOKEN + "/now.json", "PUT"]];
    for (var i = 0; i < bad.length; i++) assert.strictEqual((await get(base + bad[i][0], bad[i][1])).status, 404, bad[i].join(" "));
    from = "::ffff:8.8.8.8";
    assert.strictEqual((await get(base + TOKEN)).status, 404);
    assert.strictEqual(used, 2, "a refused question doesn't keep it running");
  } finally { s.close(); }
  ["10.0.0.4", "172.16.0.1", "172.31.255.1", "192.168.178.20", "169.254.3.3", "127.0.0.1", "::ffff:192.168.1.2"].forEach(function (a) { assert.ok(server.isHome(a), a); });
  ["8.8.8.8", "172.32.0.1", "172.15.0.1", "192.169.0.1", "11.0.0.1", "2a02:8388::1", "", undefined, "192.168.1.2.evil"].forEach(function (a) { assert.ok(!server.isHome(a), String(a)); });
});

test("it ends 30 minutes after the last question and after 6 hours", function () {
  var min = 60000;
  assert.strictEqual(server.expired(29 * min, 0, 0), false);
  assert.strictEqual(server.expired(30 * min, 0, 0), true);
  assert.strictEqual(server.expired(180 * min, 0, 179 * min), false);
  assert.strictEqual(server.expired(360 * min, 0, 360 * min), true);
});

/* The start script with the real server, against programs of this test's own. */
function start(dir, token, port, page) {
  var steps = h.loadService().shareLiveSteps(token, process.execPath, path.join(page || SERVICE_DIR, "live-server.js"));
  return h.sh(steps.split("/tmp/dts25-live").join(path.join(dir, "live")).split(" 8798 ").join(" " + port + " ").split(":8798/").join(":" + port + "/"),
    { PATH: path.join(dir, "bin") + ":" + process.env.PATH, APPBASE: path.join(dir, "app") });
}
function pidOf(dir) { return Number(fs.readFileSync(path.join(dir, "live/server.pid"), "utf8")); }
function alive(pid) { try { process.kill(pid, 0); return true; } catch (e) { return false; } }
async function gone(pid) { for (var i = 0; i < 60 && alive(pid); i++) await wait(50); return !alive(pid); }
function tvBin(dir) {
  h.exe(path.join(dir, "bin/ip"), 'echo "1.1.1.1 via 192.168.1.1 dev wlan0 src 192.168.1.44 uid 0"');
  h.exe(path.join(dir, "bin/nyx-cmd"), 'case "$3" in product_id) echo OLED77C51LA;; webos_release) echo 10.3.1;; webos_manufacturing_version) echo 33.31.68;; *) echo "serial 1234";; esac');
  h.exe(path.join(dir, "bin/amixer"), 'case "$*" in *OnOff*) echo "  : values=1";; *) echo "  : values=2,5,0,0,0";; esac');
  h.exe(path.join(dir, "bin/luna-send"), 'case "$*" in\n*getSystemSettings*) echo \'' + settings("external_arc", "passThrough").trim() + "';;\n*getStatus*) echo $$ > '" + dir + "/follower'; echo '" +
    playing([3840, 2160], "DolbyVision").trim() + "'; exec sleep 30;;\n*) echo '{}';; esac");
  h.write(path.join(dir, "app/appinfo.json"), '{\n  "version": "2.126.0"\n}\n');
}

test("the real server: starts, answers, keeps its link over a restart, and leaves nothing running", { timeout: 60000 }, async function () {
  var dir = h.tempDir("dts-live-"), port = await freePort(), pid;
  tvBin(dir);
  try {
    var r = start(dir, TOKEN, port);
    assert.strictEqual(r.stdout, "URL=http://192.168.1.44:" + port + "/" + TOKEN + "\n", r.stderr);
    pid = pidOf(dir);
    var base = "http://127.0.0.1:" + port + "/" + TOKEN;
    assert.match((await get(base)).body, /<title>DTS Enabler live view<\/title>/);
    var v = JSON.parse((await get(base + "/now.json")).body);
    assert.deepStrictEqual([v.title, v.line], ["Dolby Digital Plus", "Goes to the receiver untouched"]);
    assert.match(v.copy, /^DTS Enabler live view, OLED77C51LA, webOS 10\.3\.1, firmware 33\.31\.68, app 2\.126\.0\n/);
    assert.strictEqual((await get("http://127.0.0.1:" + port + "/")).status, 404);
    assert.strictEqual(fs.statSync(path.join(dir, "live")).mode & 0o777, 0o700);
    process.kill(pid);                      // as liveStopSteps does on the TV, where /proc is
    assert.ok(await gone(pid));
    assert.ok(await gone(Number(fs.readFileSync(path.join(dir, "follower"), "utf8"))), "its subscriptions end with it");
    // A second press: another token is offered, but the phone's link goes on.
    r = start(dir, TOKEN.replace("0", "f"), port);
    assert.strictEqual(r.stdout, "URL=http://192.168.1.44:" + port + "/" + TOKEN + "\n", r.stderr);
    pid = pidOf(dir);
  } finally { try { process.kill(pid); } catch (e) {} }
});

test("a token file that isn't ours is not used, and no network address is said", async function () {
  var dir = h.tempDir("dts-live-"), port = await freePort();
  tvBin(dir);
  h.write(path.join(dir, "live/token"), 'x"; touch ' + dir + "/evil #aaaaaaaaaaaaaaaaaaaaa\n");
  h.exe(path.join(dir, "bin/ip"), "exit 1");
  assert.strictEqual(start(dir, TOKEN, port).stdout, "ERR=This TV has no network address\n");
  assert.strictEqual(fs.readFileSync(path.join(dir, "live/token"), "utf8"), TOKEN + "\n");
  assert.ok(!fs.existsSync(path.join(dir, "evil")));
});

test("the server ends when the app is updated or removed", { timeout: 40000 }, async function () {
  var dir = h.tempDir("dts-live-"), port = await freePort(), copy = path.join(dir, "service");
  tvBin(dir);
  fs.cpSync(SERVICE_DIR, copy, { recursive: true, filter: function (f) { return !/\/test$/.test(f); } });
  assert.match(start(dir, TOKEN, port, copy).stdout, /^URL=/);
  var pid = pidOf(dir);
  fs.rmSync(copy, { recursive: true });
  for (var i = 0; i < 130 && alive(pid); i++) await wait(100);
  assert.ok(!alive(pid));
});

test("the server refuses to start without a proper token", function () {
  var dir = h.tempDir("dts-live-");
  h.write(path.join(dir, "token"), "short\n");
  assert.strictEqual(childProcess.spawnSync(process.execPath, [path.join(SERVICE_DIR, "live-server.js"), dir, "8798"]).status, 2);
});

test("shareLive takes nothing from the page, and Turn off and Remove end the server first", async function () {
  var ran = [];
  var svc = h.loadService({ process: { execPath: "/usr/bin/node" }, rootExec: function (cmd) { ran.push(cmd); return Promise.resolve({ stdout: "URL=http://192.168.1.44:8798/abc\n" }); },
    detectProfile: function () { return Promise.resolve({ profile: "webos25-armel-gst124", probes: {} }); } });
  function call(name, payload) { return new Promise(function (r) { svc.handlers[name]({ payload: payload, respond: r }); }); }
  var res = await call("shareLive", { token: "$(reboot)", dir: "/etc" });
  assert.deepStrictEqual(JSON.parse(JSON.stringify(res)), { returnValue: true, url: "http://192.168.1.44:8798/abc" });
  assert.doesNotMatch(ran[0], /reboot|\/etc/);
  assert.match(ran[0], /\|\| T=[0-9a-f]{32}\n/);
  for (var action of ["disable", "uninstall", "enable"]) {
    ran.length = 0;
    await call(action, {});
    assert.strictEqual(ran[0].indexOf("live-server") !== -1, action !== "enable", action);
  }
});
