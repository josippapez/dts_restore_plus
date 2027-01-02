"use strict";

/* DTS from HDMI devices on a C1 or G1: the switch's own shell and init_4.4.sh run against a TV made of
 * temp files. systemctl acts like systemd on 03.53.45: a new eim reads the drop-in only after
 * daemon-reload, and its library can only list DTS once extinput-integration started after it. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var {service, sh, write, exe, rmTree, loadService, ROOT, APP_DIR, INSTALLED} = require("./helpers");
var {until} = require("./renderer-tv");
var {hd44HdmiSteps, hd44HdmiPrereq, hd44HdmiProbe, hd44HoldSteps, hd44HoldPrereq, hd44OutputNow} = require("../lib/hd44");
var {c1PassthroughSteps, hd44RefreshSteps} = require("../lib/cx-shell");
var CX_DIRS_NOW = require("../lib/cx-constants").CX_DIRS_NOW;

var BUILD = "#1 SMP PREEMPT Sat Sep 13 08:10:48 UTC 2025";
var PARAMS = ["hdmi", "hdmi_route", "hdmi_commands", "hdmi_restarts", "hdmi_hold_ms", "hdmi_holds", "hdmi_pcm_holds", "hdmi_hold_passed",
  "hdmi_optical", "hdmi_optical_again", "hdmi_optical_out", "hdmi_optical_to",
  "hdmi_optical_packs", "hdmi_optical_ms", "hdmi_optical_fed", "hdmi_optical_blocked", "hdmi_optical_empty"];
var RESTARTS = ["daemon-reload", "reset-failed eim", "restart eim", "restart extinput-integration"];

function tv(t) {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-hdmi44-")));
  var bin = path.join(r, "bin"), params = path.join(r, "sys/module/earc_route/parameters");
  var home = path.join(r, INSTALLED), dir = path.join(home, "dts25/4.4"), payload = path.join(r, APP_DIR, "payload/4.4");
  var file = function (p) { return path.join(r, p); };
  var read = function (p) { p = path.resolve(r, p); return fs.existsSync(p) ? fs.readFileSync(p, "utf8").trim() : null; };
  // The root stands in as \0 while mapping: on Linux it is under /tmp/, a TV path itself.
  function map(s) {
    return s.split(r).join("\0").replace(/(^|[^\0\w.}])(\/(?:var\/lib\/webosbrew|media\/developer|usr\/palm|usr\/lib|run|sys\/module|etc|tmp|proc(?!\/self))(?=[\/ ;"]|$))/gm, "$1\0$2")
      .replace(/\/usr\/bin\/gst-inspect/g, "gst-inspect").split("\0").join(r);
  }
  fs.mkdirSync(file("tmp"));
  write(path.join(dir, "enabled"), "");
  write(path.join(dir, "ddp-test"), "2\n");
  ["libgstdtsdec.so", "earc_route-4.4.ko", "earc_route-4.4-cx.ko", "libedidhdmi.so"].forEach(function (f) { write(path.join(payload, f), f); });
  // Like the real one: the C1's and the CX's build have one vermagic, so it refuses when both are beside it.
  write(path.join(payload, "earc-route-load.sh"), 'set -- "${0%/*}"/earc_route-*.ko; [ $# = 1 ] || { echo "REFUSED: $# match this kernel"; exit 1; }; mkdir -p "' + params + '"; cd "' + params + '"; for p in ' + PARAMS.join(" ") + "; do echo 0 > $p; done; echo loaded");
  // The watcher's own pid, with a folder in this TV's /proc, also where there is no /proc/self/stat (macOS).
  write(path.join(payload, "init_4.4.sh"), map(fs.readFileSync(path.join(ROOT, "webos25/restore/init_4.4.sh"), "utf8"))
    .replace("read -r WPID _ < /proc/self/stat", "WPID=$(exec sh -c 'echo $PPID'); mkdir -p \"" + r + '/proc/$WPID"'));
  fs.copyFileSync(path.join(payload, "init_4.4.sh"), path.join(dir, "init_4.4.sh"));
  write(file("etc/systemd/system/eim.service"), "[Service]\nEnvironmentFile=-/var/systemd/system/env/eim.env\n" +
    "Environment=LD_PRELOAD=$LD_PRELOAD:/usr/lib/libsystrim.so.3\nExecStart=/usr/sbin/eim\nRestart=on-failure\n");
  exe(path.join(bin, "uname"), 'case "$1" in -v) cat "' + r + '/build" ;; *) echo 4.4.84-229.kcl4tv.6 ;; esac');
  exe(path.join(bin, "nyx-cmd"), 'cat "' + r + '/hardware"');
  exe(path.join(bin, "timeout"), '[ "$1" = -t ] || exit 1; shift 2; exec "$@"');
  // A subscription has a line for each change, until LG's service goes, the TV restarts or somebody ends it.
  exe(path.join(bin, "luna-send"), 'case "$*" in *getActivePipelines*) cat "' + r + '/pipelines" ;;\n' +
    '*subscribe*) cd "' + r + '" || exit; rm -f ended; was=; while [ -d run ] && [ ! -f ended ]; do now=$(cat sound 2>/dev/null)\n' +
    '  [ "$now" = "$was" ] || { was=$now; [ -n "$now" ] || exit 0; echo "$now"; }; /bin/sleep 0.03; done ;;\n' +
    '*getSystemSettings*) cat "' + r + '/sound" 2>/dev/null ;; esac');
  exe(path.join(bin, "sleep"), "exec /bin/sleep 0.02");
  ["sync", "chown", "umount"].forEach(function (f) { exe(path.join(bin, f), "exit 0"); });
  exe(path.join(bin, "pkill"), ': > "' + r + '/ended"');
  // With "crash" there, an eim that has our library comes back with another pid each time it is asked for.
  exe(path.join(bin, "pidof"), '[ "$1" = eim ] || exit 1; cd "' + r + '"; p=$(cat eim.pid)\n' +
    'if [ -f crash ] && grep -q libedidhdmi "proc/$p/maps"; then mv "proc/$p" "proc/$((p + 1))"; p=$((p + 1)); echo "$p" > eim.pid; fi\necho "$p"');
  exe(path.join(bin, "systemctl"), 'cd "' + r + '"; D=run/systemd/system/eim.service.d/dtsenabler.conf; I=sys/module/earc_route/parameters/hdmi\n' +
    '[ "$1" = is-active ] && { [ -f booted ]; exit; }\n' +
    'echo "$* hdmi=$(cat $I 2>/dev/null)" >> calls\n' +
    'case "$*" in\n' +
    '  daemon-reload) if [ -f $D ]; then cp $D loaded; else rm -f loaded; fi ;;\n' +
    '  "restart eim") p=$(($(cat eim.pid) + 10)); mkdir -p proc/$p; { echo /usr/sbin/eim; [ ! -f loaded ] || cat loaded; } > proc/$p/maps; echo $p > eim.pid; rm -f listing ;;\n' +
    '  "restart extinput-integration") if [ -f receiver ] && grep -q libedidhdmi "proc/$(cat eim.pid)/maps" && [ "$(cat $I)" != 0 ]; then mkdir -p run/dts25; W=" and DTS-HD"; [ "$(cat "${I}_optical")" != 1 ] || W=; echo "hdmi$(cat $I): DTS$W" > run/dts25/edidhdmi; fi ;;\n' +
    'esac');
  var self = {
    r: r, home: home, dir: dir, payload: payload, params: params, read: read, map: map,
    set: function (name, text) { write(file(name), text); },
    sound: function (output, mode) { self.set("sound", '{"returnValue":true,"settings":{"soundOutput":"' + output + '","soundOutputDigital":"' + mode + '"}}\n'); },
    // The TV as it starts: LG's own eim, nothing in /run or in the module.
    restart: function (id) {
      ["run", "proc", "loaded", "calls"].forEach(function (d) { fs.rmSync(file(d), {recursive: true, force: true}); });
      write(file("proc/mounts"), "");
      write(file("proc/sys/kernel/random/boot_id"), id + "\n");
      write(file("proc/100/maps"), "/usr/sbin/eim\n");
      write(file("eim.pid"), "100\n");
      PARAMS.forEach(function (p) { write(path.join(params, p), "0\n"); });
    },
    // A receiver on optical with DTS picked on the Sound screen: no DTS-HD, so nothing has loaded the module.
    optical: function () {
      fs.rmSync(path.join(dir, "enabled"));
      fs.rmSync(path.join(r, "sys"), {recursive: true});
      write(path.join(home, "dtsc1/passthrough"), "");
      self.sound("external_optical", "passThrough");
    },
    toOptical: function () { return read(path.join(params, "hdmi_optical")); },
    run: function (script) {
      var res = sh(map(script), {PATH: bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
      var kv = {};
      res.stdout.split("\n").forEach(function (l) { var i = l.indexOf("="); if (i > 0) kv[l.slice(0, i)] = l.slice(i + 1); });
      kv.ok = /^OK$/m.test(res.stdout);
      return kv;
    },
    press: function (input) { return self.run(hd44HdmiSteps(input)); },
    pressHold: function (on) { return self.run(hd44HoldSteps(on)); },
    holdMs: function () { return read(path.join(params, "hdmi_hold_ms")); },
    // As the boot script's last line and Apply run it.
    boot: function () { return self.run('sh "' + dir + '/init_4.4.sh" </dev/null'); },
    // Settled: the background run of init_4.4.sh is over.
    calls: function () { var c = read("calls"); return c ? c.split("\n") : []; },
    verbs: function () { return self.calls().map(function (c) { return c.replace(/ hdmi=.*/, ""); }); },
    hdmi: function () { return read(path.join(params, "hdmi")); },
    marker: function () { return read(path.join(dir, "hdmi-dts")); },
    dropin: function () { return read("run/systemd/system/eim.service.d/dtsenabler.conf"); },
    log: function () { return read(path.join(home, "log/hd-4.4.log")) || ""; },
    // Nothing of ours in LG's services or in the module.
    stock: function () {
      assert.deepStrictEqual([self.marker(), self.hdmi(), self.dropin(), read(path.join(dir, "hdmi-dts.trying"))], [null, "0", null, null]);
      assert.doesNotMatch(read("proc/" + read("eim.pid") + "/maps"), /libedidhdmi/, "eim runs as LG made it");
    }
  };
  self.set("build", BUILD + "\n");
  self.set("hardware", "HE_DTV_W21O_AFABATAA\n");
  self.set("pipelines", '[ { "type": "avconnector" } ]\n');
  self.set("booted", "");
  self.set("receiver", "");
  self.sound("external_arc", "passThrough");
  self.restart("boot-1");
  t.after(function () { ["enabled", "hdmi-dts"].forEach(function (f) { fs.rmSync(path.join(dir, f), {force: true}); }); rmTree(r); });
  return self;
}

