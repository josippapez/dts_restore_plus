"use strict";
/* Smoother films over HTTPS (C1 and CX): our libgstsoup.so is scanned before LG's, runs from /run and
 * loads the faster libnettle in LG's player. http playback must never depend on it. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var {ROOT, service, sh, write, ok, INSTALLED} = require("./helpers");
var {C1, CX, call, c1Tv, c1App} = require("./c1-tv");

var RUN = "run/dts25/https", LIVE = "run/dts25/https-on";

/* The libgstsoup.so GStreamer uses: the first one of the registry LG's player reads. */
function soup(tv) { return fs.readFileSync(tv.reg, "utf8").split("\n").filter(function (l) { return /\/libgstsoup\.so$/.test(l); })[0]; }

[["app", INSTALLED + "/cx", "tmp/dtsenabler.log", function () { return service.cxInitScriptBody(); }],
  ["root", "var/lib/webosbrew/dts_restore", "tmp/dts_restore.log", function () { return fs.readFileSync(path.join(ROOT, "init_dts.sh"), "utf8"); }]
].forEach(function (kind) {
  function boot(t, over) {
    var tv = c1Tv(t, over.tv), dir = kind[1];
    if (over.nettle) tv.write("nettle.sha", over.nettle);
    if (over.tv !== CX) tv.write(dir + "/gst116/libgstdtsdec.so", "dtsdec");
    if (over.fel) { tv.write(dir + "/dovip7/libgstdovip7.so", "p7"); tv.write(dir + "/fel/libgstdovifel.so", "fel"); }
    if (over.staged !== false) {
      tv.write(dir + "/https/libgstsoup.so", "our soup");
      if (!over.noNettle) tv.write(dir + "/https/libnettle-fast.so", "nettle");
    }
    tv.write(LIVE, "");   // left by the run before
    tv.write(dir + "/init_dts.sh", tv.move(kind[3]()), 0o755);
    tv.boot = function (env) { ok(sh('sh "' + tv.path(dir + "/init_dts.sh") + '"', Object.assign({}, tv.env, env || {})), kind[0]); };
    tv.log = function () { return tv.read(kind[2]).split("\n").filter(function (l) { return /HTTPS/.test(l); }); };
    tv.boot(over.env);
    return tv;
  }

  test("webOS 6 " + kind[0] + " boot script: ours comes before LG's, runs from /run, and its log is open to LG's player", function (t) {
    var tv = boot(t, {});
    assert.deepEqual(tv.scans("https"), ["with"]);
    assert.equal(soup(tv), tv.path(RUN + "/libgstsoup.so"));
    assert.deepEqual([tv.read(RUN + "/libnettle.so.4"), tv.read(RUN + "/libgstsoup.so")], ["nettle", "our soup"]);
    assert.equal(fs.statSync(tv.path(RUN + "/libnettle.so.4")).mode & 0o777, 0o644);
    assert.equal(fs.statSync(tv.path("run/dts25/https.log")).mode & 0o777, 0o666);
    assert.ok(tv.has(LIVE));
    assert.match(tv.log().join("\n"), /HTTPS on:/);
    // The next run finds the registry as it should be, and replaces the files instead of writing into them.
    var inode = fs.statSync(tv.path(RUN + "/libnettle.so.4")).ino, hold = fs.openSync(tv.path(RUN + "/libnettle.so.4"), "r");
    tv.write(kind[1] + "/https/libnettle-fast.so", "newer");
    tv.boot();
    assert.deepEqual(tv.scans("https"), []);
    assert.equal(tv.read(RUN + "/libnettle.so.4"), "newer");
    assert.notEqual(fs.statSync(tv.path(RUN + "/libnettle.so.4")).ino, inode, "a player may have the old one loaded");
    fs.closeSync(hold);
    // The switch goes off: LG's plugin is back, and what an open player loaded stays on disk.
    fs.rmSync(tv.path(kind[1] + "/https"), {recursive: true});
    tv.boot();
    assert.deepEqual(tv.scans("https"), ["without"]);
    assert.equal(soup(tv), tv.path("usr/lib/gstreamer-1.0/libgstsoup.so"));
    assert.ok(!tv.has(LIVE) && tv.has(RUN + "/libgstsoup.so"));
  });

  test("webOS 6 " + kind[0] + " boot script: it stays out with another libnettle or a missing file, and says why", function (t) {
    [[{staged: false}, null], [{nettle: "0".repeat(64)}, /HTTPS off: unrecognized libnettle\.so\.4 \(0{64}\)/],
      [{noNettle: true}, /HTTPS off: the files could not be copied/]].forEach(function (c) {
      var tv = boot(t, c[0]), what = JSON.stringify(c[0]);
      assert.deepEqual(tv.scans("https"), ["without"], what);
      assert.equal(soup(tv), tv.path("usr/lib/gstreamer-1.0/libgstsoup.so"), what);
      assert.ok(!tv.has(LIVE), what);
      if (c[1]) assert.match(tv.log().join("\n"), c[1]);
      else assert.deepEqual(tv.log(), [], "a TV without the switch logs nothing about it");
    });
  });

  test("webOS 6 " + kind[0] + " boot script: a scan that loses http with ours is done again without it, DTS and FEL stay", function (t) {
    ["crash", "missing"].forEach(function (bad) {
      var tv = boot(t, {fel: true, env: {BAD_SOUP: bad}});
      assert.deepEqual(tv.scans("https"), ["with", "without"], bad);
      assert.equal(soup(tv), tv.path("usr/lib/gstreamer-1.0/libgstsoup.so"), bad);
      assert.match(fs.readFileSync(tv.reg, "utf8"), /gst116\/libgstdtsdec\.so/, bad);
      assert.ok(tv.has("run/dts25/fel") && !tv.has(LIVE), bad);
      assert.match(tv.log().join("\n"), /HTTPS off: the registry failed with it/);
      // A FEL plugin that doesn't register leaves it alone. One that ends the scan takes both out,
      // as nothing says which of them did it.
      tv = boot(t, {fel: true, env: {BAD: bad}});
      assert.deepEqual([tv.has("run/dts25/fel"), tv.has(LIVE)], [false, bad === "missing"], bad);
      assert.equal(soup(tv), tv.path(bad === "missing" ? RUN + "/libgstsoup.so" : "usr/lib/gstreamer-1.0/libgstsoup.so"), bad);
      assert.match(fs.readFileSync(tv.reg, "utf8"), /gst116\/libgstdtsdec\.so/, bad);
    });
  });

  test("CX " + kind[0] + " boot script: off scans as LG does, on puts ours first, and a scan that loses http is done again", function (t) {
    function scanned(tv) { return tv.read("scans").replace(/\n$/, "").split("\n"); }
    var tv = boot(t, {tv: CX, staged: false});
    assert.deepEqual(scanned(tv), ["unset"], "no plugin path at all, as before the switch existed");
    assert.deepEqual([tv.has(LIVE), tv.has(RUN), tv.log()], [false, false, []]);

    tv = boot(t, {tv: CX});
    assert.deepEqual(scanned(tv), [tv.path(RUN)]);
    assert.equal(soup(tv), tv.path(RUN + "/libgstsoup.so"));
    assert.deepEqual([tv.read(RUN + "/libnettle.so.4"), tv.has(LIVE)], ["nettle", true]);

    ["crash", "missing"].forEach(function (bad) {
      tv = boot(t, {tv: CX, env: {BAD_SOUP: bad}});
      assert.deepEqual(tv.scans("https"), ["with", "without"], bad);
      assert.equal(soup(tv), tv.path("usr/lib/gstreamer-1.0/libgstsoup.so"), bad);
      assert.ok(!tv.has(LIVE), bad);
    });
    tv = boot(t, {tv: CX, nettle: "0".repeat(64)});
    assert.deepEqual([soup(tv), tv.has(LIVE)], [tv.path("usr/lib/gstreamer-1.0/libgstsoup.so"), false]);
  });
});

