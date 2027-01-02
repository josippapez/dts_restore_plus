"use strict";
/* webOS 6 (C1/G1), or a CX (webOS 5), for a test: both boot scripts, init_4.4.sh and the app's steps run against a
 * temporary root with a small GStreamer. A scan lists the plugins of its path in order, and a
 * factory is there when its plugin is listed. */
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var {service, loadService, sh, write, rmTree, APP_DIR, INSTALLED} = require("./helpers");

var VDEC = "25564df13b361250283c123934c08dcc1f300c9d2774b73d8bd0b6e5e246cc3b"; // 03.53.45
var NETTLE = "66ca0f290efb265c22765543506703722fe08115fcb02f882b592969793f2943"; // 03.53.45
var CX_NETTLE = "5dcf098dae2d26adfe8c5d351863904039e70f1e5ddf9b993104607369639e60"; // 04.64.00
var O20 = "\0".repeat(12) + "o20 vdec"; // how the video decoder firmware of a C1 and CX starts
var C1 = "webos6-armel-gst116", CX = "cx-armv7-gst114";
var FEL_SO = "fel/libgstdovifel.so";
var C1_PATHS = /\/var\/lib\/webosbrew|\/run\/dts(c1|25)\b|\/usr\/lib\/|\/lib\/firmware|\/proc\/|\/sys\/|\/var\/tmp\/|\/etc\/gst\/|\/usr\/bin\/gst-inspect-1\.0|\/tmp\/|\/media\/developer|\/mnt\/lg/g;

/** What a method answers when the TV printed STDOUT. */
function call(profile, stdout, method, payload) {
  var m = loadService({
    detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
    rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
    logActionResult: function () {}
  });
  return new Promise(function (resolve) { m.handlers[method]({payload: payload || {}, respond: resolve}); });
}

