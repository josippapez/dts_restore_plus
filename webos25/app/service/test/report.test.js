"use strict";
/* The Report screen's service call: the kernel, the app version and the newest log lines. */
var test = require("node:test");
var assert = require("node:assert");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var h = require("./helpers.js");

var SERVICE_DIR = path.join(h.ROOT, "webos25/app/service");
var APP_LOG = "/var/lib/webosbrew/dtsenabler/dtsenabler.log";

function run(script, dir) {
  return h.sh(script.split("/run/dts25").join(dir + "/run")
    .split("/var/lib/webosbrew").join(dir + "/var"));
}

test("the report reads the route log first on webOS 25, else the app log", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-"));
  h.write(path.join(dir, "var/dtsenabler/dtsenabler.log"), "a1\na2\na3\na4\na5\n");
  var w25 = h.service.reportSteps("webos25-armel-gst124");
  var r = run(w25, dir);
  assert.match(r.stdout, /^KERNEL=\S+\nLOG=a2\nLOG=a3\nLOG=a4\nLOG=a5\n$/);
  h.write(path.join(dir, "run/lgroute.log"), "r1\n" + "x".repeat(300) + "\n");
  r = run(w25, dir);
  assert.match(r.stdout, new RegExp("\nLOG=r1\nLOG=" + "x".repeat(160) + "\n$"));
  // Another profile never reads the route log.
  assert.match(run(h.service.reportSteps("cx-armv7-gst114"), dir).stdout, /LOG=a5\n$/);
});

test("on a C1 the DTS-HD log is read only while DTS-HD is on", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-"));
  h.write(path.join(dir, "var/dtsenabler/dtsenabler.log"), "app\n");
  h.write(path.join(dir, "var/dtsenabler/hd-4.4.log"), "hd\n");
  var c1 = h.service.reportSteps("webos6-armel-gst116");
  assert.match(run(c1, dir).stdout, /LOG=app\n$/);
  h.write(path.join(dir, "var/dts25/4.4/enabled"), "");
  assert.match(run(c1, dir).stdout, /LOG=hd\n$/);
});

test("the report method answers with what the screen shows", async function () {
  var ran = [];
  var svc = h.loadService({
    __dirname: SERVICE_DIR,
    rootExec: function (cmd) { ran.push(cmd); return Promise.resolve({ stdout: "KERNEL=4.4.84-229.kcl4tv.6\nLOG=one\nLOG=a=b\n" }); }
  });
  var res = await new Promise(function (resolve) {
    svc.handlers.report({ payload: { profile: "x; reboot" }, respond: resolve });
  });
  var version = JSON.parse(fs.readFileSync(path.join(SERVICE_DIR, "package.json"), "utf8")).version;
  assert.deepStrictEqual(JSON.parse(JSON.stringify(res)), { returnValue: true, kernel: "4.4.84-229.kcl4tv.6", appVersion: version, log: "one\na=b" });
  assert.doesNotMatch(ran[0], /reboot/);
  assert.ok(ran[0].indexOf(APP_LOG) !== -1);
});

/* The full report on a phone: the shell part runs here against temp paths and a fake `ip`,
 * with the real report-server.js on a free port for a few seconds. */
function freePort() {
  return new Promise(function (resolve) {
    var s = require("node:net").createServer().listen(0, "127.0.0.1", function () {
      var p = s.address().port;
      s.close(function () { resolve(p); });
    });
  });
}
function get(url) {
  return new Promise(function (resolve, reject) {
    require("node:http").get(url, function (res) {
      var body = "";
      res.setEncoding("utf8");
      res.on("data", function (c) { body += c; });
      res.on("end", function () { resolve({ status: res.statusCode, headers: res.headers, body: body }); });
    }).on("error", reject);
  });
}