test("init_4.4.sh keeps ours first in its own scan, and drops it when that scan loses http", function (t) {
  function run(over) {
    var tv = c1Tv(t), hd = INSTALLED + "/dts25/4.4";
    tv.write(hd + "/enabled", "");
    tv.write(hd + "/libgstdtsdec.so", "dtsdec-4.4");
    tv.write(hd + "/earc-route-load.sh", "echo loaded");
    tv.write(tv.cx + "/env.conf", 'BAKED_GST_REGISTRY="' + tv.reg + '"\n');
    tv.write("tmp/gstcool.conf", "[rank]\navdec_dca=290\n");
    tv.write(RUN + "/libgstsoup.so", "our soup");
    if (over.live !== false) tv.write(LIVE, "");
    tv.write(hd + "/init_4.4.sh", tv.move(fs.readFileSync(path.join(ROOT, "webos25/restore/init_4.4.sh"), "utf8")), 0o755);
    ok(sh('sh "' + tv.path(hd + "/init_4.4.sh") + '"', Object.assign({}, tv.env, {GST_REGISTRY_1_0: "", BAD_SOUP: over.bad || ""})), "init_4.4.sh");
    fs.rmSync(tv.path(hd + "/enabled"));   // ends its watchers
    return tv;
  }
  var tv = run({});
  assert.deepEqual(tv.scans("https"), ["with"]);
  assert.equal(soup(tv), tv.path(RUN + "/libgstsoup.so"));
  assert.ok(tv.has(LIVE));
  tv = run({live: false});
  assert.deepEqual(tv.scans("https"), ["without"], "the boot script refused it, or its switch is off");
  ["crash", "missing"].forEach(function (bad) {
    tv = run({bad: bad});
    assert.deepEqual(tv.scans("https"), ["with", "without"], bad);
    assert.equal(soup(tv), tv.path("usr/lib/gstreamer-1.0/libgstsoup.so"), bad);
    assert.match(fs.readFileSync(tv.reg, "utf8"), /4\.4\/libgstdtsdec\.so/);
    assert.ok(!tv.has(LIVE), bad);
  });
});

