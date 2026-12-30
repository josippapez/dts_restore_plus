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
