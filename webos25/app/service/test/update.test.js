"use strict";
/* The update check and the one-press update: what checkUpdate offers, and that
 * installUpdate (which makes the Homebrew Channel install as root) takes nothing else. */
var test = require("node:test");
var assert = require("node:assert");
var fs = require("node:fs");
var path = require("node:path");
var h = require("./helpers.js");

var SERVICE_DIR = path.join(h.ROOT, "webos25/app/service");
var CURRENT = JSON.parse(fs.readFileSync(path.join(SERVICE_DIR, "package.json"), "utf8")).version;
var APP_ID = "io.github.josippapez.dtsenabler";
var SHA = "66d1" + "a".repeat(60);
var BASE = "https://github.com/josippapez/dts_restore_plus/releases/download/webos25-";

function manifest(version, extra) {
  return JSON.stringify(Object.assign({ id: APP_ID, version: version, ipkUrl: APP_ID + "_" + version + "_all.ipk",
    ipkSize: 38281182, ipkHash: { sha256: SHA } }, extra || {}));
}
// body: what the manifest fetch answers (an Error rejects). installs collects each install started.
function load(body, installs) {
  return h.loadService({
    __dirname: SERVICE_DIR,
    httpsGetText: function () { return body instanceof Error ? Promise.reject(body) : Promise.resolve(body); },
    hbcInstall: function (args, onMsg) { (installs || []).push({ args: args, onMsg: onMsg }); }
  });
}
function call(svc, name, payload) {
  return new Promise(function (resolve) {
    svc.handlers[name]({ payload: payload || {}, respond: function (r) { resolve(JSON.parse(JSON.stringify(r))); } });
  });
}

test("versions compare number by number", function () {
  var cmp = h.service.compareVersions;
  assert.strictEqual(cmp("2.93.2", "2.92.0"), 1);
  assert.strictEqual(cmp("2.92.0", "2.93.2"), -1);
  assert.strictEqual(cmp("2.93.10", "2.93.2"), 1);
  assert.strictEqual(cmp("2.93.2", "2.93.2"), 0);
  assert.strictEqual(cmp("2.93", "2.93.0"), 0);
});

test("a newer release is offered with a tag-pinned asset URL and its hash", async function () {
  var res = await call(load(manifest("99.0.1")), "checkUpdate");
  assert.deepStrictEqual(res, { returnValue: true, latest: "99.0.1", current: CURRENT, newer: true,
    ipkUrl: BASE + "99.0.1/" + APP_ID + "_99.0.1_all.ipk", ipkHash: SHA });
});

test("the same or an older release is not newer and offers nothing to install", async function () {
  var same = await call(load(manifest(CURRENT)), "checkUpdate");
  assert.deepStrictEqual(same, { returnValue: true, latest: CURRENT, current: CURRENT, newer: false });
  var older = await call(load(manifest("1.0.0")), "checkUpdate");
  assert.strictEqual(older.newer, false);
  assert.strictEqual(older.ipkUrl, undefined);
});

test("offline or a bad manifest fails quietly with returnValue false", async function () {
  assert.strictEqual((await call(load(new Error("timed out")), "checkUpdate")).returnValue, false);
  assert.strictEqual((await call(load("not json"), "checkUpdate")).returnValue, false);
  assert.strictEqual((await call(load(manifest("99.0.1", { id: "evil.app" })), "checkUpdate")).returnValue, false);
  assert.strictEqual((await call(load(manifest("99.0.1", { ipkUrl: "https://evil.example/x.ipk" })), "checkUpdate")).returnValue, false);
  assert.strictEqual((await call(load(manifest("99.0.1", { ipkHash: { sha256: "zz" } })), "checkUpdate")).returnValue, false);
});

