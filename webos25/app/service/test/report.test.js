"use strict";
/* The Report screen's service call: the kernel, the app version and the newest log lines. */
var test = require("node:test");
var assert = require("node:assert");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var h = require("./helpers.js");

var SERVICE_DIR = path.join(h.ROOT, "webos25/app/service");
var APP_LOG = "$APPBASE/installed/log/dtsenabler.log";

function run(script, dir) {
  return h.sh(script.split("/run/dts25").join(dir + "/run")
    .split("/var/lib/webosbrew").join(dir + "/var").split("/media/developer").join(dir + "/media/developer"), {APPBASE: dir + "/" + h.APP_DIR});
}

test("the report reads the route log first on webOS 25, else the app log", function () {
  var dir = h.tempDir("dts-report-");
  h.write(path.join(dir, h.INSTALLED, "log/dtsenabler.log"), "a1\na2\na3\na4\na5\n");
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
  var dir = h.tempDir("dts-report-");
  h.write(path.join(dir, h.INSTALLED, "log/dtsenabler.log"), "app\n");
  h.write(path.join(dir, h.INSTALLED, "log/hd-4.4.log"), "hd\n");
  var c1 = h.service.reportSteps("webos6-armel-gst116");
  assert.match(run(c1, dir).stdout, /LOG=app\n$/);
  h.write(path.join(dir, h.INSTALLED, "dts25/4.4/enabled"), "");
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
  var dir = h.tempDir("dts-share-");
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
  var dir = h.tempDir("dts-share-");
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
  var c1 = src.split("\n").filter(function (l) { return l.indexOf('"$HD/try-untested-libs"') !== -1; });
  assert.ok(from !== -1 && c1.length === 1);
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-try-"));
  try {
    var script = ['D="' + dir + '"; HD=$D/4.4', loop, c1[0]].join("\n");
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
  assert.ok(h.service.w25PassthroughSteps(true, true, false, true).includes(': > "$W25_HOME/dts25/try-untested-sink"'));
  assert.ok(h.service.hd44Steps(true, true).includes(': > "$DTS_HOME/dts25/4.4/try-untested-libs"'));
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

// Asked for by a CX tester's Full-rate plays that reached their Denon as "PCM 5.1" (#86).
test("the full report prints LG's output state on a kernel 4.4 TV only", function () {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-")));
  try {
    var src = fs.readFileSync(path.join(h.ROOT, "webos25/restore/report-tv.sh"), "utf8");
    var fn = src.slice(src.indexOf("output_state() {"), src.indexOf("bounded output_state"));
    assert.ok(fn.length > 20 && src.indexOf("bounded output_state") !== -1);
    h.write(path.join(r, "proc/lgtv-driver/audio/sndout"), "[SPK] Open=1\n\n[EARC] Codec_type=5\n");
    var run = function (kernel) {
      h.exe(path.join(r, "bin/uname"), 'echo "' + kernel + '"');
      var res = h.sh(fn.split("/proc/").join(r + "/proc/") + "output_state", {PATH: r + "/bin:" + process.env.PATH});
      assert.strictEqual(res.status, 0, res.stderr);
      return res.stdout;
    };
    assert.strictEqual(run("4.4.84-219.jcl4tvmr.6"), "LG's output state:\n[SPK] Open=1\n\n[EARC] Codec_type=5\n");
    assert.strictEqual(run("5.4.250"), "");
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

test("the full report asks the sound driver of an LM21U TV for its decoder, and no other TV's", function () {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-")));
  try {
    var src = fs.readFileSync(path.join(h.ROOT, "webos25/restore/report-tv.sh"), "utf8");
    var at = src.indexOf('*_W21U_*)'), from = src.lastIndexOf("case ", at), part = src.slice(from, src.indexOf("esac", at) + 4);
    h.write(path.join(r, "proc/utopia_mdb/audio"), "");
    h.write(path.join(r, "var/log/legacy-log"), "x [GST][A][PassthroughSink]:first push data\nother\n");
    h.write(path.join(r, "dtsc1/passthrough"), "");
    h.exe(path.join(r, "bin/dmesg"), "echo audio output open failed");
    var run = function (chip) {
      var res = h.sh('set -u; bounded() { "$@"; }; HARDWARE_ID=HE_DTV_' + chip + "_AFADATAA; C1='" + r + "/dtsc1'\n" +
        part.split("/proc/").join(r + "/proc/").split("/var/log/").join(r + "/var/log/"), {PATH: r + "/bin:" + process.env.PATH});
      assert.strictEqual(res.status, 0, res.stderr);
      return res.stdout;
    };
    assert.match(run("W21U"), /optin_c1_passthrough=on\noptin_c1_passthrough-dd=off\naudio_status\nx \[GST\].*first push data\naudio output open failed\n$/);
    assert.strictEqual(run("W21O"), "");
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// TrueHD crackled for whole plays on a C2 while eARC's underflow count stood still (#113). The
// files have the layout a C5 (33.31.68) printed.
test("the full report reads LG's lip-sync counts twice, so one that moves during a play shows", function () {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-")));
  try {
    var src = fs.readFileSync(path.join(h.ROOT, "webos25/restore/report-tv.sh"), "utf8");
    var fn = src.slice(src.indexOf("lipsync_counts() {"), src.indexOf("bounded lipsync_state"));
    assert.ok(fn.length > 20 && src.indexOf("bounded lipsync_state") !== -1);
    var run = function () {
      var res = h.sh(fn.split("/proc/").join(r + "/proc/") + "lipsync_state", {PATH: r + "/bin:" + process.env.PATH});
      assert.strictEqual(res.status, 0, res.stderr);
      return res.stdout;
    };
    assert.strictEqual(run(), "", "a TV without these files");
    var dir = path.join(r, "proc/aaudio/processors/dsp2/lipsync");
    var lstatus = function (bytes, skip, repeat) {
      return "=== lipsync_04230002(69402626) Info \n= Processing byte         : 1024 \n= inbyte/outbyte          : " + bytes + " \n" +
        "= upper bound             : 1 \n---------- Media info ----------\nskip: " + skip + " \nrepeat: " + repeat + " \ndiscontinuity: 0 \nfreerun: 0 \n";
    };
    h.write(path.join(dir, "status"), "name=lipsync\nimpl_num=35\n");
    h.write(path.join(dir, "04230002/prop"), "thread-priority=(int)0\ndrop-output-data=(bool)false\nLipsyncOnOff=(int)1\nupperbound=(int)1\n" +
      "lowerbound=(int)150\nfreerunupperbound=(int)5000\ncount_transition=(int)2\nstate=(int)1\nseamless-mode=(bool)false\n");
    h.write(path.join(dir, "04230002/lstatus"), lstatus("4096/4096", 7, 0));
    h.write(path.join(r, "next"), lstatus("9216/8192", 19, 3));
    h.write(path.join(r, "proc/lgtv-driver/audio/sndout"), "[ARC]\nUnderflow=5\n\n[EARC]\nOpen=1\nUnderflow=62081\n\n[HP]\nUnderflow=491\n");
    h.exe(path.join(r, "bin/sleep"), 'cp "' + r + '/next" "' + dir + '/04230002/lstatus"');
    assert.strictEqual(run(), [
      "LG's lip-sync, counts read twice 2 s apart:",
      "lipsync_04230002: drop-output-data=false LipsyncOnOff=1 upperbound=1 lowerbound=150 count_transition=2 state=1 ",
      "first lipsync_04230002: inbyte/outbyte:4096/4096 skip:7 repeat:0 discontinuity:0 freerun:0 ",
      "first [EARC] Underflow=62081",
      "second lipsync_04230002: inbyte/outbyte:9216/8192 skip:19 repeat:3 discontinuity:0 freerun:0 ",
      "second [EARC] Underflow=62081",
      ""
    ].join("\n"));
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// Kept by init_4.4.sh on a CX only (#86).
test("the full report prints earc_route's counters from the plays, and nothing on a TV that keeps none", function () {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-")));
  try {
    var line = fs.readFileSync(path.join(h.ROOT, "webos25/restore/report-tv.sh"), "utf8").split("\n")
      .filter(function (l) { return l.indexOf("[ -f /run/dts25/earc-route.log ]") === 0; });
    assert.strictEqual(line.length, 1);
    var run = function () { return h.sh(line[0].split("/run/dts25/").join(r + "/")).stdout; };
    assert.strictEqual(run(), "");
    h.write(path.join(r, "earc-route.log"), "10:00:00 lease=1 overrides=4 \n");
    assert.strictEqual(run(), "earc_route during plays:\n10:00:00 lease=1 overrides=4 \n");
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// A C2 broke the picture with FEL on, and nothing in the report said how (#111).
test("the full report shows what LG's video decoder logged, with its errors and warnings counted", function () {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-")));
  try {
    var src = fs.readFileSync(path.join(h.ROOT, "webos25/restore/report-tv.sh"), "utf8");
    var fn = src.slice(src.indexOf("video_log() {"), src.indexOf('echo "Video decoder log'));
    assert.ok(fn.length > 20 && src.indexOf("bounded video_log") !== -1);
    var kept = [
      "[ 10.1] vmcu: [ 0.1]     vdec NOT  (029)               init_codec 3547: vdec:506d8000, ch0,hevc,dovi,dovi_bl,tiled,4k_cont,shvc_el res 3840x2160",
      "[ 10.2] vmcu: [ 0.2]     vdec NOT  (033)          display_picture 1847: vdec:506d8000, 0(0), res 1920x1080, fr 24000/1001",
      "[ 11.2] vmcu: [ 1.2]    vdisp NOT *(033)                  monitor 1839: [VDISP0] 3840x2160p23.97,q1,m15,d0,n0,f0,o17"
    ];
    var error = "[ 12.0] vmcu: [ 2.0] vpu_vcore ERR  (043)            _InsertNewDpb   40: dpb_base[19] 0x683a9000";
    var warning = "[ 12.5] vmcu: [ 2.5] vx_codec WAR  (043)        derive_dpb_params  491: dpb_max_dec_pic_buffering(16) over MaxDpbSize(6)";
    var close = "[ 13.0] vmcu: [ 3.0]    vdisp NOT  (031)     vdisp_close_instance 1306: [VDISP0] close vdisp:50731000, out 279, drop 0";
    var log = kept.concat(["[ 11.5] vmcu: read command..", "[ 11.6] demod ERR  (1) not the decoder",
      "[ 11.7] vmcu: [ 1.7]      ves WAR  (026)      ves_cpb_update_rptr  303: [VES0] overread - read:0xABA64E read_next:0xAB6FDC"]);
    for (var i = 0; i < 30; i++) log.push(error);
    for (i = 0; i < 20; i++) log.push(warning);
    h.write(path.join(r, "log"), log.concat(close).join("\n") + "\n");
    h.exe(path.join(r, "bin/dmesg"), 'cat "' + r + '/log"');
    var res = h.sh(fn + "video_log", {PATH: r + "/bin:" + process.env.PATH});
    assert.strictEqual(res.status, 0, res.stderr);
    assert.deepStrictEqual(res.stdout.trim().split("\n"),
      kept.concat(Array(12).fill(error), Array(12).fill(warning), close, "decoder errors: 30, warnings: 20"));
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// The C1 has its own FEL switch, and whether a film can play depends on its decoder's setting.
test("the full report says for a C1 whether Full Dolby Vision is on, and why not", function () {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-report-")));
  try {
    var src = fs.readFileSync(path.join(h.ROOT, "webos25/restore/report-tv.sh"), "utf8");
    var from = src.indexOf('if [ "$GST_MM" = 1.16 ]; then\n'), md5s = src.indexOf('for f in "$H"/demux25/*.so');
    assert.ok(from !== -1 && md5s !== -1);
    var script = [src.slice(src.indexOf("hash_of() {"), src.indexOf('echo "=== dts_restore_plus TV report')),
      src.slice(md5s, src.indexOf("\ndone\n", md5s) + 6), src.slice(from, src.indexOf("\necho \"FEL log:\"", from) + 1)].join("\n")
      .replace(/(^|[\s"(])\/(proc\/lx|proc\/cpuinfo|proc\/\$p|run|sys|lib|var|tmp\/dts)/g, function (m, before, dir) { return before + r + "/" + dir; });
    h.exe(path.join(r, "bin/sha256sum"), 'echo "25564df1  $1"');
    h.exe(path.join(r, "bin/md5sum"), 'echo "0a1b  $1"');
    var run = function (mm) {
      var res = h.sh("set -u; H=" + r + "/none; GST_MM=" + mm + "; I=" + r + "/installed\n" + src.slice(src.indexOf("ours() {"), src.indexOf("\necho \"hook_gate_version")).replace(/ \/var|"\/var/g, function (s) { return s[0] + r + "/var"; }) + "\n" + script, {PATH: r + "/bin:" + process.env.PATH});
      assert.strictEqual(res.status, 0, res.stderr);
      return res.stdout;
    };
    h.write(path.join(r, "proc/cpuinfo"), "processor : 0\nFeatures\t: half thumb aes pmull sha1 crc32\n");
    assert.strictEqual(run("1.14"), "nettle_sha256=25564df1\noptin_c1_https=off\nhttps_live=no\nHTTPS log:\ncpu_crypto=aes pmull \nFEL, Profile 7 and HTTPS at boot:\n", "a CX");
    assert.strictEqual(run("1.18"), "", "a C2");
    assert.match(run("1.16"), /^optin_c1_dv-fel=off\np7_live=no\nfel_buffers=absent\nvdec_lite_model=unreadable\nvdec_bin_sha256=25564df1\nnettle_sha256=25564df1\noptin_c1_https=off\nhttps_live=no\nHTTPS log:\n/m);
    h.write(path.join(r, "installed/dtsc1/dv-fel"), "");
    h.write(path.join(r, "installed/cx/fel/libgstdovifel.so"), "fel");
    h.write(path.join(r, "run/dts25/p7-dv"), "");
    h.write(path.join(r, "run/dts25/fel"), "4\n");
    h.write(path.join(r, "sys/module/fwload_vdec/parameters/vdec_lite_model"), "N\n");
    h.write(path.join(r, "tmp/dtsenabler.log"), "[dts_restore] other\n[dts_restore] FEL off: unrecognized vdec.bin (00)\n[dts_restore] HTTPS on: x\n");
    // Two players: the first has our libnettle loaded, the second no libnettle at all.
    h.write(path.join(r, "installed/dtsc1/https"), "");
    h.write(path.join(r, "installed/cx/https/libgstsoup.so"), "soup");
    h.write(path.join(r, "run/dts25/https-on"), "");
    h.write(path.join(r, "run/dts25/https.log"), "7 fast libnettle loaded\n");
    h.exe(path.join(r, "bin/pidof"), "echo 7 8");
    h.write(path.join(r, "proc/7/maps"), "a0-b0 r-xp 0 00:0f 1 /usr/lib/libgnutls.so.28\nb0-c0 r-xp 0 00:0f 2 /run/dts25/https/libnettle.so.4\nc0-d0 rw-p 0 00:0f 2 /run/dts25/https/libnettle.so.4\n");
    h.write(path.join(r, "proc/8/maps"), "a0-b0 r-xp 0 00:0f 1 /usr/lib/libc.so.6\n");
    h.write(path.join(r, "proc/lxvdec/last_created/status"), "3840x2160p23.97\n");
    var out = run("1.16");
    assert.match(out, /^fel\/libgstdovifel\.so\.md5=0a1b\nhttps\/libgstsoup\.so\.md5=0a1b\noptin_c1_dv-fel=on\np7_live=yes\nfel_buffers=4\nvdec_lite_model=N$/m);
    assert.match(out, /^optin_c1_https=on\nhttps_live=yes\nHTTPS log:\n7 fast libnettle loaded\nplayer 7: \/run\/dts25\/https\/libnettle\.so\.4 \nplayer 8: \ncpu_crypto=aes pmull $/m);
    assert.match(out, /^FEL, Profile 7 and HTTPS at boot:\n\[dts_restore\] FEL off: unrecognized vdec\.bin \(00\)\n\[dts_restore\] HTTPS on: x\n/m);
    assert.match(out, /^3840x2160p23\.97$/m);
    assert.doesNotMatch(out, /other/);
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});