test("on names the input in the module, then gives eim the library and restarts extinput-integration after it", function (t) {
  var v = tv(t), kv = v.press(3);
  assert.deepStrictEqual([kv.ERROR, kv.ok, kv.HDMI_INPUT, kv.HDMI_SET, kv.HDMI_LIST], [undefined, true, "3", "3", "hdmi3: DTS and DTS-HD"]);
  assert.deepStrictEqual(v.calls(), RESTARTS.map(function (c) { return c + " hdmi=3"; }), "the module first: the library reads it");
  assert.strictEqual(v.marker(), "3");
  assert.strictEqual(v.dropin(), "[Service]\nEnvironment=LD_PRELOAD=" + v.dir + "/libedidhdmi.so:/usr/lib/libsystrim.so.3", "LG's own preload stays");
  assert.strictEqual(v.read(path.join(v.dir, "libedidhdmi.so")), "libedidhdmi.so");
  assert.strictEqual(v.read(path.join(v.dir, "hdmi-dts.trying")), null);
  assert.match(v.log(), /HDMI DTS on for HDMI 3$/);
});

test("LG's services restart only when the input changes", function (t) {
  var v = tv(t);
  v.press(1);
  v.press(1);
  v.boot();
  until("the second run is over", function () { return !v.read("run/dts25/hdmi.lock"); });
  sh("sleep 0.5");
  assert.deepStrictEqual(v.verbs(), RESTARTS);
  var kv = v.press(4);
  assert.deepStrictEqual([kv.HDMI_SET, kv.HDMI_LIST, v.marker(), v.hdmi()], ["4", "hdmi4: DTS and DTS-HD", "4", "4"]);
  assert.deepStrictEqual(v.verbs(), RESTARTS.concat(RESTARTS), "the old input's list has to go too");
});