test("installUpdate refuses any URL or hash the manifest does not offer", async function () {
  var installs = [];
  var svc = load(manifest("99.0.1"), installs);
  var offered = { ipkUrl: BASE + "99.0.1/" + APP_ID + "_99.0.1_all.ipk", ipkHash: SHA };
  assert.strictEqual((await call(svc, "installUpdate", { ipkUrl: "https://evil.example/a.ipk", ipkHash: SHA })).returnValue, false);
  assert.strictEqual((await call(svc, "installUpdate", { ipkUrl: offered.ipkUrl, ipkHash: "0".repeat(64) })).returnValue, false);
  assert.strictEqual((await call(svc, "installUpdate", {})).returnValue, false);
  assert.strictEqual(installs.length, 0);
  assert.strictEqual((await call(svc, "installUpdate", offered)).returnValue, true);
  assert.strictEqual(installs.length, 1);
  assert.deepStrictEqual([installs[0].args.ipkUrl, installs[0].args.ipkHash], [offered.ipkUrl, offered.ipkHash]);
});

test("installUpdate works in a fresh service that never ran checkUpdate (webOS stops the service between calls)", async function () {
  var installs = [];
  var offered = await call(load(manifest("99.0.1")), "checkUpdate");
  var res = await call(load(manifest("99.0.1"), installs), "installUpdate", { ipkUrl: offered.ipkUrl, ipkHash: offered.ipkHash });
  assert.strictEqual(res.returnValue, true);
  assert.strictEqual(installs.length, 1);
});

test("installUpdate refuses when the manifest no longer offers a newer version", async function () {
  var installs = [];
  var offered = await call(load(manifest("99.0.1")), "checkUpdate");
  var res = await call(load(manifest(CURRENT), installs), "installUpdate", { ipkUrl: offered.ipkUrl, ipkHash: offered.ipkHash });
  assert.strictEqual(res.returnValue, false);
  assert.strictEqual(installs.length, 0);
});

test("updateStatus follows what the Homebrew Channel reports, and a second install waits", async function () {
  var installs = [];
  var svc = load(manifest("99.0.1"), installs);
  var offered = await call(svc, "checkUpdate");
  var ask = { ipkUrl: offered.ipkUrl, ipkHash: offered.ipkHash };
  await call(svc, "installUpdate", ask);
  installs[0].onMsg({ statusText: "Downloading…", progress: 42 });
  var st = await call(svc, "updateStatus");
  assert.deepStrictEqual([st.running, st.statusText, st.progress], [true, "Downloading…", 42]);
  assert.strictEqual((await call(svc, "installUpdate", ask)).returnValue, false, "already running");
  installs[0].onMsg({ returnValue: false, errorText: "Invalid file checksum" });
  st = await call(svc, "updateStatus");
  assert.deepStrictEqual([st.running, st.failed, st.errorText], [false, true, "Invalid file checksum"]);
  assert.strictEqual((await call(svc, "installUpdate", ask)).returnValue, true, "retry after a failure");
  installs[1].onMsg({ statusText: "Finished.", finished: true });
  assert.strictEqual((await call(svc, "updateStatus")).finished, true);
});

/* ---- Finishing an update ---- */
// Runs the helper an install leaves behind, with a TV whose answers to luna-send come from `answers`, one per call and method.
// The last one of a method answers from then on. Returns what it called, once the last expected call is there.
async function helper(command, answers, last) {
  var dir = fs.mkdtempSync(path.join(require("node:os").tmpdir(), "finish-")), log = path.join(dir, "calls");
  h.exe(path.join(dir, "sleep"), "exit 0");
  h.exe(path.join(dir, "setsid"), 'exec "$@"');
  h.exe(path.join(dir, "luna-send"), [
    'for a; do case "$a" in luna://*) U=$a;; {*) P=$a;; esac; done; M=${U##*/}',
    'echo "$U $P" >> "' + log + '"',
    'n=$(cat "' + dir + '/$M.n" 2>/dev/null || echo 1); [ -f "' + dir + '/$M.$((n + 1))" ] && echo $((n + 1)) > "' + dir + '/$M.n"',
    'cat "' + dir + '/$M.$n" 2>/dev/null'].join("\n"));
  Object.keys(answers).forEach(function (m) { answers[m].forEach(function (a, i) { fs.writeFileSync(path.join(dir, m + "." + (i + 1)), a); }); });
  function pause(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }
  function calls() { return fs.existsSync(log) ? fs.readFileSync(log, "utf8").trim().split("\n") : []; }
  try {
    assert.strictEqual(h.sh(command, { PATH: dir + ":" + process.env.PATH }).stdout, "", "the exec call isn't held up");
    for (var i = 0; i < 200 && !last.test(calls().pop()); i++) await pause(25);
    await pause(200);   // a call too many comes right after
    return calls();
  } finally { h.rmTree(dir); }
}
function info(version) { return '{"appInfo":{"id":"' + APP_ID + '","version":"' + version + '"},"returnValue":true}'; }

