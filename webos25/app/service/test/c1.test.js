"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var {service, sh, write, exe, loadService, ROOT} = require("./helpers");

/* The C1/G1 profile adds a GStreamer 1.16 dtsdec to the CX boot script. Both copies
 * of that script (the app's and the repo-root init_dts.sh) run here against a
 * temporary root: every absolute path they touch moves under it, and mount, umount,
 * chown and gst-inspect-1.0 are stubs that record what they were asked to do. */
var TV_PATHS = /\/var\/lib\/webosbrew|\/run\/dtsc1|\/usr\/lib\/gstreamer-1\.0|\/proc\/mounts|\/proc\/aaudio|\/proc\/\[0-9\]|\/var\/tmp\/|\/etc\/gst\/|\/usr\/bin\/gst-inspect-1\.0|\/tmp\//g;

var SCRIPTS = {
  app: {
    body: function () { return service.cxInitScriptBody(); },
    dir: "var/lib/webosbrew/dtsenabler/cx",
    gst116: "var/lib/webosbrew/dtsenabler/cx/gst116",
    log: "tmp/dtsenabler.log"
  },
  root: {
    body: function () { return fs.readFileSync(path.join(ROOT, "init_dts.sh"), "utf8"); },
    dir: "var/lib/webosbrew/dts_restore",
    gst116: "var/lib/webosbrew/dts_restore/gst116",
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
  exe(path.join(bin, "mount"), 's=; t=; for a in "$@"; do s=$t; t=$a; done; echo "$s $t bind 0 0" >> "' + r + '/proc/mounts"');
  exe(path.join(bin, "umount"), 'for a in "$@"; do t=$a; done; grep -q " $t " "' + r + '/proc/mounts" || exit 1; ' +
    'grep -v " $t " "' + r + '/proc/mounts" > "' + r + '/m"; mv "' + r + '/m" "' + r + '/proc/mounts"');
  exe(path.join(bin, "chown"), "exit 0");
  exe(path.join(bin, "gst-inspect-1.0"), 'echo "${GST_PLUGIN_PATH_1_0-unset}" > "' + r + '/inspect.path"; ' +
    'printf "stock %s" "${GST_PLUGIN_PATH_1_0:-}" > "$GST_REGISTRY_1_0"');
  // One settings line, then the subscription stays open a few seconds.
  exe(path.join(bin, "luna-send"), 'echo \'{"settings":{"soundOutput":"external_optical","soundOutputDigital":"passThrough"}}\'; exec sleep 3');
  var script = path.join(r, s.dir, "init_dts.sh");
  var body = s.body().replace(TV_PATHS, function (p) {
    return p === "/usr/bin/gst-inspect-1.0" ? "gst-inspect-1.0" : r + p;
  });
  if (c1Kill) body = body.replace(/^#![^\n]*\n/, function (l) { return l + C1_KILL; });
  write(script, body, 0o755);
  return {
    root: r,
    gst116: path.join(r, s.gst116),
    stage: function () { write(path.join(r, s.gst116, "libgstdtsdec.so"), "dtsdec"); },
    run: function (env) {
      var res = sh('sh "' + script + '"', Object.assign({PATH: bin + ":" + process.env.PATH,
        GST_REGISTRY_1_0: path.join(r, "registry.bin")}, env || {}));
      assert.equal(res.status, 0, res.stderr);
      return res;
    },
    read: function (p) { return fs.existsSync(path.join(r, p)) ? fs.readFileSync(path.join(r, p), "utf8") : null; },
    done: function () { fs.rmSync(r, {recursive: true, force: true}); }
  };
}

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
    var flag = path.join(t.root, "var/lib/webosbrew/dtsc1/passthrough");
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
      write(path.join(t.root, "var/lib/webosbrew/dtsc1/passthrough"), "");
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
      fs.rmSync(path.join(t.root, "var/lib/webosbrew/dtsc1/passthrough"));
    } finally { t.done(); }
  });

  /* LG's MS12 PCM renderer as the C1 shows it: /proc/aaudio/instances/03180001 is
   * PCMREN_P0, whose status gives module id 39. Reading the first instance's prop
   * never returns, as reported on these TVs (a FIFO without a writer). */
  function renderer(type) {
    var t = tv(kind), p = path.join(t.root, "proc"), a = path.join(p, "aaudio");
    var body, flag = path.join(t.root, "var/lib/webosbrew/dtsc1/passthrough"), script = path.join(t.root, SCRIPTS[kind].dir, "init_dts.sh");
    t.renderer = function (v) {
      write(path.join(a, "module/PCMREN_P0/status"), "=== PCMREN_P0[PCMREN_P0](39) Info ===\n" +
        "= Param   : metadata type    : " + v + "\n= Working : metadata type    : 1\n");
    };
    t.cmd = function () { return t.read("proc/aaudio/instances/03180001/cmd"); };
    t.decision = function (text) {
      write(path.join(t.root, "run/dtsc1/last-decision"), (t.at = (t.at || 1700000000) + 60) + " " + text + "\n");
    };
    // The video's pipeline process has our dtsdec mapped until it exits.
    t.pipeline = function (runs) {
      if (runs) write(path.join(p, "4242/maps"), "b6f00000-b6f10000 r-xp 00000000 b3:37 99 " + t.gst116 + "/libgstdtsdec.so\n");
      else fs.rmSync(path.join(p, "4242"), {recursive: true});
    };
    t.wait = function (what, expected) {
      for (var i = 0; i < 200 && t.cmd() !== expected; i++) sh("sleep 0.05");
      assert.equal(t.cmd(), expected, what + "\n" + t.read(SCRIPTS[kind].log));
    };
    t.settle = function () { sh("sleep 1"); };
    t.renderer(type);
    write(path.join(a, "instances/03180001/prop"), "name=(string)pcmren_03180001\nid=(int)39\n");
    write(path.join(a, "instances/03180001/cmd"), "");
    write(path.join(a, "instances/041b0001/prop"), "id=(int)390\n");
    write(path.join(a, "instances/041b0001/cmd"), "");
    fs.mkdirSync(path.join(a, "instances/02100001"));
    assert.equal(sh("mkfifo '" + path.join(a, "instances/02100001/prop") + "'").status, 0);
    // The C1's busybox 1.29 timeout, and usleep.
    exe(path.join(t.root, "bin/timeout"), '[ "$1" = -t ] || exit 1; shift; exec perl -e \'alarm shift; exec @ARGV\' "$@"');
    exe(path.join(t.root, "bin/usleep"), "exec sleep 0.1");
    // Without Linux's /proc/self/stat (macOS) the watcher gets a pid no process has.
    if (!fs.existsSync("/proc/self/stat")) {
      write(path.join(p, "self-stat"), "999999 (sh) S\n");
      body = fs.readFileSync(script, "utf8").replace("/proc/self/stat", path.join(p, "self-stat"));
      write(script, body, 0o755);
    }
    write(path.join(t.root, "run/dtsc1/last-decision"), "1700000000 passthrough external_arc, passThrough\n");
    t.stage();
    write(flag, "");
    t.run();
    // Started, and past the instance that never answers.
    sh("sleep 3");
    var done = t.done;
    t.done = function () { fs.rmSync(flag, {force: true}); done(); };
    return t;
  }

  test(kind + " boot script: the PCM renderer's metadata type is 0 while DTS passes through", function () {
    var t = renderer(3);
    try {
      assert.equal(t.cmd(), "", "acted on a decision from before the watcher started");
      t.pipeline(true);
      t.decision("passthrough external_arc, passThrough");
      t.wait("not set to 0 at the passthrough start", "0x64040004 0\n");
      t.renderer(0);
      t.settle();
      assert.equal(t.cmd(), "0x64040004 0\n", "restored while the video still plays");
      t.pipeline(false);
      t.wait("old value not put back after the video", "0x64040004 3\n");
      assert.match(t.read(SCRIPTS[kind].log), /PCM renderer metadata type 3 -> 0 \(\S*\/instances\/03180001\)/);
      assert.equal(t.read("proc/aaudio/instances/041b0001/cmd"), "");
      // dtsdec decodes from mid-play on: bursts may still be queued, so not put back yet.
      t.renderer(4);
      t.pipeline(true);
      t.decision("passthrough external_optical, passThrough");
      t.wait("not set to 0 at the second passthrough start", "0x64040004 0\n");
      t.renderer(0);
      t.decision("decode sound output is tv_speaker");
      t.settle();
      assert.equal(t.cmd(), "0x64040004 0\n", "put back while bursts may still play");
      t.pipeline(false);
      t.wait("old value not put back after the second video", "0x64040004 4\n");
    } finally { t.done(); }
  });

  test(kind + " boot script: the PCM renderer is left alone when nothing passes through or it is safe", function () {
    var t = renderer(3);
    try {
      t.pipeline(true);
      t.decision("decode passthrough not enabled");
      t.settle();
      assert.equal(t.cmd(), "", "acted on a decode decision");
      [0, 1].forEach(function (v) {
        t.renderer(v);
        t.decision("passthrough external_arc, passThrough");
        t.settle();
        assert.equal(t.cmd(), "", "touched metadata type " + v);
      });
    } finally { t.done(); }
  });

  test(kind + " boot script: a PCM renderer metadata type LG changed meanwhile is not put back", function () {
    var t = renderer(3);
    try {
      t.pipeline(true);
      t.decision("passthrough external_arc, passThrough");
      t.wait("not set to 0 at the passthrough start", "0x64040004 0\n");
      t.renderer(1);
      t.pipeline(false);
      t.settle();
      assert.equal(t.cmd(), "0x64040004 0\n");
    } finally { t.done(); }
  });

  test(kind + " boot script: stopping the watcher puts the PCM renderer's metadata type back",
      {skip: !fs.existsSync("/proc/self/stat") && "needs Linux /proc"}, function () {
    var t = renderer(3);
    try {
      t.pipeline(true);
      t.decision("passthrough external_arc, passThrough");
      t.wait("not set to 0 at the passthrough start", "0x64040004 0\n");
      t.renderer(0);
      sh(service.c1WatcherStop().replace(TV_PATHS, function (p) { return t.root + p; }));
      t.wait("old value not put back after Turn off", "0x64040004 3\n");
    } finally { t.done(); }
  });
});

