"use strict";

var fs = require("node:fs");
var path = require("node:path");
var {service, C, write, exe, fixture, run} = require("./helpers");

/* Our own decoders on a C2, G2 or CS, staged in one folder while their switch is on: Decode
 * TrueHD (the CX's decoder, GStreamer 1.14.4) and 5.1 when the TV decodes. DTS must never depend
 * on them. */
var THD = "libgsttruehddec.so";
var NATIVE = C.sets.filter(function (t) { return t.native; })[0];
var OWN = C.sets.filter(function (t) { return t.own; })[0];

/* gst-inspect as the TV has it: a full scan writes the files it read into the registry, and one
 * of our decoders is found where the scan path has a file this TV can load. CANNOT_LOAD,
 * NOT_REGISTERED and BREAKS_SCAN name the decoders that fail that way. */
function tv(opts) {
  opts = opts || {};
  var f = fixture();
  var set = Object.assign({}, opts.native ? NATIVE : opts.own ? OWN : C.sets[1], opts.hashes);
  var id = opts.native ? ["OLED55CS9LA", "13.30.56", "8.3.0"] : opts.own ? [opts.pid || "65UR73006LA", "13.40.90", "8.4.0"] : ["OLED55CS6LA", "23.25.55", "9.2.2"];
  var hw = opts.hw || (opts.own ? C.ownHw : "HE_DTV_W22O_AFABATPU");
  exe(f.command("nyx-cmd"), 'case "$*" in *hardware_id) echo ' + hw + ';; *product_id) echo ' + id[0] + ';; *board_type) echo O22_DVB;; *webos_manufacturing_version) echo ' + id[1] + ';; *webos_release) echo ' + id[2] + ';; esac');
  exe(f.command("sha256sum"), 'case "$1" in *libgstlibav.so) h="' + set.libav + '";; *libgstisomp4.so) h="' + set.iso + '";; *libgstmatroska.so) h="' + set.mkv + '";; *gstcool.conf) h="' + "a".repeat(64) + '";; *) exec /usr/bin/shasum -a 256 "$1";; esac; echo "$h  $1"');
  exe(f.command("gst-inspect-1.0"), [
    '[ "$1" = --version ] && { echo "GStreamer 1.18.5"; exit 0; }',
    'files=; IFS=:; for d in ${GST_PLUGIN_PATH_1_0:-}; do for f in "$d"/libgst*dec*.so; do [ ! -f "$f" ] || files="$files $f"; done; done; unset IFS',
    'has() { case " ${1:-} " in *" $2 "*) return 0;; *) return 1;; esac; }',
    'if [ "$#" -eq 0 ]; then',
    '  for f in $files; do e=${f##*/libgst}; e=${e%.so}; has "${BREAKS_SCAN:-}" "$e" && exit 139; done',
    '  echo "registry path=${GST_PLUGIN_PATH_1_0:-} $files" > "$GST_REGISTRY_1_0"; exit 0',
    'fi',
    'case "$1" in truehddec|dtsdec51|truehddec51|dtsdec)',
    '  ! has "${CANNOT_LOAD:-}" "$1" || exit 1',
    '  if [ "$GST_REGISTRY_UPDATE" = yes ]; then case "$files" in *"/libgst$1.so"*) exit 0;; *) exit 1;; esac; fi',
    '  ! has "${NOT_REGISTERED:-}" "$1" || exit 1',
    '  grep -q "/libgst$1.so" "$GST_REGISTRY_1_0"; exit $?;;',
    'esac',
    '[ -z "${BREAKS_PROOF:-}" ] || [ "$1" != qtdemux ] || ! grep -q "$BREAKS_PROOF" "$GST_REGISTRY_1_0" || exit 1',
    'exit 0'
  ].join("\n"));
  write(path.join(f.payload, "libgstmatroska.so"), opts.noTrueHdCaps ? "matroska" : "matroska audio/x-true-hd");
  write(path.join(f.payloadthd, THD), "truehddec-114");
  write(path.join(f.payload51, "libgstdtsdec51.so"), "dtsdec51");
  write(path.join(f.payload51, "libgsttruehddec51.so"), "truehddec51");
  write(path.join(f.payloadlm, "libgstdtsdec.so"), "dtsdec-lm21u");
  // An LM21A TV doesn't have this sink at all.
  if (!opts.own) write(path.join(f.target, "libgstlgaudiosink.so"), opts.oldSink ? "sink" : "sink pcm-multi-ch");
  f.o = f.overrides();
  f.decoder = path.join(f.dec, THD);
  f.staged = function () { return fs.existsSync(f.dec) ? fs.readdirSync(f.dec).sort() : []; };
  f.enable = function (env) { return run(f, service.c2Enable(true, f.o), env); };
  f.set = function (on, env) { return run(f, service.c2Enable(false, f.o, {truehd: on}), env); };
  f.multich = function (on, env) { return run(f, service.c2Enable(false, f.o, {multich: on}), env); };
  f.boot = function (env) { write(f.mountinfo, "1 0 0:1 / / rw - fake root rw\n"); return run(f, 'exec sh "' + f.o.init + '"', env); };
  f.status = function () {
    var kv = {};
    run(f, service.c2StatusProbe(f.o)).stdout.split("\n").forEach(function (l) { var at = l.indexOf("="); if (at > 0) kv[l.slice(0, at)] = l.slice(at + 1); });
    return kv;
  };
  return f;
}
function thd(kv) { return [kv.THD_FLAG, kv.THD_REG, kv.THD_OK]; }
function mc(kv) { return [kv.MC_FLAG, kv.MC_REG, kv.MC_OK]; }


module.exports = {THD: THD, tv: tv, thd: thd, mc: mc};