test("an update leaves a helper that finishes it once the TV has the new version", async function () {
  var ran = [], installs = [];
  var svc = h.loadService({ __dirname: SERVICE_DIR, httpsGetText: function () { return Promise.resolve(manifest("99.0.1")); },
    rootExec: function (c) { ran.push(c); assert.strictEqual(installs.length, 0, "before the install, which kills the service"); return Promise.reject({ errorText: "no exec" }); },
    hbcInstall: function (a) { installs.push(a); } });
  assert.strictEqual((await call(svc, "installUpdate", { ipkUrl: "https://evil.example/a.ipk", ipkHash: SHA })).returnValue, false);
  assert.strictEqual(ran.length, 0, "a refused update leaves nothing behind");
  var offer = await call(svc, "checkUpdate");
  assert.strictEqual((await call(svc, "installUpdate", { ipkUrl: offer.ipkUrl, ipkHash: offer.ipkHash })).returnValue, true);
  assert.deepStrictEqual([ran.length, installs.length], [1, 1], "the install goes on without the helper too");

  // The TV names the old version, then none while the package is replaced. The new service isn't on the bus at first.
  var FINISH = "luna://" + APP_ID + ".service/finishUpdate {}", INFO = 'luna://com.webos.applicationManager/getAppInfo {"id":"' + APP_ID + '"}';
  var calls = await helper(ran[0], { getAppInfo: [info(CURRENT), '{"returnValue":false,"errorText":"Cannot find"}', info("99.0.1")],
    finishUpdate: ["", '{"returnValue":true,"finished":true}'] }, /createToast/);
  assert.deepStrictEqual(calls, [INFO, INFO, INFO, FINISH, FINISH, "luna://com.webos.notification/createToast " +
    '{"sourceId":"' + APP_ID + '","message":"DTS Enabler 99.0.1 is in use now"}']);
  // DTS is off, or the app was opened first: nothing to say.
  calls = await helper(ran[0], { getAppInfo: [info("99.0.1")], finishUpdate: ['{"returnValue":true,"finished":false}'] }, /finishUpdate/);
  assert.deepStrictEqual(calls, [INFO, FINISH]);
  // Enable said no: the app asks for Apply, a second try right after wouldn't help.
  calls = await helper(ran[0], { getAppInfo: [info("99.0.1")], finishUpdate: ['{"returnValue":false,"finished":false,"errorText":"No room"}'] }, /finishUpdate/);
  assert.deepStrictEqual(calls, [INFO, FINISH]);
});

test("a test version is finished the same way", async function () {
  var ran = [];
  var svc = h.loadService({ __dirname: SERVICE_DIR, httpsGetText: function () { return Promise.resolve(JSON.stringify([release("test-a-1", "99.0.901")])); },
    rootExec: function (c) { ran.push(c); return Promise.resolve({ stdout: "" }); }, hbcInstall: function () {} });
  var item = offered("test-a-1", "99.0.901");
  assert.strictEqual((await call(svc, "installTestVersion", { ipkUrl: item.ipkUrl, ipkHash: item.ipkHash })).returnValue, true);
  assert.match(ran[0], /finishUpdate/);
  assert.ok(ran[0].indexOf("99.0.901") < 0, "nothing from the network goes into a root command");
});

