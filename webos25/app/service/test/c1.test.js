"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var {service, sh, write, rmTree, exe, loadService, bindStack, ROOT, APP_DIR, INSTALLED} = require("./helpers");
var CX_DIRS = require("../lib/cx-constants").CX_DIRS;
var {ZERO, aaudio, oldGuard, until} = require("./renderer-tv");

/* The C1/G1 profile adds a GStreamer 1.16 dtsdec to the CX boot script. Both copies
 * of that script (the app's and the repo-root init_dts.sh) run here against a
 * temporary root: every absolute path they touch moves under it, and mount, umount,
 * chown and gst-inspect-1.0 are stubs that record what they were asked to do. */
var TV_PATHS = /\/var\/lib\/webosbrew|\/media\/developer|\/run\/dtsc1|\/run\/dts25|\/usr\/lib\/librpu_m\.so|\/lib\/firmware|\/usr\/lib\/gstreamer-1\.0|\/proc\/mounts|\/proc\/aaudio|\/var\/tmp\/|\/etc\/gst\/|\/usr\/bin\/gst-inspect-1\.0|\/tmp\//g;

var SCRIPTS = {
  app: {
    body: function () { return service.cxInitScriptBody(); },
    dir: INSTALLED + "/cx",
    gst116: INSTALLED + "/cx/gst116",
    thd116: INSTALLED + "/cx/truehd116",
    dovip7: INSTALLED + "/cx/dovip7",
    pt: INSTALLED + "/dtsc1/passthrough",
    log: "tmp/dtsenabler.log"
  },
  root: {
    body: function () { return fs.readFileSync(path.join(ROOT, "init_dts.sh"), "utf8"); },
    dir: "var/lib/webosbrew/dts_restore",
    gst116: "var/lib/webosbrew/dts_restore/gst116",
    thd116: "var/lib/webosbrew/dts_restore/truehd116",
    dovip7: "var/lib/webosbrew/dts_restore/dovip7",
    pt: "var/lib/webosbrew/dtsc1/passthrough",
    log: "tmp/dts_restore.log"
  }
};

// The C1's kill -0 "" succeeds, unlike the shells the tests run on.
var C1_KILL = 'kill() { if [ "$1" = -0 ] && [ -z "${2-}" ]; then return 0; fi; command kill "$@"; }\n';