function c1Tv(t, profile) {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-c1-"))), bin = path.join(r, "bin"), reg = path.join(r, "lg/registry.bin");
  t.after(function () { rmTree(r); });
  var cx = INSTALLED + "/cx";
  function move(s) {
    return s.split(r).join("\0").replace(C1_PATHS, function (p, x, at, all) {
      return p === "/usr/bin/gst-inspect-1.0" ? "gst-inspect-1.0" : all[at - 1] === "\0" ? p : "\0" + p;
    }).split("\0").join(r);
  }
  function moveB64(s) {
    return move(s.replace(/(<<'B64EOF'\n)(.*)(\nB64EOF)/g, function (m, a, b64, z) {
      return a + Buffer.from(move(Buffer.from(b64, "base64").toString()), "utf8").toString("base64") + z;
    }));
  }
  ["tmp", "var/tmp", "usr/lib/gstreamer-1.0", "var/lib/webosbrew/init.d"].forEach(function (d) { fs.mkdirSync(path.join(r, d), {recursive: true}); });
  write(path.join(r, "etc/gst/gstcool.conf"), "[sw_decoder]\navdec_dca=0\n");
  write(path.join(r, "proc/mounts"), "");
  write(reg, "stock");
  write(path.join(r, "lib/firmware/vdec.bin"), O20);
  write(path.join(r, "vdec.sha"), VDEC);
  write(path.join(r, "nettle.sha"), profile === CX ? CX_NETTLE : NETTLE);
  write(path.join(r, "usr/lib/gstreamer-1.0/libgstsoup.so"), "LG soup");
  function stub(name, body) { write(path.join(bin, name), "#!/bin/sh\n" + body + "\n", 0o755); }
  stub("mount", 's=; t=; for a in "$@"; do s=$t; t=$a; done; case "$t" in *registry.bin) cat "$s" > "$t" ;; */gstreamer-1.0/*) ln -f "$s" "$t" ;; esac; echo "$s $t bind 0 0" >> "' + r + '/proc/mounts"');
  stub("umount", 'case "$1" in */gstreamer-1.0/*) ;; *) exit 1 ;; esac; rm "$1" && grep -v " $1 " "' + r + '/proc/mounts" > "' + r + '/m"; mv "' + r + '/m" "' + r + '/proc/mounts"');
  stub("chown", "exit 0");
  stub("luna-send", "exit 0");
  stub("pidof", "exit 1");
  stub("uname", "echo 4.4.84-229.kcl4tv.6");
  stub("timeout", '[ "$1" = -t ] || exit 127; shift 2; exec "$@"');
  stub("sha256sum", 'case "$1" in *vdec.bin) echo "$(cat "' + r + '/vdec.sha")  $1" ;; *libnettle.so.4) echo "$(cat "' + r + '/nettle.sha")  $1" ;; esac');
  // BAD=crash: a scan with the FEL plugin dies. BAD=missing: it goes through without its factory.
  // BAD_SOUP: the same for our libgstsoup.so. LG's own directory is scanned last, as on a TV.
  stub("gst-inspect-1.0", [
    'if [ "${GST_REGISTRY_UPDATE:-}" = no ] && [ -s "$GST_REGISTRY_1_0" ]; then',
    '  case "${1:-}" in',
    '    dovifelparse) [ "${BAD:-}" != missing ] && grep -q "/' + FEL_SO + '" "$GST_REGISTRY_1_0"; exit $? ;;',
    '    dovip7parse) grep -q "/libgstdovip7.so" "$GST_REGISTRY_1_0"; exit $? ;;',
    '    souphttpsrc) s=$(grep "/libgstsoup.so" "$GST_REGISTRY_1_0" | head -n 1); case "${BAD_SOUP:-}:$s" in *:|missing:*/https/*) exit 1 ;; esac; exit 0 ;;',
    '    dtsdec) grep -q "/libgstdtsdec.so" "$GST_REGISTRY_1_0"; exit $? ;;',
    '  esac',
    '  exit 0',
    'fi',
    'echo "${GST_PLUGIN_PATH_1_0-unset}" >> "' + r + '/scans"',
    'case "${BAD:-}:$GST_PLUGIN_PATH_1_0" in crash:*/fel*) exit 139 ;; esac',
    'case "${BAD_SOUP:-}:$GST_PLUGIN_PATH_1_0" in crash:*/https*) exit 139 ;; esac',
    'IFS=:; for d in $GST_PLUGIN_PATH_1_0 "' + r + '/usr/lib/gstreamer-1.0"; do ls "$d"/*.so 2>/dev/null; done > "$GST_REGISTRY_1_0"',
    'exit 0'].join("\n"));
  var env = {PATH: bin + ":" + process.env.PATH, GST_REGISTRY_1_0: reg, GST_PLUGIN_PATH: ""};
  var app = APP_DIR + "/payload";
  return {
    r: r, env: env, cx: cx, app: app, reg: reg, move: move,
    path: function (p) { return path.join(r, p); },
    has: function (p) { return fs.existsSync(path.join(r, p)); },
    read: function (p) { return fs.existsSync(path.join(r, p)) ? fs.readFileSync(path.join(r, p), "utf8") : ""; },
    write: function (p, body, mode) { write(path.join(r, p), body, mode); },
    steps: function (s, over) { return sh(moveB64(s), Object.assign({}, env, over || {})).stdout; },
    // Every scan since the last call: with or without PLUGIN's directory ("fel" or "https").
    scans: function (plugin) {
      var f = path.join(r, "scans"), s = fs.existsSync(f) ? fs.readFileSync(f, "utf8").replace(/\n$/, "").split("\n") : [];
      fs.rmSync(f, {force: true});
      return s.map(function (l) { return new RegExp("/" + (plugin || "fel") + "(:|$)").test(l) ? "with" : "without"; });
    }
  };
}

/* The app on a C1, or on PROFILE: Enable, the switch, Turn off and Remove, with the app's payload. */
function c1App(t, profile) {
  var tv = c1Tv(t, profile), flag = INSTALLED + "/dtsc1/dv-fel", plugin = tv.cx + "/" + FEL_SO;
  ["libgstdtsdec.so", "libgstdovip7.so", "libgstmatroska.so", "libgstdovifel.so", "libgstsoup.so", "libnettle-fast.so"].forEach(function (f) { tv.write(tv.app + "/c1/" + f, f); });
  tv.write(tv.app + "/cx/libgstlibav.so", "libav");
  ["libgstdovip7.so", "libgstmatroska.so", "libgstdovifel.so"].forEach(function (f) { tv.write(tv.app + "/cx-p7/" + f, "cx-p7 " + f); });
  if (profile === CX) tv.write(tv.app + "/cx/libgstmatroska.so", "cx libgstmatroska.so");
  tv.fel = function () { return {flag: tv.has(flag), plugin: tv.has(plugin), live: tv.has("run/dts25/fel")}; };
  tv.https = function () { return {flag: tv.has(INSTALLED + "/dtsc1/https"), staged: tv.has(tv.cx + "/https/libgstsoup.so"), live: tv.has("run/dts25/https-on")}; };
  tv.status = function () { return call(profile || C1, tv.steps(service.cxStatusProbe(profile === CX)), "status"); };
  return tv;
}

module.exports = {C1: C1, CX: CX, FEL_SO: FEL_SO, O20: O20, call: call, c1Tv: c1Tv, c1App: c1App};