// The status of a C1 whose app was updated, and how often Enable ran.
function updated(over, enable) {
  over = over || {};
  var s = { enables: 0, stale: true };
  s.svc = h.loadService({
    detectProfile: function () { return Promise.resolve({ profile: "webos6-armel-gst116", probes: {} }); },
    compatVerdict: function () { return { verdict: over.verdict || "verified", canForce: false }; },
    hookStaleness: function () { return { hookStale: false, hookNewer: !!over.hookNewer }; },
    payloadStaleness: function () { return s.stale ? { payloadStale: true, payloadStaleFiles: ["libgstdovifel.so"], payloadStaleReason: "" } : null; },
    cxStatusProbe: function () { return "PROBE"; },
    cxEnable: function () { return "ENABLE"; },
    rootExec: function (c) {
      if (c === "PROBE") return Promise.resolve({ stdout: over.off ? "HOOK=0\n" : "HOOK=1\nMOUNTS=4\nRANK=290\n" });
      if (!/ENABLE$/.test(c)) return Promise.resolve({ stdout: "" });   // the service's own log
      s.enables++;
      return new Promise(function (r) { setTimeout(r, 30); }).then(function () {
        if (enable) return enable();
        s.stale = false;
        return { stdout: "OK\n", stderr: "" };
      });
    }
  });
  return s;
}

test("finishUpdate runs Enable once, also when the app and the helper ask at the same time", async function () {
  var s = updated();
  assert.strictEqual((await call(s.svc, "status")).updateWaiting, true);
  var both = await Promise.all([call(s.svc, "finishUpdate"), call(s.svc, "finishUpdate")]);
  assert.deepStrictEqual(both.map(function (r) { return [r.returnValue, r.finished]; }), [[true, true], [true, false]]);
  assert.strictEqual(s.enables, 1);
  assert.strictEqual((await call(s.svc, "status")).updateWaiting, false);
});

test("finishUpdate leaves a TV alone where DTS is off, Enable would refuse, or the script on it is newer", async function () {
  for (var over of [{ off: true }, { verdict: "drift" }, { verdict: "unverified" }, { hookNewer: true }]) {
    var s = updated(over);
    assert.strictEqual((await call(s.svc, "status")).updateWaiting, false, JSON.stringify(over));
    assert.deepStrictEqual(await call(s.svc, "finishUpdate"), { returnValue: true, finished: false });
    assert.strictEqual(s.enables, 0);
  }
  var forced = updated({ verdict: "forced" });
  assert.strictEqual((await call(forced.svc, "finishUpdate")).finished, true, "a TV the user already opted in");
});

test("a finishUpdate that fails says why, and the next one tries again", async function () {
  var tries = 0;
  var s = updated({}, function () { return { stdout: ++tries === 1 ? "ERROR=No room\n" : "OK\n", stderr: "" }; });
  var first = await call(s.svc, "finishUpdate");
  assert.deepStrictEqual([first.returnValue, first.finished, first.errorText], [false, false, "No room"]);
  assert.strictEqual((await call(s.svc, "finishUpdate")).finished, true);
});

/* ---- Test versions ---- */
var GH = "https://github.com/josippapez/dts_restore_plus/releases/download/";
// A GitHub pre-release as its API answers it.
function release(tag, version, extra) {
  var name = APP_ID + "_" + version + "_all.ipk";
  return Object.assign({ tag_name: tag, prerelease: true, name: "Test: DTS Enabler " + version + ", Plex offers DTS, after a start",
    body: "Test only, not an app release. For webOS 25 TVs where **Plex** offers no DTS.\r\n\r\n- More\r\n\r\n<!-- tvs: w25 c1 -->",
    assets: [{ name: "rtk-mat-probe", digest: "sha256:" + "0".repeat(64) }, { name: name, digest: "sha256:" + SHA }] }, extra || {});
}
function offered(tag, version) {
  return { version: version, installed: false, tvs: ["w25", "c1"], title: "Plex offers DTS, after a start",
    text: "For webOS 25 TVs where Plex offers no DTS.", ipkUrl: GH + tag + "/" + APP_ID + "_" + version + "_all.ipk", ipkHash: SHA };
}

