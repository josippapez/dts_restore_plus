"use strict";
/* The test clips aren't in the package: get-clip.js gets one the first time something needs it.
 * The helper runs against a local server here, the service's getClip against a stand-in for it. */
var test = require("node:test");
var assert = require("node:assert/strict");
var crypto = require("node:crypto");
var fs = require("node:fs");
var http = require("node:http");
var path = require("node:path");
var spawnSync = require("node:child_process").spawnSync;
var h = require("./helpers.js");

var SERVICE_DIR = path.join(h.ROOT, "webos25/app/service");
var helper = require("../get-clip.js");
var clips = require("../lib/clips.js");

var BODY = crypto.randomBytes(300000);
var CLIP = { file: "clip.mp4", size: BODY.length, sha256: crypto.createHash("sha256").update(BODY).digest("hex") };

/* handler answers every request. Returns the options that send getClip there, and what was asked for. */
async function serve(t, handler) {
  var asked = [];
  var server = http.createServer(function (req, res) { asked.push(req.url); handler(req, res); });
  await new Promise(function (done) { server.listen(0, "127.0.0.1", done); });
  t.after(function () { server.closeAllConnections(); server.close(); });
  return { asked: asked, opts: { base: "http://127.0.0.1:" + server.address().port + "/", get: http.get,
    allowed: function (u) { return u.hostname === "127.0.0.1"; }, stallMs: 400, limitMs: 5000 } };
}
async function refused(dir, opts, why) {
  await assert.rejects(helper.getClip(dir, CLIP, opts), { message: why });
  assert.deepEqual(fs.readdirSync(dir), [], "nothing is left behind");
}

test("a clip arrives through GitHub's redirect, whole and readable for the page", async function (t) {
  var dir = h.tempDir("dts-clip-");
  // The second answer takes longer than a stall, but never stops for that long.
  var s = await serve(t, function (req, res) {
    if (req.url === "/clip.mp4") { res.writeHead(302, { Location: "/store/1?sig=a%2Fb" }); res.end(); return; }
    res.writeHead(200, { "Content-Length": BODY.length });
    var at = 0;
    (function next() {
      res.write(BODY.subarray(at, at += 50000));
      if (at < BODY.length) setTimeout(next, 150); else res.end();
    })();
  });
  await helper.getClip(dir, CLIP, s.opts);
  assert.deepEqual(s.asked, ["/clip.mp4", "/store/1?sig=a%2Fb"]);
  assert.deepEqual(fs.readdirSync(dir), ["clip.mp4"]);
  assert.ok(fs.readFileSync(path.join(dir, "clip.mp4")).equals(BODY));
  assert.equal(fs.statSync(path.join(dir, "clip.mp4")).mode & 0o777, 0o644);

  await helper.getClip(dir, CLIP, s.opts);
  assert.equal(s.asked.length, 2, "one that is there isn't downloaded again");
  fs.writeFileSync(path.join(dir, "clip.mp4"), Buffer.alloc(BODY.length));
  await helper.getClip(dir, CLIP, s.opts);
  assert.ok(fs.readFileSync(path.join(dir, "clip.mp4")).equals(BODY), "a damaged one is");
});

test("a download that isn't the clip never gets its name", async function (t) {
  var other = Buffer.from(BODY);
  other[1000] ^= 1;
  var bodies = { "same size": other, "too short": BODY.subarray(1), "too long": Buffer.concat([BODY, BODY]) };
  for (var name of Object.keys(bodies)) {
    var s = await serve(t, function (req, res) { res.end(bodies[name]); });
    await refused(h.tempDir("dts-clip-"), s.opts, "The download arrived damaged.");
  }
});

test("a download that hangs, crawls or breaks off ends with the reason", async function (t) {
  function start(res) { res.writeHead(200, { "Content-Length": BODY.length }); res.write(BODY.subarray(0, 1000)); }
  var hangs = await serve(t, function (req, res) { start(res); });
  await refused(h.tempDir("dts-clip-"), hangs.opts, "The connection stopped.");

  var crawls = await serve(t, function (req, res) {
    start(res);
    var timer = setInterval(function () { res.write("x"); }, 50);
    res.on("close", function () { clearInterval(timer); });
  });
  await refused(h.tempDir("dts-clip-"), Object.assign(crawls.opts, { limitMs: 700 }), "The download took too long.");

  var breaks = await serve(t, function (req, res) { start(res); setTimeout(function () { res.destroy(); }, 50); });
  await refused(h.tempDir("dts-clip-"), breaks.opts, "The connection broke off.");
});