/* The repo-root installer, run from a copy of the repository layout it expects. */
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

test("install.sh keeps the CX-only install on other GStreamer versions", function () {
  var t = installer("1.14.4");
  try {
    assert.match(t.sh("bash install.sh -y --passthrough"), /--passthrough needs webOS 6/);
    assert.equal(t.read("var/lib/webosbrew/dts_restore/gst116"), null);
    assert.equal(t.read("var/lib/webosbrew/dtsc1/passthrough"), null);
    assert.doesNotMatch(t.read("tmp/gstcool.conf"), /dtsdec=/);
  } finally { t.done(); }
});

test("Enable stages the GStreamer 1.16 dtsdec on the C1 profile only", function () {
  var c1 = service.cxEnable(true), cx = service.cxEnable(false);
  assert.match(c1, /cp -f "\$APPBASE\/payload\/c1\/libgstdtsdec\.so" "\/var\/lib\/webosbrew\/dtsenabler\/cx\/gst116\/"/);
  assert.equal(cx.indexOf("payload/c1"), -1);
  // A CX TV, or a C1 whose copy failed, keeps no stale 1.16 plugin around.
  [c1, cx].forEach(function (s) { assert.match(s, /rm -rf "\/var\/lib\/webosbrew\/dtsenabler\/cx\/gst116"/); });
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
    assert.match(script, /: > "\/var\/lib\/webosbrew\/dtsc1\/passthrough"/);
  });
});