var OFF = {flag: false, staged: false, live: false}, ON = {flag: true, staged: true, live: true};

[["C1", C1, /^Only works with TV firmware 03\.53\.45 so far\.$/], ["CX", CX, /^Only works with TV firmware 04\.64\.00 so far\.$/]].forEach(function (c) {
  var what = c[0], profile = c[1], firmware = c[2], cx = profile === CX;

  test(what + ": the switch is off by default, on from the next video, kept by Enable, and off, Turn off and Remove take it away", async function (t) {
    var tv = c1App(t, profile);
    tv.steps(service.cxEnable(!cx));
    assert.deepEqual(tv.https(), OFF);
    var s = await tv.status();
    assert.deepEqual([s.httpsFastRequested, s.httpsFastReady, s.httpsFastRefusal], [false, false, ""]);

    var out = tv.steps(service.c1HttpsSteps(true, cx));
    assert.deepEqual(tv.https(), ON);
    assert.equal(soup(tv), tv.path(RUN + "/libgstsoup.so"));
    assert.equal((await call(profile, out, "setHttpsFast", {enabled: true})).summary, "Faster HTTPS films on, from the next video.");
    s = await tv.status();
    assert.deepEqual([s.httpsFastRequested, s.httpsFastReady], [true, true]);

    tv.steps(service.cxEnable(!cx));
    assert.deepEqual(tv.https(), ON);

    tv.scans();
    out = tv.steps(service.c1HttpsSteps(false, cx));
    assert.deepEqual(tv.https(), OFF);
    assert.deepEqual(tv.scans("https"), ["without"]);
    assert.equal((await call(profile, out, "setHttpsFast", {enabled: false})).summary, "Faster HTTPS films off, from the next video.");

    tv.steps(service.c1HttpsSteps(true, cx));
    tv.steps(service.cxDisable());
    assert.equal(tv.https().live, false);
    assert.equal(tv.https().flag, true, "Turn off keeps the choice");
    // It can be taken back while DTS is off, and nothing is applied then.
    tv.scans();
    out = tv.steps(service.c1HttpsSteps(false, cx));
    assert.deepEqual(tv.https(), OFF);
    assert.deepEqual(tv.scans(), []);
    assert.equal((await call(profile, out, "setHttpsFast", {enabled: false})).returnValue, true);

    tv.steps(service.cxEnable(!cx));
    tv.steps(service.c1HttpsSteps(true, cx));
    tv.steps(service.cxUninstall());
    assert.deepEqual(tv.https(), OFF);
  });

  test(what + ": the switch says why it can't be turned on, and a press then changes nothing", async function (t) {
    async function refused(change, why) {
      var tv = c1App(t, profile);
      tv.steps(service.cxEnable(!cx));
      change(tv);
      var s = await tv.status();
      assert.match(s.httpsFastRefusal, why);
      var r = await call(profile, tv.steps(service.c1HttpsSteps(true, cx)), "setHttpsFast", {enabled: true});
      assert.deepEqual([r.returnValue, r.errorText], [false, s.httpsFastRefusal], "the same words on the switch and on a press");
      assert.deepEqual(tv.https(), OFF, String(why));
    }
    await refused(function (tv) { tv.write("nettle.sha", "0".repeat(64)); }, firmware);
    await refused(function (tv) {
      tv.write("nettle.sha", "0".repeat(64));
      tv.write("proc/mounts", tv.read("proc/mounts") + "/dev/x " + tv.path("usr/lib/libnettle.so.4.7") + " ext4 rw 0 0\n");
    }, /^Something else already replaces LG's libnettle\./);
    await refused(function (tv) { fs.rmSync(tv.path(tv.app + "/c1/libnettle-fast.so")); }, /incomplete/);
    await refused(function (tv) { fs.rmSync(tv.path("var/lib/webosbrew/init.d/restore_dts")); }, /^Turn on DTS first\.$/);
  });

  test(what + ": after a firmware change it is out at the next start, and the status says so", async function (t) {
    var tv = c1App(t, profile);
    tv.steps(service.cxEnable(!cx));
    tv.steps(service.c1HttpsSteps(true, cx));
    tv.write("nettle.sha", "f".repeat(64));
    // A restart: LG's own registry and /run are fresh.
    write(tv.reg, "stock");
    tv.write("proc/mounts", "");
    fs.rmSync(tv.path("run"), {recursive: true});
    tv.scans();
    ok(sh('sh "' + tv.path(tv.cx + "/init_dts.sh") + '"', tv.env));
    assert.deepEqual(tv.scans("https"), ["without"]);
    var s = await tv.status();
    assert.deepEqual([s.httpsFastRequested, s.httpsFastReady], [true, false]);
    assert.match(s.httpsFastRefusal, firmware);
  });
});

test("only a C1 and a CX have it: other TVs refuse the call", async function () {
  for (var p of ["webos25-armel-gst124", "webos22-o22-gst118", "native-dts"]) {
    var r = await call(p, "HTTPS_FAST=1\n", "setHttpsFast", {enabled: true});
    assert.deepEqual([r.returnValue, r.supported], [false, false], p);
  }
});

test("the switch on the screen: shown on a C1 or CX with DTS on, locked with the reason, and never locked while on", function () {
  var V = require("../../js/view.js");
  function view(over) { return V.httpsFastView(Object.assign({profile: C1, hookInstalled: true, httpsFastRefusal: ""}, over || {})); }
  var v = view(), why = "Only works with TV firmware 03.53.45 so far.";
  assert.deepEqual([v.show, v.checked, v.disabled, v.text], [true, false, false, "Off"]);
  v = view({httpsFastRefusal: why});
  assert.deepEqual([v.show, v.disabled, v.note], [true, true, why]);
  assert.equal(view({hookInstalled: false}).show, false);
  v = view({httpsFastRequested: true, httpsFastReady: true});
  assert.deepEqual([v.disabled, v.cls, v.text], [false, "ok", "On"]);
  v = view({httpsFastRequested: true, httpsFastRefusal: why});
  assert.deepEqual([v.disabled, v.cls, v.text], [false, "warn", "On, not used. " + why]);
  assert.match(view({httpsFastRequested: true}).text, /Restart TV/);
  assert.match(view().desc, /Works on one C1 so far\.$/);
  assert.deepEqual([view({profile: CX}).show, view({profile: CX, hookInstalled: false}).show, view({profile: "webos25-armel-gst124"}).show], [true, false, false]);
  assert.match(view({profile: CX}).desc, /One CX has played a film with it/);
});