test("no clip, no server and no place to save it each say so", async function (t) {
  var missing = await serve(t, function (req, res) { res.writeHead(404); res.end("Not Found"); });
  await refused(h.tempDir("dts-clip-"), missing.opts, "GitHub answered with error 404.");
  await refused(h.tempDir("dts-clip-"), Object.assign({}, missing.opts, { base: "http://127.0.0.1:1/" }),
    "The TV can't reach GitHub (ECONNREFUSED).");
  var full = await serve(t, function (req, res) { res.end(BODY); });
  await assert.rejects(helper.getClip("/nonexistent/dir", CLIP, full.opts), { message: "The TV can't save it (ENOENT)." });
});

test("only GitHub's own hosts are asked, over https, also after a redirect", async function (t) {
  ["https://github.com/a", "https://release-assets.githubusercontent.com/a?b=c", "https://objects.githubusercontent.com/a"]
    .forEach(function (u) { assert.equal(helper.allowed(new URL(u)), true, u); });
  ["http://github.com/a", "https://github.com.evil.example/a", "https://evilgithub.com/a", "https://192.168.1.1/a", "file:///etc/passwd"]
    .forEach(function (u) { assert.equal(helper.allowed(new URL(u)), false, u); });

  var other = await serve(t, function (req, res) { res.end(BODY); });
  var s = await serve(t, function (req, res) {
    res.writeHead(302, { Location: other.opts.base.replace("127.0.0.1", "localhost") + "clip.mp4" });
    res.end();
  });
  await refused(h.tempDir("dts-clip-"), s.opts, "GitHub sent the TV to an address the app doesn't trust.");
  assert.deepEqual(other.asked, []);
  var loop = await serve(t, function (req, res) { res.writeHead(302, { Location: "/again" }); res.end(); });
  await refused(h.tempDir("dts-clip-"), loop.opts, "GitHub sent the TV to an address the app doesn't trust.");
});

test("the helper runs as a program: a clip that is there is OK without the internet", function () {
  var dir = h.tempDir("dts-clip-"), name = clips.CLIPS.truehd.file;
  fs.copyFileSync(path.join(h.ROOT, "webos25/restore/testfiles", name), path.join(dir, name));
  var r = spawnSync(process.execPath, [path.join(SERVICE_DIR, "get-clip.js"), dir, "truehd"], { encoding: "utf8", timeout: 20000 });
  assert.equal(r.stdout, "OK\n", r.stderr);
});

test("the table, the page and the self-test name the originals in restore/testfiles", function () {
  var src = fs.readFileSync(path.join(SERVICE_DIR, "../js/screens.js"), "utf8");
  var page = new Function(/^var TEST_FILES = \{[\s\S]*?\n\};$/m.exec(src)[0] + " return TEST_FILES;")();
  var cases = require("../lib/self-test.js").TEST_CASES;
  assert.deepEqual(Object.keys(page), Object.keys(clips.CLIPS));
  assert.deepEqual(cases.map(function (c) { return c.key; }), Object.keys(clips.CLIPS));
  Object.keys(clips.CLIPS).forEach(function (key, i) {
    var c = clips.CLIPS[key], original = fs.readFileSync(path.join(h.ROOT, "webos25/restore/testfiles", c.file));
    assert.equal(original.length, c.size, key);
    assert.equal(crypto.createHash("sha256").update(original).digest("hex"), c.sha256, key);
    assert.deepEqual(page[key], { src: "payload/testfiles/" + c.file, size: c.size });
    assert.equal(cases[i].file, c.file);
  });
  assert.equal(require("../lib/ab-preview.js").AB_SAMPLE, clips.CLIPS.mp4.file);
});

test("no clip is in the package, also not one that lies in the payload folder", function () {
  var git = spawnSync("git", ["ls-files", "webos25/app"], { cwd: h.ROOT, encoding: "utf8" });
  assert.deepEqual(git.stdout.split("\n").filter(function (f) { return /\.(mp4|mkv|ts|m2ts)$/.test(f); }), []);
  // ares-package puts a backslash in front of a pattern, so only one that starts with * matches a folder.
  var scripts = JSON.parse(fs.readFileSync(path.join(h.ROOT, "packaging/webos-cli/package.json"), "utf8")).scripts;
  assert.match(scripts.package, / --app-exclude '\*payload\/testfiles' /);
  var ignored = spawnSync("git", ["check-ignore", "webos25/app/payload/testfiles/DTS-in-mp4.mp4"], { cwd: h.ROOT, encoding: "utf8" });
  assert.equal(ignored.status, 0, "git ignores it as well");
});