test("off puts the module's input to 0 and starts eim as LG made it", function (t) {
  var v = tv(t);
  assert.strictEqual(v.press(0).ok, true);
  assert.deepStrictEqual(v.verbs(), [], "off already: nothing restarts");
  v.press(2);
  var kv = v.press(0);
  assert.deepStrictEqual([kv.ok, kv.ERROR, kv.HDMI_INPUT, kv.HDMI_SET, kv.HDMI_LIST], [true, undefined, "", "", ""]);
  v.stock();
  assert.deepStrictEqual(v.calls().slice(4), RESTARTS.map(function (c) { return c + " hdmi=0"; }));
});

function refusal(v) {
  return v.run(CX_DIRS_NOW + "\n" + hd44OutputNow() + "\n" + hd44HdmiPrereq() + '\necho "HDMI_NO=$HDMI_NO"').HDMI_NO;
}

test("the switch says why it can't work and touches nothing", function (t) {
  var why = {
    "Not available on this TV.": function (v) { v.set("hardware", "HE_DTV_W21U_AFADATAA\n"); },
    "Only works with TV firmware 03.53.45 so far.": function (v) { v.set("build", "#1 SMP PREEMPT Wed Nov 20 2024\n"); },
    "Pick DTS-HD on the Sound screen first.": function (v) { fs.unlinkSync(path.join(v.dir, "enabled")); },
    "Pick DTS on the Sound screen first.": function (v) { v.optical(); fs.rmSync(path.join(v.home, "dtsc1"), {recursive: true}); },
    "Needs a receiver on eARC or optical as the sound output.": function (v) { v.sound("tv_speaker", "passThrough"); },
    "Needs the kernel module, which isn't loaded. Use Restart TV in More settings.": function (v) { fs.rmSync(path.join(v.r, "sys"), {recursive: true}); },
    "The TV still runs the last version's kernel module. Use Restart TV in More settings.": function (v) { fs.unlinkSync(path.join(v.params, "hdmi")); },
    "The app is incomplete. Install it again.": function (v) { fs.unlinkSync(path.join(v.payload, "libedidhdmi.so")); }
  };
  Object.keys(why).forEach(function (text) {
    var v = tv(t);
    why[text](v);
    assert.strictEqual(refusal(v), text, "asked before it is offered");
    var kv = v.press(1);
    assert.deepStrictEqual([kv.ERROR, kv.ok, v.marker(), v.dropin()], [text, false, null, null]);
    assert.deepStrictEqual(v.verbs(), []);
  });
  var good = tv(t);
  assert.strictEqual(refusal(good), "");
});

