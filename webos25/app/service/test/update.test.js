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