test("a clip that isn't on the TV counts neither way in the self-test", async function () {
  async function result(profile, stdout) {
    var svc = h.loadService({ detectProfile: function () { return Promise.resolve({ profile: profile, probes: {} }); },
      rootExec: function () { return Promise.resolve({ stdout: stdout, stderr: "" }); } });
    var r = await new Promise(function (resolve) { svc.handlers.test({ payload: {}, respond: resolve }); });
    return [r.pass, r.summary];
  }
  var W25 = "webos25-armel-gst124", none = "The test clips aren't on the TV yet.";
  assert.deepEqual(await result(W25, "mp4=PASS:200000\nts=MISSING:0\nm2ts=MISSING:0\ntruehd=PASS:200000\n"),
    [true, "Every sample decoded — DTS and TrueHD are both working."]);
  assert.deepEqual(await result(W25, "mp4=PASS:200000\nts=FAIL:44\nm2ts=MISSING:0\ntruehd=PASS:200000\n"),
    [false, "Some samples failed to decode — patch not fully active."]);
  assert.deepEqual(await result(W25, "mp4=MISSING:0\nts=MISSING:0\nm2ts=MISSING:0\ntruehd=MISSING:0\n"), [false, none]);
  assert.deepEqual(await result(h.C.C2, "mp4=PASS:200000\n"), [true, "mp4=PASS"]);
  assert.deepEqual(await result(h.C.C2, "mp4=MISSING:0\n"), [false, none]);
});

// ran collects the scripts. answer: what the root shell prints, or a promise of it.
function clipService(ran, answer) {
  return h.loadService({ __dirname: SERVICE_DIR, process: { execPath: "/usr/bin/node" },
    rootExec: function (cmd) { ran.push(cmd); return Promise.resolve(answer).then(function (out) { return { stdout: out }; }); } });
}
function ask(svc, payload) {
  return new Promise(function (resolve) {
    svc.handlers.getClip({ payload: payload, respond: function (r) { resolve(JSON.parse(JSON.stringify(r))); } });
  });
}

test("getClip only takes a name from the table, so no text of the page reaches the shell", async function () {
  var ran = [], svc = clipService(ran, "OK\n");
  for (var clip of ["mp4; reboot", "$(reboot)", "../../x", "constructor", "__proto__", "", null, undefined, 7]) {
    assert.deepEqual(await ask(svc, { clip: clip }), { returnValue: false, errorText: "No such test clip." }, String(clip));
  }
  assert.deepEqual(await ask(svc, undefined), { returnValue: false, errorText: "No such test clip." });
  assert.deepEqual(ran, []);
  assert.deepEqual(await ask(svc, { clip: "m2ts" }), { returnValue: true });
  assert.equal(ran.length, 1);
});

test("getClip makes the folder and starts the helper on it", async function () {
  var ran = [], app = h.tempDir("dts-clip-app-");
  await ask(clipService(ran, "OK\n"), { clip: "ts" });
  fs.mkdirSync(path.join(app, "payload"));
  h.exe(path.join(app, "node"), 'printf "%s|" "$@"');
  var r = h.sh(ran[0].split("/media/developer/apps/usr/palm/applications/" + "io.github.josippapez.dtsenabler").join(app)
    .split("/usr/bin/node").join(path.join(app, "node")));
  assert.equal(r.stdout, [path.join(SERVICE_DIR, "get-clip.js"), app + "/payload/testfiles", "ts"].join("|") + "|", r.stderr);
  assert.equal(fs.statSync(path.join(app, "payload/testfiles")).mode & 0o777, 0o755);
});

test("getClip passes on why it failed, and works again after that", async function () {
  var ran = [];
  assert.deepEqual(await ask(clipService(ran, "ERR=The connection stopped.\n"), { clip: "mp4" }),
    { returnValue: false, errorText: "The connection stopped." });
  assert.deepEqual(await ask(clipService(ran, "Segmentation fault\n"), { clip: "mp4" }),
    { returnValue: false, errorText: "The download didn't finish." });
  var svc = h.loadService({ __dirname: SERVICE_DIR, process: { execPath: "/usr/bin/node" },
    rootExec: function () { return ran.length++ < 3 ? Promise.reject({ errorText: "exec call failed" }) : Promise.resolve({ stdout: "OK\n" }); } });
  assert.deepEqual(await ask(svc, { clip: "mp4" }), { returnValue: false, errorText: "exec call failed" });
  assert.deepEqual(await ask(svc, { clip: "mp4" }), { returnValue: true });
});

test("a second ask for a clip waits for the download that is running", async function () {
  var ran = [], finish;
  var svc = clipService(ran, new Promise(function (resolve) { finish = resolve; }));
  var asks = [ask(svc, { clip: "mp4" }), ask(svc, { clip: "mp4" }), ask(svc, { clip: "truehd" })];
  assert.equal(ran.length, 2, "one for each clip");
  finish("OK\n");
  assert.deepEqual(await Promise.all(asks), [{ returnValue: true }, { returnValue: true }, { returnValue: true }]);
  await ask(svc, { clip: "mp4" });
  assert.equal(ran.length, 3);
});