test("on optical a module of the last version needs a restart, with DTS and with DTS-HD picked", function (t) {
  var old = "The TV still runs the last version's kernel module. Use Restart TV in More settings.", v = tv(t);
  fs.unlinkSync(path.join(v.params, "hdmi_optical"));
  assert.strictEqual(refusal(v), "", "eARC needs nothing new of it");
  v.sound("external_optical", "passThrough");
  assert.strictEqual(refusal(v), old);
  v.optical();
  assert.strictEqual(refusal(v), "", "not loaded: the switch loads it");
  write(path.join(v.params, "hdmi"), "0\n");
  assert.strictEqual(refusal(v), old);
});

// A C1 with a receiver on optical could turn it on when it couldn't do anything there (#186).
test("only the TV's speakers refuse it, and off always works", function (t) {
  var v = tv(t);
  // LG saves Digital Sound Output for each input, so Auto here says nothing about the HDMI input.
  v.sound("external_arc", "auto");
  assert.strictEqual(refusal(v), "");
  v.set("sound", "");
  assert.strictEqual(refusal(v), "", "LG doesn't answer");
  v.sound("tv_speaker", "passThrough");
  assert.strictEqual(refusal(v), "Needs a receiver on eARC or optical as the sound output.");
  v.sound("external_arc", "passThrough");
  assert.strictEqual(v.press(2).ok, true);
  v.sound("external_optical", "passThrough");
  assert.strictEqual(v.press(0).ok, true);
  v.stock();
});

test("nothing changes while a film plays", function (t) {
  var v = tv(t);
  v.press(1);
  v.set("pipelines", '[ { "type" : "media", "id": "x" } ]\n');
  [2, 0].forEach(function (input) {
    assert.strictEqual(v.press(input).ERROR, "A video is playing. Stop it, then try again.");
    assert.deepStrictEqual([v.marker(), v.hdmi(), v.verbs().length], ["1", "1", 4]);
  });
});