test("the full report runs report-tv.sh under the app's summary and serves it behind its token", async function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-share-"));
  var app = path.join(dir, "app");
  h.write(path.join(app, "payload/report/report-tv.sh"), 'echo "PROFILE=webos25-armel-gst124"\necho "<b>&"\n');
  h.exe(path.join(dir, "bin/ip"), 'echo "1.1.1.1 via 192.168.1.1 dev wlan0 src 192.168.1.44 uid 0"');
  var port = await freePort();
  var token = "0123456789abcdef0123456789abcdef";
  var header = "Model: OLED77C51LA\nDTS test: DTS-HD, came back every time";
  var script = h.service.shareReportSteps(token, Buffer.from(header).toString("base64"), process.execPath,
    path.join(SERVICE_DIR, "report-server.js"))
    .split("/media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler").join(app)
    .split("/tmp/dts25-share").join(path.join(dir, "share"))
    .split(" 8799 ").join(" " + port + " ").split(":8799/").join(":" + port + "/")
    .split(" 600000 ").join(" 5000 ");
  var r = h.sh(script, { PATH: path.join(dir, "bin") + ":" + process.env.PATH });
  assert.strictEqual(r.stdout, "URL=http://192.168.1.44:" + port + "/" + token + "\n", r.stderr);
  try {
    var base = "http://127.0.0.1:" + port + "/" + token;
    var pg = await get(base);
    assert.strictEqual(pg.status, 200);
    assert.ok(pg.body.indexOf("Model: OLED77C51LA\nDTS test: DTS-HD, came back every time\n\n==== report-tv.sh ====\n" +
      "PROFILE=webos25-armel-gst124\n&lt;b&gt;&amp;\n</pre>") !== -1, pg.body);
    assert.strictEqual(pg.headers["referrer-policy"], "no-referrer");
    var file = await get(base + "/report.txt");
    assert.strictEqual(file.headers["content-disposition"], 'attachment; filename="dts-enabler-report.txt"');
    assert.match(file.body, /^Model: OLED77C51LA\n[\s\S]*<b>&\n$/);
    assert.strictEqual((await get("http://127.0.0.1:" + port + "/")).status, 404);
    assert.strictEqual((await get("http://127.0.0.1:" + port + "/" + token.replace("0", "1"))).status, 404);
  } finally {
    try { process.kill(Number(fs.readFileSync(path.join(dir, "share/server.pid"), "utf8"))); } catch (e) {}
  }
});

test("the full report says why when the TV has no network address", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-share-"));
  h.exe(path.join(dir, "bin/ip"), "exit 1");
  var script = h.service.shareReportSteps("0123456789abcdef0123456789abcdef", "", process.execPath, "/nonexistent")
    .split("/tmp/dts25-share").join(path.join(dir, "share"));
  var r = h.sh(script, { PATH: path.join(dir, "bin") + ":" + process.env.PATH });
  assert.strictEqual(r.stdout, "ERR=This TV has no network address\n");
});

test("the shareReport method hands the page's text to the shell only as base64", async function () {
  var ran = [];
  var svc = h.loadService({
    __dirname: SERVICE_DIR, process: { execPath: "/usr/bin/node" },
    rootExec: function (cmd) { ran.push(cmd); return Promise.resolve({ stdout: "URL=http://192.168.1.44:8799/abc\n" }); }
  });
  var evil = '"; reboot; echo "$(id)`id`';
  var res = await new Promise(function (resolve) {
    svc.handlers.shareReport({ payload: { header: evil }, respond: resolve });
  });
  assert.deepStrictEqual(JSON.parse(JSON.stringify(res)), { returnValue: true, url: "http://192.168.1.44:8799/abc", minutes: 10 });
  assert.doesNotMatch(ran[0], /reboot|\$\(id\)|`id`/);
  assert.ok(ran[0].indexOf(Buffer.from(evil).toString("base64")) !== -1);
  assert.match(ran[0], / [0-9a-f]{32} 8799 600000 /);
});

test("the report server refuses to start without a proper token", function () {
  var r = require("node:child_process").spawnSync(process.execPath,
    [path.join(SERVICE_DIR, "report-server.js"), os.tmpdir(), "short", "8799", "1000"], { encoding: "utf8" });
  assert.strictEqual(r.status, 2);
});

// A tester's report must show when DTS-HD ran past a tested list.
test("the full report lists the Try anyway markers for an untested LG sink and untested C1 libraries", function () {
  var src = fs.readFileSync(path.join(h.ROOT, "webos25/restore/report-tv.sh"), "utf8");
  var from = src.indexOf("for f in passthrough passthrough-hd");
  var loop = src.slice(from, src.indexOf("\ndone\n", from) + 6);
  var c1 = src.split("\n").filter(function (l) { return l.indexOf('"$D/4.4/try-untested-libs"') !== -1; });
  assert.ok(from !== -1 && c1.length === 1);
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-try-"));
  try {
    var script = ['D="' + dir + '"', loop, c1[0]].join("\n");
    var r = h.sh(script);
    assert.match(r.stdout, /^optin_try-untested-sink=off$/m);
    assert.match(r.stdout, /^optin_try-untested-libs=off$/m);
    h.write(path.join(dir, "try-untested-sink"), "");
    h.write(path.join(dir, "4.4/try-untested-libs"), "");
    r = h.sh(script);
    assert.match(r.stdout, /^optin_try-untested-sink=on$/m);
    assert.match(r.stdout, /^optin_try-untested-libs=on$/m);
  } finally { fs.rmSync(dir, {recursive: true, force: true}); }
  // The same files the app writes.
  assert.ok(h.service.w25PassthroughSteps(true, true, false, true).includes(': > "/var/lib/webosbrew/dts25/try-untested-sink"'));
  assert.ok(h.service.hd44Steps(true, true).includes(': > "/var/lib/webosbrew/dts25/4.4/try-untested-libs"'));
});