function tv(kind, c1Kill) {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-c1-")));
  var bin = path.join(r, "bin"), s = SCRIPTS[kind];
  ["tmp", "var/tmp", "proc", "usr/lib/gstreamer-1.0", s.dir].forEach(function (d) {
    fs.mkdirSync(path.join(r, d), {recursive: true});
  });
  write(path.join(r, "etc/gst/gstcool.conf"), "[sw_decoder]\ndts_audiodec=290\navdec_dca=0\n");
  write(path.join(r, "proc/mounts"), "");
  write(path.join(r, "registry.bin"), "stock");
  require("../lib/cx-constants").CX_GST_LIBS.forEach(function (f) { write(path.join(r, "usr/lib/gstreamer-1.0", f), "stock"); });
  // A bind shows the source file itself: [ -ef ] sees it.
  exe(path.join(bin, "mount"), 's=; t=; for a in "$@"; do s=$t; t=$a; done; case "$t" in */gstreamer-1.0/*) [ -f "$t" ] || exit 1; /bin/ln -f "$s" "$t";; esac; echo "$s $t bind 0 0" >> "' + r + '/proc/mounts"');
  exe(path.join(bin, "umount"), 'for a in "$@"; do t=$a; done; grep -q " $t " "' + r + '/proc/mounts" || exit 1; ' +
    'case "$t" in */gstreamer-1.0/*) /bin/rm -f "$t"; echo stock > "$t";; esac; ' +
    'grep -v " $t " "' + r + '/proc/mounts" > "' + r + '/m"; mv "' + r + '/m" "' + r + '/proc/mounts"');
  exe(path.join(bin, "chown"), "exit 0");
  exe(path.join(bin, "gst-inspect-1.0"),
    'if [ "${GST_REGISTRY_UPDATE:-}" = no ]; then grep -q "/dovip7" "$GST_REGISTRY_1_0" "' + r + '/tmp/gst_1_0_registry.arm.bin" 2>/dev/null; exit $?; fi; ' +
    'echo "${GST_PLUGIN_PATH_1_0-unset}" > "' + r + '/inspect.path"; ' +
    'printf "stock %s" "${GST_PLUGIN_PATH_1_0:-}" > "$GST_REGISTRY_1_0"');
  // One settings line, then the subscription stays open a few seconds.
  exe(path.join(bin, "luna-send"), 'echo \'{"settings":{"soundOutput":"external_optical","soundOutputDigital":"passThrough"}}\'; exec sleep 3');
  var script = path.join(r, s.dir, "init_dts.sh");
  var body = s.body().replace(TV_PATHS, function (p) {
    return p === "/usr/bin/gst-inspect-1.0" ? "gst-inspect-1.0" : r + p;
  });
  if (c1Kill) body = body.replace(/^#![^\n]*\n/, function (l) { return l + C1_KILL; });
  write(script, body, 0o755);
  var reg = path.join(r, "registry.bin");
  return {
    root: r,
    bin: bin,
    // Model the registry's binds (helpers.js). viaSymlink: LG's path reaches the file through
    // a symlink, as /mnt/flash/data does on a CX, so proc/mounts lists another path.
    bindStack: function (viaSymlink) {
      if (viaSymlink) {
        fs.mkdirSync(path.join(r, "mnt/lg/flash/data"), {recursive: true});
        fs.renameSync(reg, path.join(r, "mnt/lg/flash/data/registry.bin"));
        fs.symlinkSync("lg/flash", path.join(r, "mnt/flash"));
        reg = path.join(r, "mnt/flash/data/registry.bin");
      }
      this.reg = reg;
      return bindStack(r, bin, fs.realpathSync(reg));
    },
    reg: reg,
    gst116: path.join(r, s.gst116),
    thd116: path.join(r, s.thd116),
    dovip7: path.join(r, s.dovip7),
    stage: function () { write(path.join(r, s.gst116, "libgstdtsdec.so"), "dtsdec"); },
    stageTrueHd: function () { write(path.join(r, s.thd116, "libgsttruehddec.so"), "truehddec"); },
    stageDoviP7: function (vdec) {
      write(path.join(r, s.dovip7, "libgstdovip7.so"), "dovip7");
      if (vdec) write(path.join(r, "lib/firmware/vdec.bin"), vdec);
    },
    run: function (env) {
      var res = sh('sh "' + script + '"', Object.assign({PATH: bin + ":" + process.env.PATH,
        GST_REGISTRY_1_0: reg}, env || {}));
      assert.equal(res.status, 0, res.stderr);
      return res;
    },
    read: function (p) { return fs.existsSync(path.join(r, p)) ? fs.readFileSync(path.join(r, p), "utf8") : null; },
    // A watcher that just started may still write there.
    done: function () { rmTree(r); }
  };
}

// gst-inspect-1.0 as on a TV: LG's services run with GST_REGISTRY_UPDATE=no, which keeps a
// registry file that is there, and a scan writes the new one by rename. Asked for dtsdec, it
// answers whether the registry lists init_4.4.sh's.
var RENAME_SCAN = 'if [ "${GST_REGISTRY_UPDATE:-}" = no ] && [ -f "$GST_REGISTRY_1_0" ]; then ' +
  'case "${1:-}" in dtsdec) grep -q "/dts25/4.4" "$GST_REGISTRY_1_0"; exit $?;; esac; exit 0; fi; ' +
  'printf "scan %s" "${GST_PLUGIN_PATH_1_0:-}" > "$GST_REGISTRY_1_0.new" && mv -f "$GST_REGISTRY_1_0.new" "$GST_REGISTRY_1_0"; exit 0';

/* DTS-HD on, on a CX: init_4.4.sh staged under t's root with the registry path the app baked.
 * Returns a function that runs it, as the boot script's last line does. */
function hd44Stage(t) {
  var r = t.root, dir = path.join(r, INSTALLED, "dts25/4.4");
  write(path.join(dir, "enabled"), "");
  write(path.join(dir, "libgstdtsdec.so"), "dtsdec-4.4");
  write(path.join(r, INSTALLED, "cx/env.conf"), 'BAKED_GST_REGISTRY="' + t.reg + '"\n');
  exe(path.join(t.bin, "uname"), "echo 4.4.84-219.jcl4tvmr.6");
  exe(path.join(t.bin, "timeout"), 'shift; exec "$@"');
  exe(path.join(t.bin, "luna-send"), "exit 0");
  var body = fs.readFileSync(path.join(ROOT, "webos25/restore/init_4.4.sh"), "utf8")
    .replace(/\/usr\/bin\/gst-inspect-1\.0/g, "gst-inspect-1.0")
    .replace(/\/var\/lib\/webosbrew|\/run\/dts25|\/proc\/mounts|\/sys\/module|\/tmp\/|\/usr\/lib\/|\/media\/developer\/apps\/usr\/palm|\/usr\/palm/g, function (p) { return r + p; });
  write(path.join(dir, "init_4.4.sh"), body, 0o755);
  return function (env) {
    var res = sh('sh "' + dir + '/init_4.4.sh" </dev/null', Object.assign({PATH: t.bin + ":" + process.env.PATH}, env || {}));
    assert.equal(res.status, 0, res.stderr);
    return res;
  };
}

/* The app's switches as a tester presses them, then a restart: Enable writes the boot script,
 * DTS-HD on stages init_4.4.sh and may add to the boot script, and boot runs what is on disk.
 * init_4.4.sh is a stub that counts the runs that find the marker, as the real one's gate does.
 * Steps and boot move the TV's paths under a temp root; a path already moved stays. */
var HD44_RUN = "sh /var/lib/webosbrew/dts25/4.4/init_4.4.sh </dev/null";
function hd44Flow() {
  var t = tv("app"), r = t.root, runs = path.join(r, "hd44.runs");
  // The root stands in as \0 while mapping: on Linux it is under /tmp/, a TV path itself.
  var paths = new RegExp("(?<!\0)(?:" + TV_PATHS.source + "|/media/developer)", "g");
  function map(s) {
    return s.split(r).join("\0").replace(paths, function (p) {
      return p === "/usr/bin/gst-inspect-1.0" ? "gst-inspect-1.0" : "\0" + p;
    }).split("\0").join(r);
  }
  var payload = path.join(r, APP_DIR, "payload/4.4");
  require("../lib/constants").HD44_FILES.split(" ").forEach(function (f) { write(path.join(payload, f), f); });
  write(path.join(payload, "init_4.4.sh"), '[ -f "' + r + '/' + INSTALLED + '/dts25/4.4/enabled" ] && echo run >> "' + runs + '"\nexit 0\n');
  write(path.join(r, "var/lib/webosbrew/init.d/restore_dts"), "");
  exe(path.join(t.bin, "uname"), "echo 4.4.84-219.jcl4tvmr.6");
  // DTS-HD is refused on any output but eARC.
  exe(path.join(t.bin, "luna-send"), 'echo \'{"settings":{"soundOutput":"external_arc","soundOutputDigital":"passThrough"}}\'');
  write(path.join(r, APP_DIR, "payload/cx/libgstlibav.so"), "libav");
  var old = path.join(r, "var/lib/webosbrew/dtsenabler/cx/init_dts.sh");
  function step(script) {
    script = map(script.replace(/(<<'B64EOF'\n)(.*)(\nB64EOF)/g, function (m, a, b64, z) {
      return a + Buffer.from(map(Buffer.from(b64, "base64").toString("utf8")), "utf8").toString("base64") + z;
    }));
    if (process.platform === "darwin") script = script.split('sed -i "').join("sed -i '' \"");
    var res = sh("log() { :; }\n" + script, {PATH: t.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: t.reg});
    assert.equal(res.status, 0, res.stdout + res.stderr);
  }
  return {
    // Only the write: in Enable more lines follow, so its last test is not Enable's status.
    enable: function () { step(CX_DIRS + "\n" + service.cxInitScriptWrite().join("\n") + "\n:"); },
    hd44: function (on) { step(service.hd44Steps(on)); },
    // What 2.113 and older left: the boot script in the old folder, its last line replaced.
    legacy: function (last) {
      fs.rmSync(path.join(r, SCRIPTS.app.dir), {recursive: true});
      write(old, "#!/bin/sh\n" + last + "\n", 0o755);
    },
    // Restart: the boot script on disk runs. Returns how many times init_4.4.sh did its work.
    boot: function () {
      fs.rmSync(runs, {force: true});
      var copy = path.join(r, "boot.sh"), bootScript = fs.existsSync(old) ? old : path.join(r, SCRIPTS.app.dir, "init_dts.sh");
      write(copy, map(fs.readFileSync(bootScript, "utf8")), 0o755);
      var res = sh('sh "' + copy + '"', {PATH: t.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: t.reg});
      assert.equal(res.status, 0, res.stderr);
      return fs.existsSync(runs) ? fs.readFileSync(runs, "utf8").trim().split("\n").length : 0;
    },
    done: t.done
  };
}

// A CX tester on 2.109.2 pressed Enable, then DTS-HD on: the switch found init_4.4.sh named in
// the boot script's comments, never added the run, and every restart played stereo PCM.
test("boot runs DTS-HD once after Enable, then DTS-HD on", function () {
  var f = hd44Flow();
  try {
    f.enable(); f.hd44(true);
    assert.strictEqual(f.boot(), 1);
  } finally { f.done(); }
});

test("boot runs DTS-HD once after DTS-HD on, then Enable again (an app update)", function () {
  var f = hd44Flow();
  try {
    f.enable(); f.hd44(true); f.enable();
    assert.strictEqual(f.boot(), 1);
    f.hd44(true);
    assert.strictEqual(f.boot(), 1);
  } finally { f.done(); }
});

test("boot skips DTS-HD after DTS-HD off", function () {
  var f = hd44Flow();
  try {
    f.enable(); f.hd44(true); f.hd44(false);
    assert.strictEqual(f.boot(), 0);
  } finally { f.done(); }
});

test("an older app's boot script runs DTS-HD once after DTS-HD on, and after Enable", function () {
  [HD44_RUN + "; exit 0", "exit 0"].forEach(function (last) {
    var f = hd44Flow();
    try {
      f.legacy(last); f.hd44(true);
      assert.strictEqual(f.boot(), 1, last);
      f.enable();
      assert.strictEqual(f.boot(), 1, last);
    } finally { f.done(); }
  });
});

Object.keys(SCRIPTS).forEach(function (kind) {
  test(kind + " boot script: the C1 dtsdec is scanned and ranked above avdec_dca", function () {
    var t = tv(kind);
    try {
      t.stage();
      t.run({GST_PLUGIN_PATH: "/lg/extra"});
      assert.match(t.read("tmp/gstcool.conf"), /\navdec_dca=290\ndtsdec=300\n/);
      // GST_PLUGIN_PATH_1_0 replaces GST_PLUGIN_PATH, so LG's own entry must survive.
      assert.equal(t.read("inspect.path"), t.gst116 + ":/lg/extra\n");
      assert.match(t.read("proc/mounts"), / \S*\/etc\/gst\/gstcool\.conf /);
      assert.match(t.read("proc/mounts"), / \S*\/registry\.bin /);
    } finally { t.done(); }
  });

  // LG's player from boot read the registry before the bind, so the first DTS play after a
  // restart had no decoder: "This video does not support audio" (#86, and with DTS-HD off).
  test(kind + " boot script: ends LG's idle media player after it binds the registry, not on a later run", async function () {
    var t = tv(kind), asked = path.join(t.root, "asked");
    var spawn = require("node:child_process").spawn;
    var player = spawn("sleep", ["10"]), later = null;
    var ended = new Promise(function (resolve) { player.on("exit", function (code, signal) { resolve(signal); }); });
    try {
      exe(path.join(t.bin, "timeout"), 'shift; exec "$@"');
      exe(path.join(t.bin, "pidof"), '[ "$1" = starfish-media-pipeline ] && cat "' + t.root + '/player"');
      exe(path.join(t.bin, "luna-send"), 'case "$*" in *com.webos.media/getActivePipelines*) echo x >> "' + asked + '"; cat "' + t.root + '/answer";; esac');
      write(path.join(t.root, "player"), player.pid + "\n");
      write(path.join(t.root, "answer"), '[{"id":"_abc","pid":' + player.pid + '}]\n');
      t.run();
      assert.equal(player.exitCode === null && player.signalCode, null, "a playing one is left alone");
      assert.match(t.read(SCRIPTS[kind].log), new RegExp("media player " + player.pid + " left running, LG did not say it is idle: \\[\\{"));
      // A new registry is bound again once a decoder is staged.
      t.stage();
      write(path.join(t.root, "answer"), '{"returnValue":true,"errorCode":0,"errorText":"No Error","mediaId":"<anonymous>","data":"pipeline empty"}\n');
      t.run();
      assert.equal(await ended, "SIGTERM");
      assert.match(t.read(SCRIPTS[kind].log), new RegExp("ended idle media player " + player.pid + ", started before the registry was bound"));
      later = spawn("sleep", ["10"]);
      write(path.join(t.root, "player"), later.pid + "\n");
      fs.rmSync(asked);
      // What the bind shows from now on.
      write(path.join(t.root, "registry.bin"), "stock " + t.gst116 + "/libgstdtsdec.so");
      t.run();
      assert.match(t.read(SCRIPTS[kind].log), /registry already overridden/);
      assert.equal(fs.existsSync(asked), false, "nothing new was bound: LG is not asked");
      assert.equal(later.exitCode === null && later.signalCode, null);
    } finally { player.kill("SIGKILL"); if (later) later.kill("SIGKILL"); t.done(); }
  });

  // A CX tester's umediaserver (04.64.00) listed LG's TV input connector after every restart,
  // so "nothing is loaded" never came and the first DTS-HD play still failed (#86). Only type
  // "media" runs in starfish-media-pipeline. The entries' keys after is_foreground are the
  // ones in umediaserver's strings: the tester's log line ends there.
  var AVCONNECTOR = '{"resource":[{"resource":"MAIN_SCALER","index":0}],"sub_type":"card","sub_level":0,"type":"avconnector","level":2,' +
    '"id":"_0VllCpDdqdCN7E","is_managed":false,"is_foreground":false,"policy_state":0,"is_boundary":false,"timestamp":51342,"is_focus":false}';
  [
    {name: "only LG's TV input connector is listed: ended", answer: "[" + AVCONNECTOR + "]", ended: true},
    {name: "a sub_type of media is not a media pipeline: ended", answer: "[" + AVCONNECTOR.replace('"sub_type":"card"', '"sub_type":"media"') + "]", ended: true},
    {name: "a media pipeline is listed after the connector: left running",
      answer: "[" + AVCONNECTOR + ', {"resource": [], "sub_type": "overlay", "type": "media", "id": "_1aBcD"}]', ended: false}
  ].forEach(function (c) {
    test(kind + " boot script: LG's idle media player, " + c.name, async function () {
      var t = tv(kind);
      var player = require("node:child_process").spawn("sleep", ["10"]);
      var ended = new Promise(function (resolve) { player.on("exit", function (code, signal) { resolve(signal); }); });
      try {
        exe(path.join(t.bin, "timeout"), 'shift; exec "$@"');
        exe(path.join(t.bin, "pidof"), '[ "$1" = starfish-media-pipeline ] && echo ' + player.pid);
        exe(path.join(t.bin, "luna-send"), 'case "$*" in *com.webos.media/getActivePipelines*) cat "' + t.root + '/answer";; esac');
        write(path.join(t.root, "answer"), c.answer + "\n");
        t.run();
        if (c.ended) {
          assert.equal(await ended, "SIGTERM");
          assert.match(t.read(SCRIPTS[kind].log), new RegExp("ended idle media player " + player.pid + ","));
        } else {
          assert.equal(player.exitCode === null && player.signalCode, null);
          assert.match(t.read(SCRIPTS[kind].log), new RegExp("media player " + player.pid + " left running, LG lists a media pipeline: \\[\\{"));
        }
      } finally { player.kill("SIGKILL"); t.done(); }
    });
  });

  test(kind + " boot script: without the C1 dtsdec it does what it did before", function () {
    var t = tv(kind);
    try {
      t.run({GST_PLUGIN_PATH: "/lg/extra"});
      assert.equal(t.read("tmp/gstcool.conf").split("\n[downmix]")[0],
        "[sw_decoder]\ndts_audiodec=290\navdec_dca=290\n");
      assert.equal(t.read("inspect.path"), "unset\n");
    } finally { t.done(); }
  });

  test(kind + " boot script: a rank file and registry from an install without dtsdec are rebuilt once", function () {
    var t = tv(kind);
    try {
      t.stage();
      write(path.join(t.root, "tmp/gstcool.conf"), "avdec_dca=290\n");
      write(path.join(t.root, "proc/mounts"), "x " + path.join(t.root, "etc/gst/gstcool.conf") + " bind 0 0\n" +
        "x " + path.join(t.root, "registry.bin") + " bind 0 0\n");
      t.run();
      assert.match(t.read("tmp/gstcool.conf"), /\navdec_dca=290\ndtsdec=300\n/);
      assert.ok(t.read("inspect.path"), "the registry was not rebuilt");
      // Now both carry dtsdec: a second run leaves them alone.
      write(path.join(t.root, "registry.bin"), "stock " + t.gst116 + "/libgstdtsdec.so");
      fs.rmSync(path.join(t.root, "inspect.path"));
      var gstcool = t.read("tmp/gstcool.conf");
      t.run();
      assert.equal(t.read("inspect.path"), null, "the registry was rebuilt again");
      assert.equal(t.read("tmp/gstcool.conf"), gstcool);
    } finally { t.done(); }
  });

  // The C1 has no TrueHD decoder. truehddec is scanned and ranked beside dtsdec, and
  // what the script does for DTS is what it does without it.
  test(kind + " boot script: the C1 truehddec is scanned and ranked, and DTS's ranks stay as they were", function () {
    var before = tv(kind), t = tv(kind);
    try {
      before.stage();
      before.run({GST_PLUGIN_PATH: "/lg/extra"});
      t.stage();
      t.stageTrueHd();
      t.run({GST_PLUGIN_PATH: "/lg/extra"});
      assert.equal(t.read("inspect.path"), t.gst116 + ":" + t.thd116 + ":/lg/extra\n");
      var gstcool = t.read("tmp/gstcool.conf");
      assert.match(gstcool, /^truehddec=300$/m);
      assert.equal(gstcool.replace("truehddec=300\n", ""), before.read("tmp/gstcool.conf"), "only the truehddec line is new");
      assert.match(t.read(SCRIPTS[kind].log), /truehddec ranked 300/);
      assert.doesNotMatch(before.read(SCRIPTS[kind].log), /truehddec/);
    } finally { before.done(); t.done(); }
  });

  test(kind + " boot script: truehddec is scanned and ranked without the C1 dtsdec too", function () {
    var t = tv(kind);
    try {
      t.stageTrueHd();
      t.run({GST_PLUGIN_PATH: "/lg/extra"});
      assert.equal(t.read("inspect.path"), t.thd116 + ":/lg/extra\n");
      assert.equal(t.read("tmp/gstcool.conf").split("\n[downmix]")[0],
        "[sw_decoder]\ndts_audiodec=290\navdec_dca=290\ntruehddec=300\n");
    } finally { t.done(); }
  });

  // A CX tester turned Decode TrueHD on and the app said the decoder was not registered until
  // a restart. LG runs its services with GST_REGISTRY_UPDATE=no, so GStreamer kept the registry
  // file from boot; and a bind of a file that was since replaced can't be bound over (ENOENT).
  // The stubs model both: gst-inspect writes only without a file or with updates allowed, by
  // rename, and the registry's binds go on a stack that refuses a bind over a stale top.
  test(kind + " boot script: a decoder staged after boot is registered without a restart", function () {
    var t = tv(kind);
    try {
      t.bindStack();
      exe(path.join(t.bin, "gst-inspect-1.0"), RENAME_SCAN);
      var lg = {GST_REGISTRY_UPDATE: "no"};
      t.run(lg);
      t.stageTrueHd();
      t.run(lg);
      assert.match(fs.readFileSync(t.reg, "utf8"), new RegExp(t.thd116), "the registry bound on top has no truehddec");
      assert.doesNotMatch(t.read(SCRIPTS[kind].log), /registry bind failed/);
    } finally { t.done(); }
  });

  // On a C1 or CX with DTS-HD on, init_4.4.sh runs after this script and binds its registry
  // over this one's. A file bound under another bind can be neither removed nor replaced
  // (EBUSY), so the next Enable or switch kept the old registry and bound it on top, and
  // init_4.4.sh then could not replace its own either: a CX tester's change only took
  // effect after a restart (#86). LG's path is a symlink on a CX and proc/mounts lists the
  // real one, so the binds are not found there.
  [false, true].forEach(function (viaSymlink) {
    var where = viaSymlink ? ", LG's path a symlink as on a CX" : "";
    test(kind + " boot script: with DTS-HD on, a later run replaces both registries" + where, function () {
      var t = tv(kind), r = t.root;
      try {
        var stack = t.bindStack(viaSymlink);
        var hd = hd44Stage(t), hdReg = path.join(r, "run/dts25/registry.bin");
        exe(path.join(t.bin, "gst-inspect-1.0"), RENAME_SCAN);
        var lg = {GST_REGISTRY_UPDATE: "no"};
        var boot = function () { return t.run(lg).stderr + hd(lg).stderr; };
        assert.equal(boot(), "");
        assert.deepEqual(stack.sources(), [path.join(r, "tmp/gst_1_0_registry.arm.bin"), hdReg]);
        // A switch stages a decoder and runs the boot script again.
        t.stageTrueHd();
        assert.equal(boot(), "", "nothing is busy");
        assert.deepEqual(stack.sources(), [path.join(r, "tmp/gst_1_0_registry.arm.bin"), hdReg]);
        var top = fs.readFileSync(t.reg, "utf8");
        assert.match(top, /\/dts25\/4\.4/, "LG's player reads a registry without the 4.4 dtsdec");
        // init_4.4.sh scans the app's TrueHD directory, not the CLI's.
        if (kind === "app") assert.match(top, new RegExp(t.thd116), "LG's player reads a registry without truehddec");
        assert.match(fs.readFileSync(path.join(r, "tmp/gst_1_0_registry.arm.bin"), "utf8"), new RegExp(t.thd116), "the boot script's own registry is the old one");
        assert.doesNotMatch(t.read(INSTALLED + "/log/hd-4.4.log"), /could not replace|could not bind/);
        assert.doesNotMatch(t.read(SCRIPTS[kind].log), /registry bind failed/);
      } finally { t.done(); }
    });
  });

  // An app update on a TV that already runs the override: the rank file is bound and LG's
  // player has it open by path, so the line goes into the same file.
  test(kind + " boot script: a rank file and registry from an install without truehddec gain it once", function () {
    var t = tv(kind);
    try {
      t.stage();
      t.run();
      var mounts = t.read("proc/mounts");
      write(path.join(t.root, "registry.bin"), "stock " + t.gst116 + "/libgstdtsdec.so");
      fs.rmSync(path.join(t.root, "inspect.path"));
      t.stageTrueHd();
      t.run();
      assert.match(t.read("tmp/gstcool.conf"), /\navdec_dca=290\ntruehddec=300\ndtsdec=300\n/);
      assert.ok(t.read("inspect.path"), "the registry was not rebuilt");
      assert.equal(t.read("proc/mounts").split("gstcool.conf").length, mounts.split("gstcool.conf").length, "the rank file was bound again");
      // Now both carry truehddec: a second run leaves them alone.
      write(path.join(t.root, "registry.bin"), "stock " + t.gst116 + "/libgstdtsdec.so " + t.thd116 + "/libgsttruehddec.so");
      fs.rmSync(path.join(t.root, "inspect.path"));
      var gstcool = t.read("tmp/gstcool.conf");
      t.run();
      assert.equal(t.read("inspect.path"), null, "the registry was rebuilt again");
      assert.equal(t.read("tmp/gstcool.conf"), gstcool);
    } finally { t.done(); }
  });

  test(kind + " boot script: no sound-output watcher without the passthrough opt-in", function () {
    var t = tv(kind);
    try {
      t.stage();
      t.run();
      assert.equal(t.read("run/dtsc1/watcher.pid"), null);
    } finally { t.done(); }
  });

  test(kind + " boot script: with the opt-in and no watcher yet, the watcher starts on a C1", function () {
    var t = tv(kind, true);
    var flag = path.join(t.root, SCRIPTS[kind].pt);
    try {
      t.stage();
      write(flag, "");
      t.run();
      assert.match(t.read(SCRIPTS[kind].log) || "", /sound-output watcher started/);
    } finally { fs.rmSync(flag, {force: true}); t.done(); }
  });

  // The watcher takes its own pid from /proc/self/stat, as on the TV.
  test(kind + " boot script: with the opt-in the watcher writes the sound output for dtsdec",
      {skip: !fs.existsSync("/proc/self/stat") && "needs Linux /proc"}, function () {
    var t = tv(kind);
    try {
      t.stage();
      write(path.join(t.root, SCRIPTS[kind].pt), "");
      t.run();
      var out = null;
      for (var i = 0; i < 40 && !out; i++) {
        out = t.read("run/dtsc1/sound-output");
        if (!out) sh("sleep 0.05");
      }
      // "<watcher pid> <soundOutput> <soundOutputDigital>", the format dtsdec reads.
      var m = /^(\d+) external_optical passThrough\n$/.exec(out || "");
      assert.ok(m, "sound-output: " + JSON.stringify(out));
      assert.equal(t.read("run/dtsc1/watcher.pid"), m[1] + "\n");
      fs.rmSync(path.join(t.root, SCRIPTS[kind].pt));
    } finally { t.done(); }
  });

  /* The noise guard: a watcher runs with LG's PCM renderer below it (renderer-tv.js). */
  function renderer(before) {
    var t = tv(kind), flag = path.join(t.root, SCRIPTS[kind].pt), script = path.join(t.root, SCRIPTS[kind].dir, "init_dts.sh");
    var done = t.done;
    t.ren = aaudio(t.root);
    t.decision = function (text) {
      write(path.join(t.root, "run/dtsc1/last-decision"), (t.at = (t.at || 1700000000) + 60) + " " + text + "\n");
    };
    t.ask = function (name) { t.decision("passthrough external_arc, passThrough #" + name); };
    t.ok = function () { return t.read("run/dtsc1/renderer-ok"); };
    t.log = function () { return t.read(SCRIPTS[kind].log) || ""; };
    t.answered = function (name) { until(function () { return "no answer to " + name + "\n" + t.log(); }, function () { return t.ok() === name + "\n"; }); };
    t.logged = function (re) { until(function () { return "no " + re + " in\n" + t.log(); }, function () { return re.test(t.log()); }); };
    t.settle = function () { sh("sleep 0.6"); };
    exe(path.join(t.root, "bin/usleep"), "exec sleep 0.1");
    // Without Linux's /proc/self/stat (macOS) the watcher gets a pid no process has.
    if (!fs.existsSync("/proc/self/stat")) {
      write(path.join(t.root, "proc/self-stat"), "999999 (sh) S\n");
      write(script, fs.readFileSync(script, "utf8").replace("/proc/self/stat", path.join(t.root, "proc/self-stat")), 0o755);
    }
    t.ask("1.1");
    t.stage();
    write(flag, "");
    t.done = function () { fs.rmSync(flag, {force: true}); t.ren.done(); if (t.old) t.old.done(); done(); };
    if (before) before(t);
    t.run();
    sh("sleep 1");
    return t;
  }

  test(kind + " boot script: the noise guard opens no file that makes the audio DSP print", function () {
    var t = renderer();
    try {
      t.ask("4242.1");
      t.settle();
      t.decision("decode sound output is tv_speaker");
      t.settle();
      sh(service.c1WatcherStop().replace(TV_PATHS, function (p) { return t.root + p; }));
      sh("sleep 3");
      assert.deepEqual(t.ren.printed(), []);
    } finally { t.done(); }
  });

  test(kind + " boot script: dtsdec gets its answer only once the PCM renderer has taken type 0", function () {
    var t = renderer();
    try {
      assert.equal(t.ren.cmd(), "", "acted on a decision from before the watcher started");
      t.ren.hold();
      t.ask("4242.1");
      t.settle();
      assert.equal(t.ok(), "", "answered before the renderer took the order");
      assert.equal(t.ren.take(), ZERO);
      t.answered("4242.1");
      t.logged(/PCM renderer at metadata type 0 for DTS/);
    } finally { t.done(); }
  });

  test(kind + " boot script: each stream gets type 0 and its own answer, and nothing is put back", function () {
    var t = renderer();
    try {
      ["4242.1", "4242.2"].forEach(function (name) {
        t.ren.clear();
        t.ask(name);
        t.answered(name);
        assert.equal(t.ren.cmd(), ZERO);
      });
      t.ren.clear();
      t.decision("decode sound output is tv_speaker");
      t.settle();
      assert.equal(t.ren.cmd(), "", "wrote again");
      // A player from before the update still runs an older dtsdec, which gives no name and doesn't wait.
      t.decision("passthrough external_arc, passThrough");
      until("not set for an older dtsdec", function () { return t.ren.cmd() === ZERO; });
    } finally { t.done(); }
  });

  test(kind + " boot script: no answer while LG's own decoder may raise the type, or without a renderer that takes it", function () {
    var t = renderer();
    try {
      t.ren.decoder("dec_mp3", true);
      t.ask("4242.1");
      t.logged(/WARN: LG's decoder dsp0\/dec_mp3\/02750001\/ is open, so DTS is decoded/);
      assert.equal(t.ok(), "");
      assert.equal(t.ren.cmd(), "");
      // dtsdec has given up by now.
      t.decision("decode LG's sound renderer was not confirmed ready");
      t.settle();
      t.ren.decoder("dec_mp3", false);
      t.settle();
      assert.equal(t.ok() + t.ren.cmd(), "", "acted for a stream that is decoded");
      // It closes while dtsdec still waits.
      t.ren.decoder("dec_mat", true);
      t.ask("4242.2");
      t.settle();
      assert.equal(t.ok(), "");
      t.ren.decoder("dec_mat", false);
      t.answered("4242.2");
      // LG sets 0 for AC-3 and E-AC-3 and 1 for AAC, which are both safe.
      t.ren.decoder("dec_ddp", true);
      t.ren.decoder("dec_heaac", true);
      t.ask("4242.3");
      t.answered("4242.3");
      t.ren.refuse();
      t.ask("4242.4");
      t.logged(/WARN: LG's PCM renderer did not take the order, so DTS is decoded/);
      t.ren.gone();
      t.ask("4242.5");
      t.logged(/WARN: LG's PCM renderer was not found, so DTS is decoded/);
      assert.equal(t.ok(), "4242.3\n");
    } finally { t.done(); }
  });

  // Enable after an update: the older watcher never answers, and its guard must not get to put the old type back.
  test(kind + " boot script: takes the place of an older version's watcher, which puts nothing back", function () {
    var t = renderer(function (t) { t.old = oldGuard(t.root, path.join(t.root, "run/dtsc1/watcher.pid")); });
    try {
      assert.deepEqual(t.old.left(), []);
      t.ask("4242.1");
      t.answered("4242.1");
      assert.equal(t.old.restored(), false);
    } finally { t.done(); }
  });
});

[["Turn off", function (t) { return service.c1WatcherStop().replace(TV_PATHS, function (p) { return t.root + p; }); }],
 ["uninstall.sh", function (t) { return "cd '" + t.root + "/src' && bash uninstall.sh"; }]].forEach(function (c) {
  test(c[0] + " ends an older version's noise guard before it can put the old type back", function () {
    var t = installer("1.16.2"), old = oldGuard(t.root, path.join(t.root, "run/dtsc1/watcher.pid"));
    try {
      sh(c[1](t), {PATH: t.bin + ":" + process.env.PATH});
      sh("sleep 0.5");
      assert.deepEqual(old.left(), []);
      assert.equal(old.restored(), false);
    } finally { old.done(); t.done(); }
  });
});

/* The repo-root installer, run from a copy of the repository layout it expects. */
// Disable took one registry bind off, and on a CX none: it looked the baked path up in
// proc/mounts, which lists the real one. With DTS-HD on there are two, and a CX tester's
// Enable after a Disable then met the stack it could not replace (#86).
[false, true].forEach(function (viaSymlink) {
  test("Disable takes every registry bind of ours off" + (viaSymlink ? ", LG's path a symlink as on a CX" : ""), function () {
    var t = tv("app"), r = t.root;
    try {
      var stack = t.bindStack(viaSymlink), hd = hd44Stage(t);
      exe(path.join(t.bin, "gst-inspect-1.0"), RENAME_SCAN);
      t.run({GST_REGISTRY_UPDATE: "no"});
      hd({GST_REGISTRY_UPDATE: "no"});
      assert.equal(stack.count(), 2);
      var res = sh(service.cxDisable().replace(TV_PATHS, function (p) { return r + p; }), {PATH: t.bin + ":" + process.env.PATH});
      assert.equal(res.status, 0, res.stderr);
      assert.match(res.stdout, /^OK$/m);
      assert.deepEqual(stack.sources(), []);
      assert.equal(fs.readFileSync(t.reg, "utf8"), "stock", "LG's own registry is back");
    } finally { t.done(); }
  });
});

function installer(gstVersion) {
  var t = tv("root");
  var src = path.join(t.root, "src"), bin = path.join(t.root, "bin");
  ["install.sh", "uninstall.sh", "init_dts.sh", "downmix.conf"].forEach(function (f) {
    write(path.join(src, f), fs.readFileSync(path.join(ROOT, f), "utf8").replace(TV_PATHS, function (p) {
      return p === "/usr/bin/gst-inspect-1.0" ? "gst-inspect-1.0" : t.root + p;
    }), 0o755);
  });
  ["libgstlibav.so", "libgstmatroska.so"].forEach(function (f) { write(path.join(src, "gst", f), f); });
  write(path.join(src, "webos25/restore/gst116-out/libgstdtsdec.so"), "dtsdec-116");
  fs.mkdirSync(path.join(t.root, "var/lib/webosbrew/init.d"), {recursive: true});
  exe(path.join(bin, "id"), "echo 0");
  exe(path.join(bin, "nyx-cmd"), "echo OLED65C17LB");
  exe(path.join(bin, "gst-inspect-1.0"), '[ "${1:-}" = --version ] && { echo "GStreamer ' + gstVersion + '"; exit 0; }; ' +
    'printf "stock %s" "${GST_PLUGIN_PATH_1_0:-}" > "$GST_REGISTRY_1_0"');
  t.sh = function (cmd, status) {
    var res = sh("cd '" + src + "' && " + cmd, {PATH: bin + ":" + process.env.PATH,
      GST_REGISTRY_1_0: path.join(t.root, "registry.bin")});
    assert.equal(res.status, status || 0, res.stdout + res.stderr);
    return res.stdout;
  };
  // install.sh finds its shell with ps -o pid,comm, and the media player with ps -ef.
  // -A: without a terminal, macOS ps lists nothing else.
  function ps(player) {
    exe(path.join(bin, "ps"), 'if [ "${1:-}" = -ef ]; then ' + (player ?
      'echo "root 2491 2342 0 18:56 ? 00:00:00 /usr/sbin/starfish-media-pipeline pipeline_process -a -r1"' : ":") +
      '; else exec /bin/ps -A "$@"; fi');
  }
  ps(false);
  // LG's media player, as the C1 runs it idle from boot.
  t.player = function () { ps(true); };
  return t;
}

test("install.sh installs past the idle media player on GStreamer 1.16 and asks for a reboot", function () {
  var t = installer("1.16.2");
  try {
    t.player();
    assert.match(t.sh("bash install.sh -y"), /reboot the TV for DTS to take effect/);
    assert.equal(t.read("var/lib/webosbrew/dts_restore/gst116/libgstdtsdec.so"), "dtsdec-116");
  } finally { t.done(); }
});

test("install.sh still refuses a running media player on other GStreamer versions", function () {
  var t = installer("1.14.4");
  try {
    t.player();
    assert.match(t.sh("bash install.sh -y", 1), /Cannot install while the media player is running/);
    assert.equal(t.read("var/lib/webosbrew/init.d/restore_dts"), null);
  } finally { t.done(); }
});

// The C1's root shell starts the script without $_, as dash does.
test("install.sh runs in a shell that leaves $_ unset", {skip: !fs.existsSync("/bin/dash") && "needs dash"}, function () {
  var t = installer("1.16.2");
  try {
    assert.match(t.sh("env -u _ /bin/dash install.sh -y"), /have been enabled/);
  } finally { t.done(); }
});

test("install.sh stages the 1.16 dtsdec and the passthrough opt-in on GStreamer 1.16", function () {
  var t = installer("1.16.2");
  try {
    t.sh("bash install.sh -y --passthrough");
    assert.equal(t.read("var/lib/webosbrew/dts_restore/gst116/libgstdtsdec.so"), "dtsdec-116");
    assert.equal(t.read("var/lib/webosbrew/dtsc1/passthrough"), "");
    assert.match(t.read("tmp/gstcool.conf"), /\navdec_dca=290\ndtsdec=300\n/);
    // Installing again without the option turns passthrough off.
    t.sh("bash install.sh -y");
    assert.equal(t.read("var/lib/webosbrew/dtsc1/passthrough"), null);
    t.sh("bash uninstall.sh");
    assert.equal(t.read("var/lib/webosbrew/dts_restore"), null);
  } finally { t.done(); }
});

test("install.sh stages the LM21U chip's own dtsdec, and Dolby Digital only there", function () {
  var c1 = installer("1.16.2"), b1 = installer("1.16.2");
  var pt = "var/lib/webosbrew/dtsc1/passthrough", so = "var/lib/webosbrew/dts_restore/gst116/libgstdtsdec.so";
  try {
    [c1, b1].forEach(function (t) { write(path.join(t.root, "src/webos25/restore/lm21u-out/libgstdtsdec.so"), "dtsdec-lm21u"); });
    exe(path.join(b1.bin, "nyx-cmd"), 'case "$*" in *hardware_id) echo HE_DTV_W21U_AFADATAA ;; *) echo OLED55B16LA ;; esac');
    b1.sh("bash install.sh -y --dolby-digital");
    assert.deepEqual([b1.read(so), b1.read(pt), b1.read(pt + "-dd")], ["dtsdec-lm21u", "", ""]);
    b1.sh("bash install.sh -y --passthrough");
    assert.deepEqual([b1.read(pt), b1.read(pt + "-dd")], ["", null]);
    assert.match(c1.sh("bash install.sh -y --dolby-digital"), /--dolby-digital needs a webOS 6 TV with the LM21U chip/);
    assert.deepEqual([c1.read(so), c1.read(pt), c1.read(pt + "-dd")], ["dtsdec-116", "", null]);
  } finally { c1.done(); b1.done(); }
});

test("install.sh keeps the CX-only install on other GStreamer versions", function () {
  var t = installer("1.14.4");
  try {
    assert.match(t.sh("bash install.sh -y --passthrough"), /--passthrough needs webOS 6/);
    assert.equal(t.read("var/lib/webosbrew/dts_restore/gst116"), null);
    assert.equal(t.read("var/lib/webosbrew/dtsc1/passthrough"), null);
    assert.doesNotMatch(t.read("tmp/gstcool.conf"), /dtsdec=/);
  } finally { t.done(); }
});

test("install.sh stages truehddec only with --truehd, on GStreamer 1.16, and a plain reinstall takes it off", function () {
  var t = installer("1.16.2"), cx = installer("1.14.4");
  var so = "var/lib/webosbrew/dts_restore/truehd116/libgsttruehddec.so";
  try {
    [t, cx].forEach(function (i) { write(path.join(i.root, "src/webos25/restore/gst116-out/libgsttruehddec.so"), "truehddec-116"); });
    t.sh("bash install.sh -y");
    assert.equal(t.read(so), null, "off by default");
    var plain = t.read("tmp/gstcool.conf");
    assert.doesNotMatch(plain, /truehddec/);
    t.sh("bash install.sh -y --truehd");
    assert.equal(t.read(so), "truehddec-116");
    assert.match(t.read("tmp/gstcool.conf"), /^truehddec=300$/m);
    t.sh("bash install.sh -y");
    assert.equal(t.read(so), null);
    assert.equal(t.read("tmp/gstcool.conf"), plain);
    // The CX has its own build of the decoder: with none in the repository it stays off.
    assert.match(cx.sh("bash install.sh -y --truehd"), /TrueHD decoding is not available on this TV/);
    assert.equal(cx.read(so), null);
    assert.doesNotMatch(cx.read("tmp/gstcool.conf"), /truehddec/);
  } finally { t.done(); cx.done(); }
});

test("install.sh stages faster HTTPS films only with --https, on a C1 and on a CX, and a plain reinstall takes them off", function () {
  var dir = "var/lib/webosbrew/dts_restore/https";
  ["1.16.2", "1.14.4", "1.18.4"].forEach(function (gst) {
    var t = installer(gst), has = gst !== "1.18.4";
    try {
      ["libnettle-fast.so", "libgstsoup.so"].forEach(function (f) { write(path.join(t.root, "src/webos25/restore/https-out", f), f); });
      t.sh("bash install.sh -y");
      assert.equal(fs.existsSync(path.join(t.root, dir)), false, "off by default");
      var out = t.sh("bash install.sh -y --https");
      assert.equal(/--https needs webOS 5 or 6/.test(out), !has, gst);
      assert.equal(t.read(dir + "/libgstsoup.so"), has ? "libgstsoup.so" : null, gst);
      assert.equal(t.read(dir + "/libnettle-fast.so"), has ? "libnettle-fast.so" : null, gst);
      t.sh("bash install.sh -y");
      assert.equal(fs.existsSync(path.join(t.root, dir)), false, gst);
    } finally { t.done(); }
  });
});

test("install.sh --truehd on a CX stages the 1.14.4 build only where it loads, and a plain reinstall takes it off", function () {
  var so = "var/lib/webosbrew/dts_restore/truehd116/libgsttruehddec.so";
  function cxTv(matroska, loads) {
    var t = installer("1.14.4");
    write(path.join(t.root, "src/webos25/restore/gst114-out/libgsttruehddec.so"), "truehddec-114");
    write(path.join(t.root, "src/gst/libgstmatroska.so"), matroska);
    if (!loads) {
      var stub = fs.readFileSync(path.join(t.bin, "gst-inspect-1.0"), "utf8");
      exe(path.join(t.bin, "gst-inspect-1.0"), stub.replace(/^#!.*\n/, "") .replace("printf", '[ "${1:-}" = truehddec ] && exit 1; printf'));
    }
    return t;
  }
  var ok = cxTv("matroska audio/x-true-hd", true), noCaps = cxTv("matroska", true), noLoad = cxTv("matroska audio/x-true-hd", false);
  try {
    ok.sh("bash install.sh -y");
    assert.equal(ok.read(so), null, "off by default");
    assert.match(ok.sh("bash install.sh -y --truehd"), /TrueHD decoding is on/);
    assert.equal(ok.read(so), "truehddec-114");
    assert.match(ok.read("tmp/gstcool.conf"), /^truehddec=300$/m);
    ok.sh("bash install.sh -y");
    assert.equal(ok.read(so), null);
    assert.doesNotMatch(ok.read("tmp/gstcool.conf"), /truehddec/);
    [noCaps, noLoad].forEach(function (t) {
      assert.match(t.sh("bash install.sh -y --truehd"), /TrueHD decoding is not available on this TV/);
      assert.equal(t.read(so), null);
      assert.doesNotMatch(t.read("tmp/gstcool.conf"), /truehddec/);
    });
  } finally { ok.done(); noCaps.done(); noLoad.done(); }
});

test("Enable stages the GStreamer 1.16 dtsdec on the C1 profile only", function () {
  var c1 = service.cxEnable(true), cx = service.cxEnable(false);
  assert.match(c1, /DTSDEC="\$APPBASE\/payload\/c1";/);
  assert.match(c1, /cp -f "\$DTSDEC\/libgstdtsdec\.so" "\$CX_DIR\/gst116\/"/);
  assert.equal(cx.indexOf("$DTSDEC"), -1);
});

test("C1 passthrough counts only an optical or ARC receiver on Pass Through", function () {
  assert.equal(service.c1PtReceiver("external_optical passThrough"), true);
  assert.equal(service.c1PtReceiver("external_arc passThrough"), true);
  // The 1.16 dtsdec decodes on Auto, unlike the webOS 25 one.
  assert.equal(service.c1PtReceiver("external_optical auto"), false);
  assert.equal(service.c1PtReceiver("tv_speaker passThrough"), false);
});

test("setPassthrough on a C1 runs the C1 steps and reports the receiver", function () {
  var script = null;
  var mocked = loadService({
    detectProfile: function () { return Promise.resolve({profile: "webos6-armel-gst116", probes: {}}); },
    rootExec: function (s) { script = s; return Promise.resolve({stdout: "PT_OUT=external_arc passThrough\nOK\n", stderr: ""}); },
    logActionResult: function () {}
  });
  return new Promise(function (resolve) {
    mocked.handlers.setPassthrough({payload: {enabled: true}, respond: resolve});
  }).then(function (response) {
    assert.equal(response.returnValue, true, response.errorText);
    assert.equal(response.receiver, true);
    assert.equal(script, service.c1PassthroughSteps(true));
    assert.match(script, /: > "\$DTS_HOME\/dtsc1\/passthrough"/);
  });
});

/* The app's switch on a temporary root: Enable's staging and the switch's steps run for
 * real, with the app's payload under the root and the boot script as the tests above run it. */
function trueHdTv() {
  var t = tv("app");
  var move = function (script) {
    return script.replace(TV_PATHS, function (p) { return p === "/usr/bin/gst-inspect-1.0" ? "gst-inspect-1.0" : t.root + p; });
  };
  // Enable writes the boot script from a base64 heredoc: its paths move too.
  var fix = function (script) {
    return move(script.replace(/(<<'B64EOF'\n)(.*)(\nB64EOF)/g, function (m, a, b64, z) {
      return a + Buffer.from(move(Buffer.from(b64, "base64").toString("utf8")), "utf8").toString("base64") + z;
    }));
  };
  var app = path.join(t.root, APP_DIR, "payload");
  write(path.join(app, "c1/libgstdtsdec.so"), "dtsdec");
  write(path.join(app, "c1/libgsttruehddec.so"), "truehddec");
  write(path.join(app, "cx/libgstlibav.so"), "libav");
  fs.mkdirSync(path.join(t.root, "var/lib/webosbrew/init.d"), {recursive: true});
  t.steps = function (script) {
    var res = sh(fix(script), {PATH: path.join(t.root, "bin") + ":" + process.env.PATH,
      GST_REGISTRY_1_0: path.join(t.root, "registry.bin"), GST_PLUGIN_PATH: "/lg/extra"});
    return res.stdout;
  };
  // What LG's player would see: the rank file, the binds, and what the last scan covered.
  t.state = function () {
    return {gstcool: t.read("tmp/gstcool.conf"), mounts: t.read("proc/mounts").split("\n").sort().filter(function (l, i, a) { return l !== a[i - 1]; }),
      scanned: t.read("inspect.path"), staged: fs.existsSync(path.join(t.thd116, "libgsttruehddec.so"))};
  };
  return t;
}

test("C1 TrueHD is off by default: Enable stages no truehddec and leaves the C1 install as it was", function () {
  var t = trueHdTv();
  try {
    assert.match(t.steps(service.cxEnable(true)), /^OK$/m);
    var s = t.state();
    assert.equal(s.staged, false);
    assert.equal(s.scanned, t.gst116 + ":/lg/extra\n");
    assert.equal(s.gstcool, "[sw_decoder]\ndts_audiodec=290\navdec_dca=290\ndtsdec=300\n\n[downmix]\nfront=1.25\ncenter=0.75\nlfe=0.75\nrear=0.75\nrear2=0.70\n");
    assert.doesNotMatch(t.read("tmp/dtsenabler.log"), /truehd/i);
  } finally { t.done(); }
});

test("the C1 TrueHD switch stages and ranks truehddec, survives Enable, and off puts everything back", function () {
  var t = trueHdTv();
  try {
    assert.match(t.steps(service.c1TrueHdSteps(true)), /^ERROR=Turn on DTS first\.$/m);
    t.steps(service.cxEnable(true));
    var before = t.state();
    assert.match(t.steps(service.c1TrueHdSteps(true)), /^OK$/m);
    var on = t.state();
    assert.equal(on.staged, true);
    assert.equal(on.scanned, t.gst116 + ":" + t.thd116 + ":/lg/extra\n");
    assert.equal(on.gstcool.replace("truehddec=300\n", ""), before.gstcool, "only the truehddec line is new");
    assert.notEqual(on.gstcool, before.gstcool);
    // An app update and Enable keep the choice.
    t.steps(service.cxEnable(true));
    assert.deepStrictEqual(t.state(), on);
    // A CX TV never keeps the 1.16 plugin, whatever the marker says.
    t.steps(service.cxEnable(false));
    assert.equal(t.state().staged, false);
    t.steps(service.cxEnable(true));
    // The registry a scan with truehddec staged leaves behind, as the TV's would list it.
    write(path.join(t.root, "registry.bin"), "stock " + t.gst116 + "/libgstdtsdec.so " + t.thd116 + "/libgsttruehddec.so");
    assert.match(t.steps(service.c1TrueHdSteps(false)), /^OK$/m);
    assert.deepStrictEqual(t.state(), before, "off is the install from before the switch");
    assert.equal(t.read(INSTALLED + "/dtsc1/truehd"), null);
    t.steps(service.cxEnable(true));
    assert.deepStrictEqual(t.state(), before, "and Enable does not bring it back");
  } finally { t.done(); }
});

test("the C1 TrueHD switch rewrites a boot script from before it existed", function () {
  var t = trueHdTv();
  try {
    t.steps(service.cxEnable(true));
    var script = path.join(t.root, INSTALLED, "cx/init_dts.sh");
    // An app update without Enable leaves the old script: this one knows nothing of truehddec.
    write(script, fs.readFileSync(script, "utf8").replace(/^THD116=.*$/mg, 'THD116=""'), 0o755);
    assert.match(t.steps(service.c1TrueHdSteps(true)), /^OK$/m);
    assert.match(t.state().gstcool, /^truehddec=300$/m);
    assert.match(t.read(INSTALLED + "/cx/init_dts.sh"), /truehd116\/libgsttruehddec\.so/);
  } finally { t.done(); }
});

test("rebootTv restarts through the Homebrew Channel and reports its refusal", function () {
  function reboot(payload) {
    var called = [];
    var m = loadService({
      logActionResult: function () { return Promise.resolve(null); },
      service: { call: function (uri, params, cb) { called.push(uri); cb({payload: payload}); } }
    });
    return new Promise(function (resolve) { m.handlers.rebootTv({payload: {}, respond: resolve}); })
      .then(function (res) { return {res: res, called: called}; });
  }
  return Promise.all([
    reboot({returnValue: true}).then(function (r) {
      assert.deepStrictEqual(r.called, ["luna://org.webosbrew.hbchannel.service/reboot"]);
      assert.equal(r.res.returnValue, true);
    }),
    reboot({returnValue: false, errorText: "Denied"}).then(function (r) {
      assert.equal(r.res.returnValue, false);
      assert.equal(r.res.errorText, "Denied");
    })
  ]);
});

test("setC1TrueHd runs on the C1 and CX profiles only", function () {
  function set(profile, stdout) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
      logActionResult: function () {}
    });
    return new Promise(function (resolve) { m.handlers.setC1TrueHd({payload: {enabled: true}, respond: resolve}); });
  }
  return Promise.all([
    set("webos6-armel-gst116", "THD_REG=1\nOK\n").then(function (res) { assert.match(res.summary, /^TrueHD decoding on \(experimental\)/); }),
    set("webos6-armel-gst116", "THD_REG=0\nOK\n").then(function (res) { assert.match(res.summary, /did not register/); }),
    set("webos6-armel-gst116", "ERROR=Turn on DTS first.\n").then(function (res) { assert.equal(res.errorText, "Turn on DTS first."); }),
    set("cx-armv7-gst114", "THD_REG=1\nOK\n").then(function (res) { assert.equal(res.returnValue, true); }),
    set("webos25-armel-gst124", "OK\n").then(function (res) { assert.equal(res.returnValue, false); })
  ]);
});

// The start of the video decoder firmware of a C1, G1, CX and GX, and of another chip's.
var O20 = require("./c1-tv").O20, OTHER_VDEC = O20.replace("o20", "m16");

Object.keys(SCRIPTS).forEach(function (kind) {
  test(kind + " boot script: dovip7parse is scanned, ranked and creates p7-dv whatever the firmware's librpu_m.so is", function () {
    var t = tv(kind);
    try {
      t.stage();
      t.stageDoviP7(O20);
      exe(path.join(t.bin, "sha256sum"), 'echo "' + "0".repeat(64) + '  $1"');
      t.run({GST_PLUGIN_PATH: "/lg/extra"});
      assert.equal(t.read("inspect.path"), t.gst116 + ":" + t.dovip7 + ":/lg/extra\n");
      assert.equal(t.read("run/dts25/p7-dv"), "");
      assert.match(t.read("tmp/gstcool.conf"), /^dovip7parse=130$/m);
    } finally { t.done(); }
  });

  test(kind + " boot script: a webOS 6 TV with another chip keeps dovip7parse with the librpu_m.so it had it with", function () {
    require("../lib/cx-constants").C1_RPU_SHA256.split("|").forEach(function (sha) {
      var t = tv(kind);
      try {
        t.stage();
        t.stageDoviP7(OTHER_VDEC);
        exe(path.join(t.bin, "sha256sum"), 'case "$1" in *librpu_m.so) echo "' + sha + '  $1" ;; esac');
        t.run({GST_PLUGIN_PATH: "/lg/extra"});
        assert.equal(t.read("run/dts25/p7-dv"), "", sha);
        assert.match(t.read("tmp/gstcool.conf"), /^dovip7parse=130$/m, sha);
      } finally { t.done(); }
    });
  });

  test(kind + " boot script: dovip7parse stays off with the video decoder of another chip, or none", function () {
    [OTHER_VDEC, null].forEach(function (vdec) {
      var t = tv(kind);
      try {
        t.stage();
        t.stageDoviP7(vdec);
        t.run({GST_PLUGIN_PATH: "/lg/extra"});
        assert.equal(t.read("inspect.path"), t.gst116 + ":/lg/extra\n");
        assert.equal(t.read("run/dts25/p7-dv"), null);
        assert.doesNotMatch(t.read("tmp/gstcool.conf"), /dovip7parse/);
        assert.match(t.read(SCRIPTS[kind].log), /P7 parser skipped: this is not the video decoder of a C1 or CX/);
      } finally { t.done(); }
    });
  });

  test(kind + " boot script: p7-dv and dovip7parse rank stay off if registry inspection fails", function () {
    var t = tv(kind);
    try {
      t.stage();
      t.stageDoviP7(O20);
      exe(path.join(t.bin, "gst-inspect-1.0"),
        'if [ "${GST_REGISTRY_UPDATE:-}" = no ]; then exit 1; fi; ' +
        'echo "${GST_PLUGIN_PATH_1_0-unset}" > "' + t.root + '/inspect.path"; ' +
        'printf "stock %s" "${GST_PLUGIN_PATH_1_0:-}" > "$GST_REGISTRY_1_0"');
      t.run({GST_PLUGIN_PATH: "/lg/extra"});
      assert.equal(t.read("run/dts25/p7-dv"), null);
      assert.doesNotMatch(t.read("tmp/gstcool.conf"), /dovip7parse/);
    } finally { t.done(); }
  });

  test(kind + " boot script: p7-dv stays off if dovip7parse could not be ranked in gstcool.conf", function () {
    var t = tv(kind);
    try {
      t.stage();
      t.stageDoviP7(O20);
      // No avdec_dca= line -> sed fails to insert dovip7parse=130.
      write(path.join(t.root, "etc/gst/gstcool.conf"), "[sw_decoder]\ndts_audiodec=290\n");
      t.run({GST_PLUGIN_PATH: "/lg/extra"});
      assert.equal(t.read("run/dts25/p7-dv"), null);
      assert.doesNotMatch(t.read("tmp/gstcool.conf"), /dovip7parse/);
    } finally { t.done(); }
  });
});

test("C1 Enable stages p7-114 matroska and dovip7parse; CX only with its switch on; Disable and Uninstall undo p7-dv", function () {
  var c1 = service.cxEnable(true), cx = service.cxEnable(false);
  assert.match(c1, /cp -f "\$APPBASE\/payload\/c1\/libgstmatroska\.so" "\$CX_DIR\/gst\/libgstmatroska\.so"/);
  assert.match(c1, /DTSDEC="\$APPBASE\/payload\/c1";/);
  assert.match(c1, /cp -f "\$DTSDEC\/libgstdovip7\.so" "\$CX_DIR\/dovip7\/"/);
  assert.match(cx, /if \[ -f "\$DTS_HOME\/dtsc1\/p7-own" \]; then\n.*cp -f "\$APPBASE\/payload\/cx-p7\/libgstdovip7\.so" "\$CX_DIR\/dovip7\/"/);
  assert.doesNotMatch(cx, /payload\/c1\/libgst(dovip7|matroska|dovifel)/);
  assert.match(service.cxDisable(), /\/run\/dts25\/p7-dv/);
  assert.match(service.cxUninstall(), /\/run\/dts25\/p7-dv/);
});

test("install.sh stages p7-114 matroska and dovip7parse on GStreamer 1.16 only, and uninstall.sh removes p7-dv", function () {
  var t = installer("1.16.2"), cx = installer("1.14.4");
  try {
    [t, cx].forEach(function (i) {
      write(path.join(i.root, "src/webos25/restore/p7-114-out/libgstmatroska.so"), "matroska-p7-114");
      write(path.join(i.root, "src/webos25/restore/p7-114-out/libgstdovip7.so"), "dovip7-114");
    });
    t.sh("bash install.sh -y");
    assert.equal(t.read("var/lib/webosbrew/dts_restore/gst/libgstmatroska.so"), "matroska-p7-114");
    assert.equal(t.read("var/lib/webosbrew/dts_restore/dovip7/libgstdovip7.so"), "dovip7-114");
    assert.match(cx.sh("bash install.sh -y"), /^(?![^]*WARNING)/);
    assert.notEqual(cx.read("var/lib/webosbrew/dts_restore/gst/libgstmatroska.so"), "matroska-p7-114");
    assert.equal(cx.read("var/lib/webosbrew/dts_restore/dovip7/libgstdovip7.so"), null);
    write(path.join(t.root, "run/dts25/p7-dv"), "");
    t.sh("bash uninstall.sh");
    assert.equal(t.read("run/dts25/p7-dv"), null);
  } finally { t.done(); cx.done(); }
});

test("install.sh --fel stages Full Dolby Vision, and a run without it or uninstall.sh takes it away", function () {
  var t = installer("1.16.2"), c2 = installer("1.18.2"), so = "var/lib/webosbrew/dts_restore/fel/libgstdovifel.so";
  try {
    [t, c2].forEach(function (i) { write(path.join(i.root, "src/webos25/restore/fel-114-out/libgstdovifel.so"), "fel-114"); });
    t.sh("bash install.sh -y");
    assert.equal(t.read(so), null, "off by default");
    // This TV has no Profile 7 parser, so the boot script leaves the plugin out and says why.
    assert.match(t.sh("bash install.sh -y --fel"), /Full Dolby Vision: not used\. .*FEL off: the P7 parser is not in use/);
    assert.equal(t.read(so), "fel-114");
    t.sh("bash install.sh -y");
    assert.equal(t.read(so), null);
    assert.match(c2.sh("bash install.sh -y --fel"), /--fel needs webOS 5 or 6/);
    assert.equal(c2.read(so), null);
    t.sh("bash install.sh -y --fel");
    write(path.join(t.root, "run/dts25/fel"), "2\n");
    t.sh("bash uninstall.sh");
    assert.equal(t.read(so), null);
    assert.equal(t.read("run/dts25/fel"), null);
  } finally { t.done(); c2.done(); }
});

test("install.sh --p7 gives a CX the profile 7 files, --fel the second layer on top, and another chip or a run without it neither", function () {
  var cx = installer("1.14.4"), dir = "var/lib/webosbrew/dts_restore/";
  function files() { return ["gst/libgstmatroska.so", "dovip7/libgstdovip7.so", "fel/libgstdovifel.so"].map(function (f) { return cx.read(dir + f); }); }
  var NONE = ["libgstmatroska.so", null, null];
  try {
    write(path.join(cx.root, "src/webos25/restore/p7-114-out/libgstmatroska.so"), "matroska-p7-114");
    ["libgstdovip7.so", "libgstdovifel.so"].forEach(function (f) { write(path.join(cx.root, "src/webos25/restore/p7-cx-out", f), "cx " + f); });
    write(path.join(cx.root, "lib/firmware/vdec.bin"), O20);
    cx.sh("bash install.sh -y");
    assert.deepEqual(files(), NONE, "off by default");
    cx.sh("bash install.sh -y --p7");
    assert.deepEqual(files(), ["matroska-p7-114", "cx libgstdovip7.so", null]);
    cx.sh("bash install.sh -y --fel");
    assert.deepEqual(files(), ["matroska-p7-114", "cx libgstdovip7.so", "cx libgstdovifel.so"]);
    cx.sh("bash install.sh -y");
    assert.deepEqual(files(), NONE);
    write(path.join(cx.root, "lib/firmware/vdec.bin"), OTHER_VDEC);
    assert.match(cx.sh("bash install.sh -y --p7 --fel"), /--p7 and --fel need a CX or GX on webOS 5/);
    assert.deepEqual(files(), NONE);
  } finally { cx.done(); }
});

/* The CX has GStreamer 1.14.4: the app carries its own TrueHD build in payload/cx-truehd,
 * and the switch checks that build loads on the TV before it stages anything. */
function cxTrueHdTv(opts) {
  opts = opts || {};
  var t = trueHdTv();
  var app = path.join(t.root, APP_DIR, "payload");
  write(path.join(app, "cx-truehd/libgsttruehddec.so"), "truehddec-114");
  write(path.join(app, "cx/libgstmatroska.so"), opts.noTrueHdCaps ? "matroska" : "matroska audio/x-true-hd A_TRUEHD");
  if (opts.cannotLoad) exe(path.join(t.bin, "gst-inspect-1.0"), "exit 1");
  return t;
}

test("CX TrueHD: Enable stages the 1.14.4 build while the switch is on, and never the 1.16 one", function () {
  var t = cxTrueHdTv();
  try {
    assert.match(t.steps(service.cxEnable(false)), /^OK$/m);
    assert.equal(t.state().staged, false, "off by default");
    assert.match(t.steps(service.c1TrueHdSteps(true, true)), /^OK$/m);
    assert.equal(t.read(INSTALLED + "/cx/truehd116/libgsttruehddec.so"), "truehddec-114");
    assert.match(t.state().gstcool, /^truehddec=300$/m);
    // An app update and Enable keep the choice, and still stage the CX build.
    t.steps(service.cxEnable(false));
    assert.equal(t.read(INSTALLED + "/cx/truehd116/libgsttruehddec.so"), "truehddec-114");
    assert.equal(t.read(INSTALLED + "/cx/gst116/libgstdtsdec.so"), null, "no 1.16 dtsdec on a CX");
    assert.match(t.steps(service.c1TrueHdSteps(false, true)), /^OK$/m);
    assert.equal(t.state().staged, false);
    assert.doesNotMatch(t.state().gstcool, /truehddec/);
  } finally { t.done(); }
});

test("CX TrueHD: the switch refuses, before it stages anything, where its prerequisites fail", function () {
  [{cannotLoad: true}, {noTrueHdCaps: true}].forEach(function (opts) {
    var t = cxTrueHdTv(opts);
    try {
      t.steps(service.cxEnable(false));
      assert.match(t.steps(service.c1TrueHdSteps(true, true)), /^ERROR=TrueHD decoding is not available on this TV\.$/m);
      assert.equal(t.state().staged, false);
      assert.equal(t.read(INSTALLED + "/dtsc1/truehd"), null, "no marker is left behind");
    } finally { t.done(); }
  });
});

test("CX TrueHD: the probe scans from a private mktemp -d directory, never a fixed /tmp path", function () {
  var app = service.cxStatusProbe(), root = fs.readFileSync(path.join(ROOT, "install.sh"), "utf8");
  assert.match(app, /THD_PROBE=\$\(mktemp -d/);
  assert.match(root, /THD_PROBE=\$\(mktemp -d/);
  [app, root].forEach(function (script) { assert.doesNotMatch(script, /thd-probe|thd_probe/); });
});

test("CX TrueHD: the status probe says whether the switch can work, and only a CX is offered it", async function () {
  var probe = service.cxStatusProbe();
  assert.ok(probe.includes('echo "THD_CX_OK=$CXTHD_OK"'));
  async function offered(profile, probes) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: probes, stderr: ""}); }
    });
    return new Promise(function (resolve) { m.handlers.status({payload: {}, respond: resolve}); })
      .then(function (r) { return r.c1TrueHdAvailable; });
  }
  assert.equal(await offered("cx-armv7-gst114", "HOOK=1\nTHD_CX_OK=1\n"), true);
  assert.equal(await offered("cx-armv7-gst114", "HOOK=1\nTHD_CX_OK=0\n"), false);
  // Once it is on, it stays visible so it can be turned off.
  assert.equal(await offered("cx-armv7-gst114", "HOOK=1\nTHD_CX_OK=0\nTHD_FLAG=1\n"), true);
  assert.equal(await offered("webos6-armel-gst116", "HOOK=1\n"), true);
});

test("CX TrueHD: the switch is shown on a CX that reports it available, hidden otherwise", function () {
  var V = require("../../js/view.js");
  var s = Object.assign({}, require("./fixtures/cx.json"), {c1TrueHdAvailable: true, hookInstalled: true});
  assert.equal(V.receiver(s).c1TrueHd.show, true);
  assert.equal(V.receiver(Object.assign({}, s, {c1TrueHdAvailable: false})).c1TrueHd.show, false);
});