test("the list has the marked test builds above the installed version, newest first", async function () {
  var list = [release("test-a-1", "99.0.901"), release("test-b-2", "99.0.910"), release("test-old-1", "1.0.901")];
  var res = await call(load(JSON.stringify(list)), "testVersions");
  assert.deepStrictEqual(res, { returnValue: true, items: [offered("test-b-2", "99.0.910"), offered("test-a-1", "99.0.901")] });
});

test("the installed test build is listed as installed, and can't be installed again", async function () {
  var installs = [];
  var svc = h.loadService({ __dirname: SERVICE_DIR, installedVersion: function () { return "99.0.901"; },
    httpsGetText: function () { return Promise.resolve(JSON.stringify([release("test-a-1", "99.0.901")])); },
    hbcInstall: function (a) { installs.push(a); } });
  var item = (await call(svc, "testVersions")).items[0];
  assert.deepStrictEqual([item.version, item.installed], ["99.0.901", true]);
  assert.strictEqual((await call(svc, "installTestVersion", { ipkUrl: item.ipkUrl, ipkHash: item.ipkHash })).returnValue, false);
  assert.strictEqual(installs.length, 0);
});

test("releases, unmarked builds, other files and missing checksums stay out of the list", async function () {
  var list = [release("webos25-99.0.901", "99.0.901"), release("test-a-1", "99.0.901", { prerelease: false }),
    release("test-a-1", "99.0.901", { body: "Test only, not an app release. Replaced." }),
    release("test-a-1/../../evil", "99.0.901"), release("test-a-1", "99.0.1"), release("test-a-1", "99.0.901", { assets: [] }),
    release("test-a-1", "99.0.901", { assets: [{ name: "evil_99.0.901_all.ipk", digest: "sha256:" + SHA }] }),
    release("test-a-1", "99.0.901", { assets: [{ name: APP_ID + "_99.0.901_all.ipk", digest: null }] })];
  assert.deepStrictEqual((await call(load(JSON.stringify(list)), "testVersions")).items, []);
});

test("offline or an unexpected answer fails with the reason", async function () {
  assert.deepStrictEqual(await call(load(new Error("timed out")), "testVersions"), { returnValue: false, errorText: "timed out" });
  assert.strictEqual((await call(load('{"message":"API rate limit exceeded"}'), "testVersions")).returnValue, false);
});

test("installTestVersion hands the Homebrew Channel only a build from the list", async function () {
  var installs = [];
  var svc = load(JSON.stringify([release("test-a-1", "99.0.901")]), installs);
  var item = offered("test-a-1", "99.0.901");
  assert.strictEqual((await call(svc, "installTestVersion", { ipkUrl: "https://evil.example/a.ipk", ipkHash: SHA })).returnValue, false);
  assert.strictEqual((await call(svc, "installTestVersion", { ipkUrl: item.ipkUrl, ipkHash: "0".repeat(64) })).returnValue, false);
  assert.strictEqual((await call(svc, "installTestVersion", {})).returnValue, false);
  assert.strictEqual(installs.length, 0);
  assert.strictEqual((await call(svc, "installTestVersion", { ipkUrl: item.ipkUrl, ipkHash: item.ipkHash })).returnValue, true);
  assert.deepStrictEqual([installs[0].args.ipkUrl, installs[0].args.ipkHash], [item.ipkUrl, item.ipkHash]);
});
