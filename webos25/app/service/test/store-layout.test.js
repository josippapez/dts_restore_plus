"use strict";
/* Everything the app puts on a webOS 25 TV lives in the app's own folder, and removing the
 * app undoes the rest: the real Enable, boot script, Turn off, Remove, install.sh and
 * uninstall.sh run here against a stand-in TV in a temp folder. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var zlib = require("node:zlib");
var {ROOT, HOME_PRELUDE, service, sh, write, exe} = require("./helpers");

var APP = "media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler";
var NEW = APP + "/installed", OLD = "var/lib/webosbrew";
var HOOK = OLD + "/init.d/restore_dts25", REG = "mnt/lg/flash/data/gst_1_0_registry.arm.bin";
var LIBS = "usr/lib/gstreamer-1.0", ENVS = "var/systemd/system/env";
var CONFIGD = "var/preferences/configd_factory_db.json", DTSX = "/dts25/libearcdtsx.so";
// What a scan of LG's own plugins gives here.
var LG_REG = "scanned\nlg-libgstlibav\n";
// The C5's row in the boot script's table.
var MD5 = {libgstlibav: "0fd6d65ac9e3a78b393a615eaff8ac0b", libgstisomp4: "57fe57060774f248c05af5a411fc9a8f", libgstmpegtsdemux: "9b84a95cf29bc025553c7dee829b7cc1"};

function tv(t) {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-store-"))), bin = path.join(r, "bin");
  var at = function (p) { return path.join(r, p); };
  var read = function (p) { try { return fs.readFileSync(at(p), "utf8"); } catch (e) { return null; } };
  var link = function (p) { try { return fs.readlinkSync(at(p)); } catch (e) { return null; } };
  var stopGuards = function () {
    (read("guards") || "").split("\n").filter(Boolean).forEach(function (pid) { try { process.kill(Number(pid)); } catch (e) { /* it ended */ } });
    fs.rmSync(at("guards"), {force: true});
  };
  t.after(function () {
    stopGuards();
    fs.rmSync(r, {recursive: true, force: true, maxRetries: 5});
  });
  ["tmp", "run", "proc", "var/preferences", "mnt/flash", ENVS, OLD + "/init.d", APP].forEach(function (d) { fs.mkdirSync(at(d), {recursive: true}); });
  ["libgstlibav", "libgstisomp4", "libgstmpegtsdemux", "libgstmatroska", "libgstmpegpsdemux", "libgstvideoparsersbad"]
    .forEach(function (l) { write(at(LIBS + "/" + l + ".so"), "lg-" + l); });
  write(at("etc/gst/gstcool.conf"), "[rank]\n[sw_decoder]\n");
  write(at("etc/umediaserver/device_codec_capability_config.json"), '{\n    {\n      "name" : "DTSE",\n    },\n}\n');
  var lgScan = function () { write(at(REG), LG_REG); fs.chmodSync(at(REG), 0o666); };
  lgScan();
  write(at(REG + ".done.10-1"), "");
  fs.symlinkSync(at("mnt/lg/flash/data"), at("mnt/flash/data"));
  write(at("tmp/var/run/tvconfig/lls/factorydb.json"), '{"tv.model":{"edidType":"TrueHD"}}');
  write(at("etc/systemd/system/eim.service"), "[Service]\nEnvironment=LD_PRELOAD=$LD_PRELOAD:/usr/lib/libsystrim.so.3\n");
  write(at("lib/ld-linux.so.3"), "#!/bin/sh\n", 0o755);
  write(at("proc/mounts"), "");
  write(at("edid"), "TrueHD");
  var pay = at(APP + "/payload");
  ["libgstdtsdec.so", "libgstadecswitch.so", "libedidaudio.so", "libearcdtsx.so", "lgroute-control"].forEach(function (f) { write(pay + "/webos25/" + f, "new-" + f, 0o755); });
  ["libgstlibav.so", "libavcodec.so.58"].forEach(function (f) { write(pay + "/webos25-truehd/" + f, "new-" + f); });
  ["libgstisomp4.so", "libgstmpegtsdemux.so", "libgstmatroska.so", "libgstmpegpsdemux.so"].forEach(function (f) { write(pay + "/webos25-demux/" + f, "new-" + f); });
  ["earc_route-5.4.ko", "earc_route-6.12.ko", "earc-route-load.sh"].forEach(function (f) { write(pay + "/webos25-hdmi/" + f, "exit 0"); });

  // A bind shows the source's file under the target until umount, also once the source is gone.
  exe(path.join(bin, "mount"), 's=; t=; for a in "$@"; do s=$t; t=$a; done; t=$(realpath "$t") || exit 1\n' +
    '[ "${FAIL_BIND:-}" = "$t" ] && exit 1\n[ -f "$s" ] || exit 1; mv "$t" "$t.under" && ln "$s" "$t" && echo "x $t bind" >> "' + at("proc/mounts") + '"');
  exe(path.join(bin, "umount"), 'for a in "$@"; do t=$a; done; t=$(realpath "$t"); [ -e "$t.under" ] || exit 1\n' +
    'mv -f "$t.under" "$t"; grep -v " $t " "' + at("proc/mounts") + '" > "' + at("m") + '"; mv "' + at("m") + '" "' + at("proc/mounts") + '"');
  // A registry is the list of plugin files that were there when it was scanned.
  exe(path.join(r, "usr/bin/gst-inspect-1.0"), '[ "${1:-}" != --version ] || { echo "GStreamer 1.24.0"; exit 0; }\n' +
    'if [ $# = 0 ]; then case $GST_PLUGIN_PATH_1_0 in *dts25*) ;; *) [ -z "${FAIL_STOCK:-}" ] || exit 1 ;; esac\n' +
    '  { echo scanned; cat "' + at(LIBS) + '/libgstlibav.so"; echo; IFS=:; for d in $GST_PLUGIN_PATH_1_0; do ls "$d"/libgst*.so; done; } > "$GST_REGISTRY_1_0" 2>/dev/null; chmod 600 "$GST_REGISTRY_1_0"; exit 0; fi\n' +
    'for e in "$@"; do :; done; [ "${MISSING:-}" != "$e" ] || exit 1\n' +
    'case $e in dtsdec|adecswitch) grep -q "/dts25/libgst$e.so" "$GST_REGISTRY_1_0" ;; avdec_truehd) grep -q new-libgstlibav "$GST_REGISTRY_1_0" ;; esac');
  exe(path.join(bin, "md5sum"), 'c=$(cat "$1") || exit 1; case $c in ' +
    Object.keys(MD5).map(function (k) { return "lg-" + k + ") h=" + MD5[k] + ";;"; }).join(" ") + ' *) h=$(cksum < "$1" | tr -d " ");; esac; echo "$h  $1"');
  exe(path.join(bin, "nyx-cmd"), 'case "$*" in *product_id) echo OLED77C51LA ;; *) echo 10.3.1 ;; esac');
  exe(path.join(bin, "timeout"), 'shift; exec "$@"');
  exe(path.join(bin, "sleep"), 'echo "$PPID $1" >> "' + at("tmp/sleeps") + '"; exec /bin/sleep 0.02');
  exe(path.join(bin, "luna-send"), 'case "$*" in *getActivePipelines*) echo "[]" ;; esac');
  // configd behind script(1): the live value, and the file it reads at boot.
  exe(path.join(bin, "script"), 'case "$4" in *getConfigs*) echo "{\\"tv.model.edidType\\":\\"$(cat ' + at("edid") + ')\\"}" ;;\n' +
    '*setConfigs*) v=$(printf %s "$4" | sed \'s/.*"tv.model.edidType":"\\([^"]*\\)".*/\\1/\'); printf %s "$v" > ' + at("edid") +
    '; printf \'{"com.webos.service.config":{"usrDefined":["tv.model.edidType"]},"tv.model":{"edidType":"%s"}}\' "$v" > ' + at(CONFIGD) + " ;; esac");
  // A service maps what its env file preloads, and keeps it until it restarts.
  exe(path.join(bin, "systemctl"), 'load() { p=1; [ "$1" = eim ] || p=2; mkdir -p "' + at("proc") + '/$p"; sed -n "s/^LD_PRELOAD=//p" "' + at(ENVS) + '/$1.env" > "' + at("proc") + '/$p/maps" 2>/dev/null; }\n' +
    'case "$1 $2" in "show -p") echo "EnvironmentFiles=' + at(ENVS) + '/arccontroller.env" ;; "restart eim") load eim; load arccontroller; mkdir -p ' + at("run/dts25") + '; [ ! -s "' + at("proc/1/maps") + '" ] || echo remap > ' + at("run/dts25/edidaudio") + ' ;; "restart arccontroller") load arccontroller ;; esac; exit 0');
  exe(path.join(bin, "pidof"), 'case $1 in eim) echo 1 ;; arccontroller) echo 2 ;; ApplicationInstallerUtility) [ -e "' + at("installing") + '" ] && echo 3 ;; *) exit 1 ;; esac');
  ["killall", "rmmod", "systemd-run", "setsid", "ls-control"].forEach(function (c) { exe(path.join(bin, c), "exit 0"); });

  var place = function (s) {
    return s.replace(/(^|[^\w.*}"\/-]|\$\(|")\/(var|run|proc|media|usr\/lib\/gstreamer|usr\/lib\/librpu|usr\/bin\/gst|usr\/palm|etc|mnt|sys|tmp|lib)(?=[\/-])/gm, function (m, pre, d) { return pre + r + "/" + d; })
      .replace("read -r P _ < " + r + "/proc/self/stat", "P=$(exec sh -c 'echo $PPID')")
      // Noted by its parent, so that stopGuards also stops one that has only just started.
      .replace("( w25_guard ) </dev/null >/dev/null 2>&1 &", "$&\n  echo $! >> " + r + "/guards")
      .replace("( w25_pt_watch )", "( : )");
  };
  var boot = place(service.w25InitScriptBody());
  // The scripts carry the boot script packed.
  var unpack = function (s) {
    return place(s.replace(/(B64EOF' \| gzip -dc > [^\n]*\n)[^\n]*(\nB64EOF)/g, function (m, a, b) { return a + "@BOOT@" + b; }))
      .replace(/@BOOT@/g, function () { return zlib.gzipSync(Buffer.from(boot)).toString("base64"); });
  };
  var env = function (extra) { return Object.assign({PATH: bin + ":" + process.env.PATH, APPBASE: undefined, W25_HOME: undefined, LD_PRELOAD: undefined}, extra || {}); };
  var run = function (s, extra) { var x = sh(s, env(extra)); assert.doesNotMatch(x.stderr, /unbound|not found|syntax/, x.stderr); return x; };
  var self = {
    root: r, at: at, read: read, link: link,
    put: function (p, text) { write(at(p), text || ""); },
    has: function (p) { return fs.existsSync(at(p)); },
    // Where the TV report looks for the files and the app's log.
    report: function () {
      var src = fs.readFileSync(path.join(ROOT, "webos25/restore/report-tv.sh"), "utf8");
      var part = function (from, to) { var i = src.indexOf(from); return src.slice(i, src.indexOf(to, i)); };
      return run(place(part("APPBASE=/media/", "\nFP=") + "\n" + part("L=$APPBASE", "\nif ")) + '\necho "$D $L"').stdout.trim().split(r + "/").join("");
    },
    app: function (script, extra) { return run(unpack(HOME_PRELUDE + "\n" + script), extra); },
    cli: function (name, extra) {
      var dir = at("cli"), text = fs.readFileSync(path.join(ROOT, "webos25/restore", name), "utf8");
      [["out", "webos25"], ["switch-out", "webos25"], ["edid-out", "webos25"], ["truehd-out", "webos25-truehd"], ["demux-out", "webos25-demux"], ["kmod-out", "webos25-hdmi"]]
        .forEach(function (d) { fs.cpSync(path.join(at("cli-src"), d[1]), path.join(dir, d[0]), {recursive: true}); });
      text = place(text.replace(/(<<'INIT_B64'\n)[^\n]*(\nINIT_B64)/, "$1@BOOT@$2")).replace("@BOOT@", function () { return Buffer.from(boot).toString("base64"); });
      write(path.join(dir, name), text);
      return run('sh "' + path.join(dir, name) + '"', extra);
    },
    bindCount: function () { return read("proc/mounts").split("\n").filter(Boolean).length; },
    live: function () { return read(REG); },
    onDisk: function () { return this.has(REG + ".under") ? read(REG + ".under") : read(REG); },
    stopGuards: stopGuards,
    services: function () { return run("systemctl restart eim"); },
    // Files on disk survive; /run, /tmp, the binds and what runs do not.
    restart: function () {
      stopGuards();
      read("proc/mounts").split("\n").filter(Boolean).reverse().forEach(function (l) {
        var p = l.split(" ")[1];
        fs.renameSync(p + ".under", p);
      });
      write(at("proc/mounts"), "");
      fs.rmSync(at("run"), {recursive: true, force: true, maxRetries: 5});
      fs.mkdirSync(at("run"));
      // LG's own service scans when the file or its stamp is gone.
      if (!read(REG) || !fs.readdirSync(at("mnt/lg/flash/data")).some(function (f) { return /\.done\./.test(f); })) lgScan();
      write(at("edid"), (/"edidType":"([^"]*)"/.exec(read(CONFIGD) || "") || [0, "TrueHD"])[1]);
      this.services();
      return this.has(HOOK) ? run('sh "' + at(HOOK) + '"') : null;
    },
    removeApp: function () { fs.rmSync(at(APP), {recursive: true, force: true, maxRetries: 5}); },
    // Every file and link outside the app's folder and the TV's memory.
    outside: function () {
      var out = {};
      (function walk(d) {
        fs.readdirSync(at(d), {withFileTypes: true}).forEach(function (e) {
          var p = path.join(d, e.name);
          if (/^(run|tmp|proc|bin|cli|cli-src|edid|guards)$/.test(p) || p === APP) return;
          if (e.isDirectory()) walk(p);
          else if (e.isSymbolicLink()) out[p] = "-> " + fs.readlinkSync(at(p));
          else out[p] = read(p);
        });
      })("");
      return out;
    }
  };
  fs.cpSync(pay, at("cli-src"), {recursive: true});
  self.services();
  self.stock = self.outside();
  return self;
}

/* What a release up to 2.113 left on a TV: its files, our registry copied over LG's, the
 * edidType saved, plain env files, and every setting there is. */
var SETTINGS = ["gain.conf", "passthrough", "passthrough-hd", "multich", "appdts.enabled", "appdts.last", "appdts.log", "hdmi-dts", "dv-l5-full", "dv-hdr10", "dv-fel", "truehd-atmos",
  "try-untested-sink", "try-plain-dts", "rx-plays-dtshd", "rx-no-dts", "decode-dts", "earc-mat", "stock.fp", "hdmi/try-unverified"];
function release2113(v) {
  var fp = "gst_mm=1.24\nlibgstlibav=" + MD5.libgstlibav + "\nlibgstisomp4=" + MD5.libgstisomp4 + "\nlibgstmpegtsdemux=" + MD5.libgstmpegtsdemux + "\nverified=1\nforced=0\n";
  SETTINGS.forEach(function (f) { v.put(OLD + "/dts25/" + f, f === "stock.fp" ? fp : f === "dv-fel" ? "on\n" : "mine " + f); });
  v.put(OLD + "/truehd/gain.conf", "mine truehd");
  ["dts25/libgstdtsdec.so", "dts25/libedidaudio.so", "dts25/libearcdtsx.so", "truehd/libgstlibav.so", "demux25/libgstisomp4.so", "fel25/libgstdovifel.so"].forEach(function (f) { v.put(OLD + "/" + f, "old"); });
  v.put(OLD + "/dts25/init_dts25.sh", 'W25_GATE_VERSION=89\n# W25_APPDTS=on|off\nif [ "${W25_APPDTS:-}" = off ]; then rm -f ' + v.at(ENVS + "/eim.env") +
    "; printf TrueHD > " + v.at("edid") + "; sed -i.x s/+dts// " + v.at(CONFIGD) + "; rm -f " + v.at(CONFIGD) + '.x; echo EDIDTYPE=TrueHD; exit 0; fi\necho "ran in ${W25_HOME:-}" >> ' + v.at("old-ran") + "\ncp -f " + v.at("old-registry") + " " + v.at(REG) + "\necho APPLIED=verified\n");
  v.put("old-registry", v.at(OLD) + "/dts25/libgstdtsdec.so");
  fs.symlinkSync(v.at(OLD + "/dts25/init_dts25.sh"), v.at(HOOK));
  v.put(REG, v.read("old-registry"));
  fs.chmodSync(v.at(REG), 0o600);
  v.put(ENVS + "/eim.env", "LD_PRELOAD=" + v.at(OLD + "/dts25/libedidaudio.so") + "\n");
  v.put(ENVS + "/arccontroller.env", "LD_PRELOAD=" + v.at(OLD + DTSX) + "\n");
  v.put(CONFIGD, '{"com.webos.service.config":{"usrDefined":["tv.model.edidType"]},"tv.model":{"edidType":"TrueHD+dts"}}');
  v.put("edid", "TrueHD+dts");
  v.services();
  delete v.stock["old-registry"];
}
function onlyDangling(v, names) {
  assert.equal(fs.statSync(v.at(REG)).mode & 0o777, 0o666, "WebAppMgr isn't root and has to read it");
  var now = v.outside();
  ["old-registry", "old-ran"].forEach(function (f) { delete now[f]; });
  names.forEach(function (p) {
    assert.match(now[p] || "", /^-> .*\/installed\/dts25\//, p);
    assert.ok(!v.has(p), p + " points at nothing");
    delete now[p];
  });
  assert.deepEqual(now, v.stock);
}
// Plex reads edidType once, as the TV starts, so it's saved while the switch is on (issue #134).
function edidSaved(v) { return /"edidType":"TrueHD\+dts"/.test(v.read(CONFIGD) || ""); }
function working(v, home) {
  assert.match(v.live(), new RegExp(home + "/dts25/libgstdtsdec\\.so"), "our registry is up");
  assert.doesNotMatch(v.onDisk(), /dts25/, "LG's is on disk");
  assert.equal(v.read(LIBS + "/libgstlibav.so"), "new-libgstlibav.so");
  assert.equal(v.link(HOOK), v.at(home + "/dts25/init_dts25.sh"));
  assert.equal(v.link("run/dts25/home"), v.at(home));
}
async function until(f, what) {
  for (var i = 0; i < 200; i++) { if (f()) return; await new Promise(function (s) { setTimeout(s, 50); }); }
  assert.fail("never happened: " + what);
}

test("a fresh Enable keeps everything in the app's folder, and only the hook's link outside it", function (t) {
  var v = tv(t), out = v.app(service.w25Enable(false)).stdout;
  assert.match(out, /^OK$/m, out);
  working(v, NEW);
  v.put(NEW + "/log/dtsenabler.log");
  assert.equal(v.report(), NEW + "/dts25 " + NEW + "/log/dtsenabler.log");
  v.app(service.w25Disable());
  onlyDangling(v, []);
  assert.equal(v.live(), LG_REG);
  assert.ok(v.has(NEW + "/dts25/stock.fp"), "Turn off keeps the files");
});

test("an app removed without Turn off leaves a stock TV after a restart", async function (t) {
  var v = tv(t);
  assert.match(v.app(service.w25Enable(false)).stdout, /^OK$/m);
  v.app(service.w25AppDtsSteps(true));
  v.app(service.dtsxSteps(true));
  assert.match(v.restart().stdout, /APPLIED=verified/);
  working(v, NEW);
  assert.ok(v.has(ENVS + "/eim.env") && v.has(ENVS + "/arccontroller.env"));
  assert.match(v.read("proc/1/maps") + v.read("proc/2/maps"), /libedidaudio[\s\S]*libearcdtsx/, "the services have the hooks from boot");
  assert.equal(v.read("edid"), "TrueHD+dts", "there from the start");
  await until(function () { return /^\d+ on /.test(v.read(NEW + "/dts25/appdts.last") || ""); }, "the boot hook's look at it");
  assert.ok(edidSaved(v));
  v.stopGuards();
  v.removeApp();
  assert.equal(v.restart(), null, "nothing of ours runs");
  assert.ok(edidSaved(v), "all that stays when the TV loses power before the guard looks");
  fs.rmSync(v.at(CONFIGD));
  onlyDangling(v, [HOOK, ENVS + "/eim.env", ENVS + "/arccontroller.env"]);
  assert.equal((v.read("proc/1/maps") || "") + (v.read("proc/2/maps") || ""), "");
});

test("an app removed while the TV is on is undone without a restart", async function (t) {
  var v = tv(t);
  assert.match(v.app(service.w25Enable(false)).stdout, /^OK$/m);
  v.app(service.w25AppDtsSteps(true));
  await until(function () { return v.has("run/dts25/guard.pid"); }, "guard");
  assert.equal(v.read("edid"), "TrueHD+dts");
  v.removeApp();
  await until(function () { return !v.has("run/dts25/guard.pid") && v.read("edid") === "TrueHD" && !v.link(ENVS + "/eim.env") && !v.has(CONFIGD); }, "clean-up");
  assert.equal(v.bindCount(), 0);
  assert.equal(v.live(), LG_REG);
  onlyDangling(v, []);
});

test("a start that applies nothing stops telling apps about DTS, and the next good one does it again", async function (t) {
  var v = tv(t), lib = LIBS + "/libgstlibav.so";
  assert.match(v.app(service.w25Enable(false)).stdout, /^OK$/m);
  v.app(service.w25AppDtsSteps(true));
  assert.ok(edidSaved(v));
  v.put(lib + ".under", "lg-changed");
  assert.match(v.restart().stdout, /^REFUSED=/m);
  await until(function () { return v.read("edid") === "TrueHD" && !v.has(CONFIGD); }, "the factory value");
  assert.ok(v.has(NEW + "/dts25/appdts.enabled"), "the switch stays on");
  v.put(lib, "lg-libgstlibav");
  assert.match(v.restart().stdout, /APPLIED=verified/);
  await until(function () { return v.read("edid") === "TrueHD+dts" && edidSaved(v); }, "DTS again");
});

test("Apply saves the edidType that gates 90 to 104 took out of configd's file", function (t) {
  var v = tv(t);
  assert.match(v.app(service.w25Enable(false)).stdout, /^OK$/m);
  v.app(service.w25AppDtsSteps(true));
  fs.rmSync(v.at(CONFIGD));
  assert.match(v.app(service.w25Enable(false)).stdout, /^OK$/m);
  assert.ok(edidSaved(v));
});

// Seen on a C5: installed again 10 s after the removal, the app said the TV isn't supported.
test("an app installed again before the clean-up is done says that the TV is cleaning up", async function (t) {
  var v = tv(t), P = service.DETECT_PROBE, at = P.indexOf("HOOK_PRESENT=0");
  var probe = "w25_md5() { md5sum \"$1\" | cut -d' ' -f1; }\n" + /^w25_alive\(\).*$/m.exec(P)[0] + "\n" +
    /^GUARD_PID=.*$/m.exec(P)[0] + "\nW25_GATE_VERSION=1\nINIT_SELF=$W25_HOME/dts25/init_dts25.sh\n" +
    P.slice(at, P.indexOf('echo "HOOK_GATE_VERSION', at));
  var cleaning = function () { return /^CLEANING_UP=(.*)$/m.exec(v.app(probe).stdout)[1]; };
  assert.equal(cleaning(), "0", "never turned on");
  assert.match(v.app(service.w25Enable(false)).stdout, /^OK$/m);
  await until(function () { return v.has("run/dts25/guard.pid"); }, "guard");
  var pid = v.read("run/dts25/guard.pid").trim();
  v.put("proc/" + pid + "/stat", pid + " (sh) S 1");
  v.put("proc/" + pid + "/cmdline", "sh\0/x/installed/dts25/init_dts25.sh\0");
  assert.equal(cleaning(), "0", "on");
  v.put("installing");
  v.removeApp();
  fs.mkdirSync(v.at(APP), {recursive: true});
  assert.equal(cleaning(), "1");
  // A leftover number that now belongs to another program must not hide Turn on for good.
  v.put("proc/" + pid + "/cmdline", "other\0");
  assert.equal(cleaning(), "0");
  v.put("proc/" + pid + "/cmdline", "sh\0/x/installed/dts25/init_dts25.sh\0");
  fs.rmSync(v.at("installing"));
  await until(function () { return !v.has("run/dts25/guard.pid"); }, "clean-up");
  assert.equal(cleaning(), "0");
});

// The review measured the gap: removed, our libav stays bound and can't find its FFmpeg
// libraries until the guard acts.
test("the guard looks every 5 s, and waits while the TV is installing", async function (t) {
  var v = tv(t);
  assert.match(v.app(service.w25Enable(false)).stdout, /^OK$/m);
  await until(function () { return v.has("run/dts25/guard.pid"); }, "guard");
  var pid = v.read("run/dts25/guard.pid").trim();
  var slept = function () { return (v.read("tmp/sleeps") || "").split("\n").filter(function (l) { return l.indexOf(pid + " ") === 0; }); };
  await until(function () { return slept().length > 2; }, "the guard sleeping");
  assert.deepEqual(Array.from(new Set(slept())), [pid + " 5"]);
  // An installer at work: the app's folder may only be on its way.
  var binds = v.bindCount(), from = slept().length;
  v.put("installing");
  fs.renameSync(v.at(NEW), v.at("tmp/aside"));
  await until(function () { return slept().length > from + 5; }, "several looks");
  assert.equal(v.bindCount(), binds, "nothing is undone during an install");
  fs.renameSync(v.at("tmp/aside"), v.at(NEW));
  fs.rmSync(v.at("installing"));
  from = slept().length;
  await until(function () { return slept().length > from + 5; }, "several looks after it");
  assert.equal(v.bindCount(), binds);
  assert.ok(v.has(HOOK), "and nothing after it");
  v.removeApp();
  await until(function () { return !v.has("run/dts25/guard.pid") && !v.link(HOOK); }, "clean-up");
  assert.equal(v.bindCount(), 0);
});

test("Apply moves an older install with every setting, and the old folders go", function (t) {
  var v = tv(t);
  release2113(v);
  v.put(OLD + "/dtsenabler/dtsenabler.log", "older");
  assert.equal(v.report(), OLD + "/dts25 " + OLD + "/dtsenabler/dtsenabler.log");
  fs.rmSync(v.at(OLD + "/dtsenabler"), {recursive: true});
  var out = v.app(service.w25Enable(false)).stdout;
  assert.match(out, /^OK$/m, out);
  working(v, NEW);
  SETTINGS.forEach(function (f) {
    if (f === "stock.fp") assert.match(v.read(NEW + "/dts25/" + f), /^forced=0$/m);
    else assert.equal(v.read(NEW + "/dts25/" + f), f === "dv-fel" ? "on\n" : "mine " + f, f);
  });
  assert.equal(v.read(NEW + "/truehd/gain.conf"), "mine truehd");
  assert.equal(v.read(NEW + DTSX), "new-libearcdtsx.so", "the hook that looks beside itself for earc-mat");
  ["dts25", "truehd", "demux25", "fel25"].forEach(function (d) { assert.ok(!v.has(OLD + "/" + d), d); });
  ["eim", "arccontroller"].forEach(function (e) { assert.equal(v.link(ENVS + "/" + e + ".env"), v.at(NEW + "/dts25/" + e + ".env")); });
  assert.match(v.read("proc/2/maps"), /installed\/dts25\/libearcdtsx/);
  assert.ok(edidSaved(v));
  assert.equal(v.read("edid"), "TrueHD+dts");
  v.removeApp();
  v.restart();
  fs.rmSync(v.at(CONFIGD));
  onlyDangling(v, [HOOK, ENVS + "/eim.env", ENVS + "/arccontroller.env"]);
});

test("an Apply that fails puts the older install back as it was", function (t) {
  [{MISSING: "qtdemux"}, {FAIL_BIND: 1}, {STOP: 1}].forEach(function (env) {
    var v = tv(t);
    release2113(v);
    if (env.FAIL_BIND) env = {FAIL_BIND: v.at(REG)};
    var before = v.outside(), script = service.w25Enable(false);
    if (env.STOP) script = script.replace("w25_pt_stop || exit 1", "echo ERROR=No.; exit 1");
    var out = v.app(script, env).stdout;
    assert.match(out, env.STOP ? /^ERROR=No\.$/m : /^REFUSED=pipeline$/m, out);
    assert.match(out, /^RESTORED=1$/m, out);
    assert.match(v.read("old-ran"), new RegExp("^ran in " + v.at(OLD) + "\n$"));
    var after = v.outside();
    delete after["old-ran"];
    assert.deepEqual(after, before);
    assert.equal(v.link("run/dts25/home"), null);
    ["dts25", "truehd", "demux25", "fel25"].forEach(function (d) { assert.ok(!v.has(NEW + "/" + d), d); });
  });
});

test("LG's registry that can't be rebuilt is emptied, never left naming our plugins", function (t) {
  var v = tv(t);
  release2113(v);
  assert.match(v.app(service.w25Enable(false), {FAIL_STOCK: "1"}).stdout, /^OK$/m);
  assert.equal(v.onDisk(), "");
  assert.ok(!v.has(REG + ".done.10-1"), "LG's service scans again at the next boot");
  assert.match(v.live(), /dts25/);
});

test("Remove cleans the app's folder and the old ones, before and after the move", function (t) {
  var v = tv(t);
  release2113(v);
  var out = v.app(service.w25Uninstall()).stdout;
  assert.match(out, /^REG_REVERTED=1$/m, out);
  assert.match(v.read(CONFIGD), /"edidType":"TrueHD"/, "that release's own way back leaves the factory value saved");
  fs.rmSync(v.at(CONFIGD));
  onlyDangling(v, []);

  v = tv(t);
  v.app(service.w25Enable(false));
  v.app(service.w25AppDtsSteps(true));
  v.put(OLD + "/dts25/left", "");
  assert.match(v.app(service.w25Uninstall()).stdout, /^OK$/m);
  onlyDangling(v, []);
  assert.deepEqual(fs.readdirSync(v.at(NEW)), []);
  assert.equal(v.live(), LG_REG);
  assert.ok(!v.has("run/dts25/guard.pid"));
});

test("install.sh keeps to /var/lib/webosbrew, and each takes over from the other with its settings", function (t) {
  var v = tv(t), out = v.cli("install.sh").stdout;
  assert.match(out, /install complete/, out);
  working(v, OLD);
  assert.match(v.report(), new RegExp("^" + OLD + "/dts25 "));
  assert.ok(!v.has(NEW) && !v.has("run/dts25/guard.pid"), "nothing in the app's folder");
  v.put(OLD + "/dts25/multich", "");
  assert.match(v.restart().stdout, /APPLIED=verified/);
  working(v, OLD);

  assert.match(v.app(service.w25Enable(false)).stdout, /^OK$/m);
  working(v, NEW);
  assert.ok(v.has(NEW + "/dts25/multich") && !v.has(OLD + "/dts25") && !v.has(NEW + "/dts25/.cli-install"));

  v.put(NEW + "/dts25/passthrough", "");
  assert.match(v.cli("install.sh").stdout, /install complete/);
  working(v, OLD);
  assert.ok(v.has(OLD + "/dts25/passthrough") && v.has(OLD + "/dts25/multich") && !v.has(NEW + "/dts25"));

  assert.match(v.cli("uninstall.sh").stdout, /uninstall complete/);
  onlyDangling(v, []);
});

test("a CLI install that is refused says that the app's was turned off, and uninstall.sh removes the app's", function (t) {
  var v = tv(t);
  v.app(service.w25Enable(false));
  write(v.at(LIBS + "/libgstisomp4.so.under"), "another firmware");
  assert.match(v.cli("install.sh").stdout, /changed since it was last verified[\s\S]*have been REVERTED/);
  assert.equal(v.live(), LG_REG);
  assert.match(v.cli("uninstall.sh").stdout, /uninstall complete/);
  assert.ok(!v.has(NEW + "/dts25") && !v.has(OLD + "/dts25") && !v.has(HOOK));
});