test("an eim that keeps crashing with the library gets its own start back", function (t) {
  var v = tv(t);
  v.set("crash", "");
  var kv = v.press(1);
  assert.strictEqual(kv.ERROR, "It was turned off again: LG's HDMI service did not start with it.");
  v.stock();
  assert.deepStrictEqual(v.verbs(), RESTARTS.concat(RESTARTS));
  assert.match(v.log(), /HDMI DTS failed: LG's HDMI service did not start with it\n.*HDMI DTS off$/);
});

test("LG's services are left alone when the module refuses the input", function (t) {
  var v = tv(t);
  // A write to it fails, as with the module's ENODEV.
  fs.unlinkSync(path.join(v.params, "hdmi"));
  fs.mkdirSync(path.join(v.params, "hdmi"));
  assert.strictEqual(v.press(1).ERROR, "It was turned off again: the kernel module does not take it on this TV.");
  assert.deepStrictEqual([v.marker(), v.dropin(), v.verbs()], [null, null, []]);
});

test("each boot sets it up again once LG's services have started and no film plays", function (t) {
  var v = tv(t);
  v.press(2);
  v.restart("boot-2");
  fs.unlinkSync(path.join(v.r, "booted"));
  v.boot();
  sh("sleep 0.3");
  assert.deepStrictEqual([v.verbs(), v.hdmi()], [[], "0"], "LG's services are still starting");
  v.set("pipelines", '[ { "type": "media" } ]\n');
  v.set("booted", "");
  until("it waits for the film", function () { return /HDMI DTS waits until the film is over$/.test(v.log()); });
  assert.deepStrictEqual(v.verbs(), []);
  v.set("pipelines", "[]\n");
  until("set up", function () { return /HDMI DTS on for HDMI 2$/.test(v.log()) && v.read("run/dts25/hdmi-dts") === "2"; });
  assert.deepStrictEqual([v.verbs(), v.hdmi(), v.marker()], [RESTARTS, "2", "2"]);
  assert.strictEqual(v.run(CX_DIRS_NOW + "\n" + hd44HdmiProbe()).HDMI_SET, "2");
});

test("boot turns it off when the TV went down while it was being turned on", function (t) {
  var v = tv(t);
  v.press(2);
  write(path.join(v.dir, "hdmi-dts.trying"), "boot-1\n");
  v.restart("boot-2");
  v.boot();
  v.stock();
  assert.deepStrictEqual(v.verbs(), []);
  assert.match(v.log(), /HDMI DTS off: the TV went down while it was being turned on\n/);
});

test("the choice waits for a restart while the last version's module is loaded", function (t) {
  var v = tv(t);
  v.press(2);
  v.restart("boot-2");
  fs.unlinkSync(path.join(v.params, "hdmi"));
  v.boot();
  assert.deepStrictEqual([v.marker(), v.dropin(), v.verbs()], ["2", null, []]);
  assert.match(v.log(), /HDMI DTS waits: earc_route is not loaded, or from an older version$/);
});

test("boot without the choice leaves LG's services and the module alone", function (t) {
  var v = tv(t);
  v.boot();
  sh("sleep 0.3");
  v.stock();
  assert.deepStrictEqual(v.verbs(), []);
  assert.doesNotMatch(v.log(), /HDMI DTS/);
});

["hd44Steps", "cxDisable", "cxUninstall"].forEach(function (name) {
  test(name + " turns it off too and forgets the input", function (t) {
    var v = tv(t);
    v.press(1);
    v.pressHold(true);
    v.run(name === "hd44Steps" ? service.hd44Steps(false) : service[name]());
    v.stock();
    assert.deepStrictEqual([v.holdMs(), v.read(path.join(v.dir, "hdmi-hold"))], ["0", null]);
    assert.deepStrictEqual(v.verbs(), RESTARTS.concat(RESTARTS));
    v.restart("boot-2");
    if (name !== "cxUninstall") v.boot();
    assert.deepStrictEqual(v.verbs(), []);
  });
});

test("Prevent short dropouts is off until it is pressed, and restarts none of LG's services", function (t) {
  var v = tv(t), hold = path.join(v.dir, "hdmi-hold");
  v.press(1);
  assert.deepStrictEqual([v.holdMs(), v.read(hold)], ["0", null]);
  // It is allowed while a film plays: only the module's parameter changes.
  v.set("pipelines", '[ { "type": "media" } ]\n');
  var kv = v.pressHold(true);
  assert.deepStrictEqual([kv.ERROR, kv.ok, kv.HOLD, kv.HOLD_MS, v.holdMs(), v.read(hold)], [undefined, true, "1", "150", "150", ""]);
  kv = v.pressHold(false);
  assert.deepStrictEqual([kv.ERROR, kv.ok, kv.HOLD, kv.HOLD_MS, v.holdMs(), v.read(hold)], [undefined, true, "0", "0", "0", null]);
  assert.deepStrictEqual([v.verbs(), v.hdmi(), v.marker()], [RESTARTS, "1", "1"], "DTS from HDMI devices stays on");
});

test("Prevent short dropouts comes back at each boot, before the module gets its input", function (t) {
  var v = tv(t);
  v.press(2);
  v.pressHold(true);
  v.restart("boot-2");
  assert.strictEqual(v.holdMs(), "0");
  v.boot();
  until("set up", function () { return v.read("run/dts25/hdmi-dts") === "2"; });
  assert.deepStrictEqual([v.holdMs(), v.hdmi()], ["150", "2"]);
  var on = fs.readFileSync(path.join(v.dir, "init_4.4.sh"), "utf8").split("hd44_hdmi_on() {")[1];
  assert.ok(on.indexOf("hd44_hdmi_hold\n") >= 0 && on.indexOf("hd44_hdmi_hold\n") < on.indexOf('/hdmi" || return 1'));
  // The choice outlasts another input, and DTS from HDMI devices being off.
  v.press(0);
  v.press(3);
  assert.deepStrictEqual([v.holdMs(), v.hdmi()], ["150", "3"]);
});

test("Prevent short dropouts says why it can't be turned on", function (t) {
  var no = function (v) { return v.run(CX_DIRS_NOW + "\n" + hd44OutputNow() + "\n" + hd44HdmiPrereq() + "\n" + hd44HoldPrereq() + '\necho "HOLD_NO=$HOLD_NO"').HOLD_NO; };
  var v = tv(t);
  var refused = function (text) {
    assert.strictEqual(no(v), text);
    assert.deepStrictEqual([v.pressHold(true).ERROR, v.read(path.join(v.dir, "hdmi-hold"))], [text, null]);
  };
  refused("Turn on DTS from HDMI devices first.");
  v.press(1);
  assert.strictEqual(no(v), "");
  fs.unlinkSync(path.join(v.params, "hdmi_hold_ms"));
  refused("The TV still runs the last version's kernel module. Use Restart TV in More settings.");
  v.press(2);
  assert.strictEqual(v.hdmi(), "2", "a module without it still plays DTS");
  v.set("build", "#1 SMP PREEMPT Wed Nov 20 2024\n");
  refused("Only works with TV firmware 03.53.45 so far.");
});

test("a boot takes a newer library from the updated app", function (t) {
  var v = tv(t);
  v.press(1);
  write(path.join(v.payload, "libedidhdmi.so"), "newer");
  var before = fs.statSync(path.join(v.dir, "libedidhdmi.so")).ino;
  v.boot();
  assert.strictEqual(v.read(path.join(v.dir, "libedidhdmi.so")), "newer");
  assert.notStrictEqual(fs.statSync(path.join(v.dir, "libedidhdmi.so")).ino, before, "a running eim keeps the file it has");
});

var toOptical = function (v, want) { until("hdmi_optical is " + want, function () { return v.toOptical() === want; }); };

test("optical with DTS picked: the switch brings its files, loads the module and leaves LG's player alone", function (t) {
  var v = tv(t);
  v.optical();
  fs.rmSync(v.dir, {recursive: true});
  assert.strictEqual(refusal(v), "");
  var kv = v.press(1);
  assert.deepStrictEqual([kv.ERROR, kv.ok, kv.HDMI_INPUT, kv.HDMI_SET, kv.HDMI_LIST], [undefined, true, "1", "1", "hdmi1: DTS"],
    "the library saw hdmi_optical: no DTS-HD on the list");
  assert.deepStrictEqual([v.hdmi(), v.toOptical(), v.verbs()], ["1", "1", RESTARTS]);
  assert.match(v.log(), /earc_route: loaded\n/);
  var kept = ["enabled", "ddp-test"].map(function (f) { return v.read(path.join(v.dir, f)); })
    .concat(["dts25/passthrough", "dts25/passthrough-hd"].map(function (f) { return v.read(path.join(v.home, f)); }), v.read("run/dts25/renderer.pid"));
  assert.deepStrictEqual(kept, [null, null, null, null, null], "nothing of DTS-HD");
  assert.doesNotMatch(v.log(), /regist|rank/);
});

test("DTS goes to optical only while LG says Pass Through to optical alone", function (t) {
  var v = tv(t);
  v.optical();
  v.press(1);
  [["external_optical", "auto"], ["external_optical", "pcm"], ["tv_external_speaker", "passThrough"], ["tv_speaker", "passThrough"],
    ["external_arc", "passThrough"]].forEach(function (out) {
    v.sound(out[0], out[1]);
    toOptical(v, "0");
    v.sound("external_optical", "passThrough");
    toOptical(v, "1");
  });
  v.set("sound", "");
  toOptical(v, "0");
  assert.deepStrictEqual([v.hdmi(), v.marker(), v.verbs()], ["1", "1", RESTARTS], "the input stays, and LG's services are left alone");
});

test("on eARC and with the switch off hdmi_optical stays 0", function (t) {
  var v = tv(t);
  v.boot();
  v.press(1);
  sh("sleep 0.3");
  assert.strictEqual(v.toOptical(), "0", "eARC");
  v.sound("external_optical", "passThrough");
  toOptical(v, "1");
  v.press(0);
  sh("sleep 0.3");
  assert.strictEqual(v.toOptical(), "0", "off, and DTS-HD's watcher still runs");
});

test("optical: each boot loads the module and sets it up again, without DTS-HD", function (t) {
  var v = tv(t);
  v.optical();
  v.press(1);
  v.restart("boot-2");
  fs.rmSync(path.join(v.r, "sys"), {recursive: true});
  v.boot();
  until("set up", function () { return v.read("run/dts25/hdmi-dts") === "1"; });
  assert.deepStrictEqual([v.hdmi(), v.toOptical(), v.read("run/dts25/edidhdmi")], ["1", "1", "hdmi1: DTS"]);
  assert.deepStrictEqual([v.read(path.join(v.home, "dts25/passthrough")), v.read("run/dts25/renderer.pid")], [null, null]);
  assert.doesNotMatch(v.log(), /regist|rank/);
});

test("optical: off, and Let the TV decode it, take all of it back", function (t) {
  [function (v) { return v.press(0); }, function (v) { return v.run(c1PassthroughSteps(false, false)); }].forEach(function (off) {
    var v = tv(t);
    v.optical();
    v.press(1);
    assert.strictEqual(off(v).ok, true);
    v.stock();
    assert.strictEqual(v.toOptical(), "0");
    until("its watcher is gone", function () { return !v.read("run/dts25/watcher.pid"); });
    v.restart("boot-2");
    fs.rmSync(path.join(v.r, "sys"), {recursive: true});
    v.boot();
    assert.deepStrictEqual([v.verbs(), v.hdmi()], [[], null], "the next boot loads nothing");
  });
});

test("Let the TV decode it leaves DTS from HDMI devices of DTS-HD on", function (t) {
  var v = tv(t);
  v.press(1);
  write(path.join(v.home, "dtsc1/passthrough"), "");
  v.run(c1PassthroughSteps(false, false));
  assert.deepStrictEqual([v.marker(), v.hdmi()], ["1", "1"]);
});

test("Apply after an app update takes the new files for a choice on optical too", function (t) {
  var v = tv(t);
  v.optical();
  v.press(1);
  write(path.join(v.payload, "libedidhdmi.so"), "newer");
  v.run(CX_DIRS_NOW + "\nlog() { :; }\n" + hd44RefreshSteps());
  assert.strictEqual(v.read(path.join(v.dir, "libedidhdmi.so")), "newer");
  v.press(0);
  write(path.join(v.payload, "libedidhdmi.so"), "newest");
  v.run(CX_DIRS_NOW + "\nlog() { :; }\n" + hd44RefreshSteps());
  assert.strictEqual(v.read(path.join(v.dir, "libedidhdmi.so")), "newer", "without a choice they stay");
});

function call(method, payload, stdout, profile) {
  var ran = [];
  var m = loadService({
    detectProfile: function () { return Promise.resolve({profile: profile || "webos6-armel-gst116", probes: {}}); },
    rootExec: function (cmd) { ran.push(cmd); return Promise.resolve({stdout: stdout, stderr: ""}); },
    logActionResult: function () {}
  });
  return new Promise(function (resolve) {
    m.handlers[method]({payload: payload, respond: function (r) { r.ran = ran; resolve(r); }});
  });
}

test("setHdmiDts on a C1 takes only an input from 1 to 4 and says what comes next", async function () {
  var set = function (payload, stdout, profile) { return call("setHdmiDts", payload, stdout, profile); };
  for (var bad of [undefined, 0, 5, "1", "1; reboot", 1.5]) {
    var no = await set({enabled: true, input: bad}, "");
    assert.deepStrictEqual([no.returnValue, no.errorText, no.ran], [false, "Pick an HDMI input from 1 to 4.", []]);
  }
  var on = await set({enabled: true, input: 2}, "HDMI_INPUT=2\nHDMI_SET=2\nHDMI_LIST=hdmi2: DTS and DTS-HD\nOK\n");
  assert.deepStrictEqual([on.returnValue, on.input], [true, 2]);
  assert.match(on.summary, /^DTS from HDMI 2 on \(experimental\)\. Restart the device/);
  assert.match(on.ran[0], /HD44=hdmi HD44_INPUT=2 sh/);
  assert.match((await set({enabled: true, input: 2}, "HDMI_INPUT=2\nHDMI_SET=2\nHDMI_LIST=\nOK\n")).summary, /It starts once a receiver on eARC or optical is on/);
  assert.match((await set({enabled: true, input: 2}, "HDMI_INPUT=2\nHDMI_SET=2\nHDMI_LIST=hdmi2: no room for DTS\nOK\n")).summary, /no room for DTS\. Try another input/);
  assert.strictEqual((await set({enabled: true, input: 2}, "HDMI_INPUT=2\nHDMI_SET=\nOK\n")).returnValue, false, "eim without the library is not success");
  assert.strictEqual((await set({enabled: true, input: 2}, "ERROR=Why.\nHDMI_SET=2\n")).errorText, "Why.");
  assert.match((await set({enabled: false}, "HDMI_INPUT=\nHDMI_SET=\nOK\n")).summary, /^DTS from HDMI devices off/);
  assert.strictEqual((await set({enabled: false}, "HDMI_INPUT=\nHDMI_SET=0\nOK\n")).returnValue, false, "eim still has the library");
  var cx = await set({enabled: true, input: 1}, "OK\n", "cx-armv7-gst114");
  assert.deepStrictEqual([cx.returnValue, cx.ran], [false, []]);
});

test("setHdmiHold believes only the module", async function () {
  var on = await call("setHdmiHold", {enabled: true}, "HOLD=1\nHOLD_MS=150\nOK\n");
  assert.deepStrictEqual([on.returnValue, on.enabled], [true, true]);
  assert.match(on.summary, /plays noise or nothing, turn it off again/);
  assert.strictEqual((await call("setHdmiHold", {enabled: false}, "HOLD=0\nHOLD_MS=0\nOK\n")).returnValue, true);
  assert.strictEqual((await call("setHdmiHold", {enabled: false}, "HOLD=0\nHOLD_MS=\nOK\n")).returnValue, true, "no module, nothing to turn off");
  assert.strictEqual((await call("setHdmiHold", {enabled: true}, "HOLD=1\nHOLD_MS=0\nOK\n")).returnValue, false);
  assert.strictEqual((await call("setHdmiHold", {enabled: false}, "HOLD=0\nHOLD_MS=150\nOK\n")).returnValue, false);
  assert.strictEqual((await call("setHdmiHold", {enabled: true}, "ERROR=Why.\nHOLD=1\nHOLD_MS=150\n")).errorText, "Why.");
  var cx = await call("setHdmiHold", {enabled: true}, "OK\n", "cx-armv7-gst114");
  assert.deepStrictEqual([cx.returnValue, cx.ran], [false, []]);
  var s = await call("status", {}, "HOOK=1\nHDMI_INPUT=2\nHDMI_SET=2\nHOLD=1\nHOLD_MS=150\nHOLD_NO=\n");
  assert.deepStrictEqual([s.hdmiHoldRequested, s.hdmiHoldReady, s.hdmiHoldRefusal], [true, true, ""]);
  s = await call("status", {}, "HOOK=1\nHDMI_INPUT=2\nHDMI_SET=0\nHOLD=1\nHOLD_MS=0\nHOLD_NO=Why.\n");
  assert.deepStrictEqual([s.hdmiHoldRequested, s.hdmiHoldReady, s.hdmiHoldRefusal], [true, false, "Why."]);
});

test("a C1's status has the input, whether it is set up, and why the switch can't be used", async function () {
  var s = await call("status", {}, "HOOK=1\nHDMI_INPUT=2\nHDMI_SET=2\nHDMI_LIST=hdmi2: DTS\nHDMI_NO=\n");
  assert.deepStrictEqual([s.hdmiDtsRequested, s.hdmiDtsInput, s.hdmiDtsReady, s.hdmiDtsList, s.hdmiDtsRefusal], [true, 2, true, "hdmi2: DTS", ""]);
  s = await call("status", {}, "HOOK=1\nHDMI_INPUT=2\nHDMI_SET=0\nHDMI_NO=Why.\n");
  assert.deepStrictEqual([s.hdmiDtsReady, s.hdmiDtsRefusal], [false, "Why."]);
  s = await call("status", {}, "HOOK=0\nHDMI_INPUT=\nHDMI_SET=\nHDMI_NO=\n");
  assert.deepStrictEqual([s.hdmiDtsRequested, s.hdmiDtsReady, s.hdmiDtsRefusal], [false, false, "Turn on DTS first."]);
  assert.match(service.cxStatusProbe(false), /^echo "HDMI_NO=\$HDMI_NO"$/m);
  assert.doesNotMatch(service.cxStatusProbe(true), /HDMI_NO|libedidhdmi/, "a CX's module has no HDMI part");
  assert.strictEqual((await call("status", {}, "HOOK=1\nHDMI_INPUT=2\n", "cx-armv7-gst114")).hdmiDtsRequested, undefined);
});

test("the full report shows the input, the module's counters and whether eim has the library", function (t) {
  var src = fs.readFileSync(path.join(ROOT, "webos25/restore/report-tv.sh"), "utf8");
  var from = src.indexOf('  if [ "$GST_MM" = 1.16 ]; then\n    echo "c1_hdmi_dts_input='), v = tv(t);
  assert.notStrictEqual(from, -1);
  var part = 'bounded() { "$@"; }; HD="' + v.dir + '"; GST_MM=1.16\n' + src.slice(from, src.indexOf("\n  fi\n", from) + 6);
  var run = function (script) { return sh(v.map(script), {PATH: path.join(v.r, "bin") + ":" + process.env.PATH}).stdout; };
  assert.strictEqual(run(part), "c1_hdmi_dts_input=off\nc1_hdmi_dts_module: hdmi=0 hdmi_route=0 hdmi_commands=0 hdmi_restarts=0 hdmi_hold_ms=0 hdmi_holds=0 hdmi_pcm_holds=0 hdmi_hold_passed=0 " +
    "hdmi_optical=0 hdmi_optical_again=0 hdmi_optical_out=0 hdmi_optical_to=0 " +
    "hdmi_optical_packs=0 hdmi_optical_ms=0 hdmi_optical_fed=0 hdmi_optical_blocked=0 hdmi_optical_empty=0 \n" +
    "c1_hdmi_dts_eim_library=no\nc1_hdmi_dts_eim_dropin=none\nc1_hdmi_dts_list=none\n");
  v.press(1);
  v.pressHold(true);
  write(path.join(v.params, "hdmi_commands"), "8\n");
  assert.strictEqual(run(part), "c1_hdmi_dts_input=1\nc1_hdmi_dts_module: hdmi=1 hdmi_route=0 hdmi_commands=8 hdmi_restarts=0 hdmi_hold_ms=150 hdmi_holds=0 hdmi_pcm_holds=0 hdmi_hold_passed=0 " +
    "hdmi_optical=0 hdmi_optical_again=0 hdmi_optical_out=0 hdmi_optical_to=0 " +
    "hdmi_optical_packs=0 hdmi_optical_ms=0 hdmi_optical_fed=0 hdmi_optical_blocked=0 hdmi_optical_empty=0 \n" +
    "c1_hdmi_dts_eim_library=yes\nc1_hdmi_dts_eim_dropin=Environment=LD_PRELOAD=" + v.dir + "/libedidhdmi.so:/usr/lib/libsystrim.so.3\nc1_hdmi_dts_list=hdmi1: DTS and DTS-HD\n");
  assert.strictEqual(run(part.replace("GST_MM=1.16", "GST_MM=1.14")), "");
  // /proc/aaudio's status files make the audio DSP print, which has crashed one.
  assert.doesNotMatch(src.slice(from, src.indexOf("\n  fi\n", from)), /aaudio/);
});