// The count came from ps w, which a CX's procps ps answers with its own terminal's processes
// only: 0 in every report, as if LG kept no idle player (#86).
test("the full report lists LG's media players with when each started", function () {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-")));
  try {
    var src = fs.readFileSync(path.join(h.ROOT, "webos25/restore/report-tv.sh"), "utf8");
    var fn = src.slice(src.indexOf("media_players() {"), src.indexOf("bounded media_players"));
    assert.ok(fn.length > 20 && src.indexOf("bounded media_players") !== -1);
    h.write(path.join(r, "proc/uptime"), "300.50 100.00\n");
    h.write(path.join(r, "proc/2491/cmdline"), "/usr/sbin/starfish-media-pipeline\0-s_pool1\0");
    h.write(path.join(r, "proc/2491/stat"), "2491 (starfish-media-) S 1 2491 2491 0 -1 4194560 100 0 0 0 5 3 0 0 20 0 9 0 1234 5000 600 1 1 1 1 1 1 0 0 0 0 0 0 0 17 1 0 0 0 0 0\n");
    h.exe(path.join(r, "bin/pidof"), '[ "$1" = starfish-media-pipeline ] && echo 2491');
    h.exe(path.join(r, "bin/ps"), "exit 0");
    var res = h.sh(fn.split("/proc/").join(r + "/proc/") + "media_players", {PATH: r + "/bin:" + process.env.PATH});
    assert.strictEqual(res.status, 0, res.stderr);
    assert.match(res.stdout, /^now \d{4}-\d\d-\d\d \d\d:\d\d:\d\d, up 300 s\n2491 started 12 s after boot, 288 s ago: \/usr\/sbin\/starfish-media-pipeline -s_pool1 \n$/);
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// A CX tester's first Full-rate play reached their Denon as "PCM 5.1": the graph shows which
// module fed eARC, and the bypass chains printed nothing on a CX (#86).
test("the full report prints LG's audio graph and output state on a kernel 4.4 TV only", function () {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-")));
  try {
    var src = fs.readFileSync(path.join(h.ROOT, "webos25/restore/report-tv.sh"), "utf8");
    var fn = src.slice(src.indexOf("audio_graph() {"), src.indexOf("bounded audio_graph"));
    assert.ok(fn.length > 20 && src.indexOf("bounded audio_graph") !== -1);
    h.write(path.join(r, "proc/aaudio/dot_module_connection"), "digraph {\nmat_enc -> earc_out\n}\n");
    h.write(path.join(r, "proc/lgtv-driver/audio/sndout"), "[SPK] Open=1\n\n[EARC] Codec_type=5\n");
    var run = function (kernel) {
      h.exe(path.join(r, "bin/uname"), 'echo "' + kernel + '"');
      var res = h.sh(fn.split("/proc/").join(r + "/proc/") + "audio_graph", {PATH: r + "/bin:" + process.env.PATH});
      assert.strictEqual(res.status, 0, res.stderr);
      return res.stdout;
    };
    assert.strictEqual(run("4.4.84-219.jcl4tvmr.6"),
      "audio graph:\ndigraph {\nmat_enc -> earc_out\n}\nLG's output state:\n[SPK] Open=1\n\n[EARC] Codec_type=5\n");
    assert.strictEqual(run("5.4.250"), "");
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// The report runs once the tester has left the film, so it prints the plays init_4.4.sh saved
// while they played (#86). A graph like the one before is said once, so a report fits a comment.
test("the full report prints the saved plays, each audio graph only when it changed", function () {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-")));
  try {
    var src = fs.readFileSync(path.join(h.ROOT, "webos25/restore/report-tv.sh"), "utf8");
    var fn = src.slice(src.indexOf("plays() {"), src.indexOf("[ -d /run/dts25/plays ]"));
    assert.ok(fn.length > 20 && src.includes("bounded plays"));
    var dir = path.join(r, "run/dts25/plays");
    h.write(path.join(dir, "0007.txt"), "play 7\n");
    h.write(path.join(dir, "0007.graph"), "es -> earc\n");
    h.write(path.join(dir, "0008.txt"), "play 8\n");
    h.write(path.join(dir, "0008.graph"), "es -> earc\n");
    h.write(path.join(dir, "0009.txt"), "play 9\n");
    h.write(path.join(dir, "0009.graph"), "mat -> earc\n");
    h.write(path.join(dir, "0010.txt"), "play 10\n");
    h.write(path.join(dir, "0010.graph"), "");
    var res = h.sh(fn.split("/run/dts25/").join(r + "/run/dts25/") + "plays");
    assert.strictEqual(res.status, 0, res.stderr);
    assert.strictEqual(res.stdout, "play 7\naudio graph:\nes -> earc\nplay 8\naudio graph: same as the play before\n" +
      "play 9\naudio graph:\nmat -> earc\nplay 10\naudio graph: none\n");
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});
