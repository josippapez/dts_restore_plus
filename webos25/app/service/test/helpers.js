"use strict";

/* Shared fixtures for the service tests. The service is loaded in a VM (webos-service
 * is a TV-only module); transactions run as real /bin/sh processes against temp paths. */
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var spawnSync = require("node:child_process").spawnSync;

var serviceLoader = require("./service-loader");

var ROOT = path.resolve(__dirname, "..", "..", "..", "..");
var SERVICE = serviceLoader.SERVICE;
// What rootExec puts before every command.
var HOME_PRELUDE = require("../lib/constants").HOME_PRELUDE;
/* The app's folder on a TV, and what it installs, relative to the root. Removing the app deletes both. */
var APP_DIR = "media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler";
var INSTALLED = APP_DIR + "/installed";

function loadService(mocks) {
  var handlers = {};
  // bus.replies: what the service's Luna calls get back, in order. bus.keepAlive: what the
  // service hands webos-service to count its calls.
  var bus = {calls: [], replies: [], keepAlive: undefined};
  var FakeService = function (id, keepAlive) {
    bus.keepAlive = keepAlive;
    this.register = function (name, handler) { handlers[name] = handler; };
    this.call = function (uri, payload, callback) {
      bus.calls.push({uri: uri, payload: payload});
      callback({payload: bus.replies.shift() || {returnValue: true, stdoutString: "", stderrString: ""}});
    };
  };
  var loaded = serviceLoader.loadService(FakeService);
  var get = loaded.get;
  var exported = {
    compatVerdict: get("compatVerdict"), hookStaleness: get("hookStaleness"), payloadStaleness: get("payloadStaleness"), isKnownProfile: get("isKnownProfile"),
    c2OwnerRoute: get("c2OwnerRoute"),
    c2Config: get("c2Config"), c2InitScriptBody: get("c2InitScriptBody"),
    c2Enable: get("c2Enable"), c2Disable: get("c2Disable"), c2StatusProbe: get("c2StatusProbe"),
    c2StatusBindsComplete: get("c2StatusBindsComplete"), c2SelfTest: get("c2SelfTest"),
    DETECT_PROBE: get("DETECT_PROBE"), w25AppDtsSteps: get("w25AppDtsSteps"), w25InitScriptBody: get("w25InitScriptBody"),
    w25PtReceiver: get("w25PtReceiver"), w25HdOutput: get("w25HdOutput"), w25PassthroughSteps: get("w25PassthroughSteps"), w25MultichSteps: get("w25MultichSteps"), w25ThdAtmosSteps: get("w25ThdAtmosSteps"), w25ThdAtmosKnownSh: get("w25ThdAtmosKnownSh"), W25_THD_ATMOS_DECODERS: get("W25_THD_ATMOS_DECODERS"), w25DvL5FullSteps: get("w25DvL5FullSteps"), w25DvHdr10Steps: get("w25DvHdr10Steps"), w25DvFelSteps: get("w25DvFelSteps"), w25TruehdNativeSteps: get("w25TruehdNativeSteps"), w25RxPlaysDtshdSteps: get("w25RxPlaysDtshdSteps"), w25Enable: get("w25Enable"), w25HdmiDtsSteps: get("w25HdmiDtsSteps"),
    w25HdReadinessSteps: get("w25HdReadinessSteps"), w25HdReason: get("w25HdReason"), w25RouteLogSteps: get("w25RouteLogSteps"), reportSteps: get("reportSteps"), shareReportSteps: get("shareReportSteps"),
    w25Disable: get("w25Disable"), w25Uninstall: get("w25Uninstall"), dtsxSteps: get("dtsxSteps"), earcMatSteps: get("earcMatSteps"),
    w25KmodReason: get("w25KmodReason"), KeepAlive: get("KeepAlive"), rootExec: get("rootExec"),
    compareVersions: get("compareVersions"), w25StatusProbe: get("w25StatusProbe"), cxStatusProbe: get("cxStatusProbe"),
    cxInitScriptBody: get("cxInitScriptBody"), cxInitScriptWrite: get("cxInitScriptWrite"), cxEnable: get("cxEnable"), c1PtReceiver: get("c1PtReceiver"), c1PassthroughSteps: get("c1PassthroughSteps"), c1WatcherStop: get("c1WatcherStop"),
    c1TrueHdSteps: get("c1TrueHdSteps"), c1DvFelSteps: get("c1DvFelSteps"), c1HttpsSteps: get("c1HttpsSteps"), hd44Steps: get("hd44Steps"), hd44RefreshSteps: get("hd44RefreshSteps"), hd44HbrSteps: get("hd44HbrSteps"), cxDisable: get("cxDisable"), cxUninstall: get("cxUninstall"),
    constants: {C2: get("PROFILE_C2"),
    sets: get("C2_EXPECTED_SETS"), sendSinks: get("C2_SEND_SINKS"), matchSet: get("c2MatchSet"),
    libav: get("C2_EXPECTED_SETS")[0].libav, iso: get("C2_EXPECTED_SETS")[0].iso, mkv: get("C2_EXPECTED_SETS")[0].mkv}
  };
  Object.keys(mocks || {}).forEach(function (name) { loaded.mock(name, mocks[name]); });
  exported.handlers = handlers;
  exported.bus = bus;
  return exported;
}

var service = loadService();
var C = service.constants;

function sh(script, env) {
  // rootExec puts both before every command; a script that runs without a place gets one that is not there.
  var e = Object.assign({}, process.env, {APPBASE: "/nonexistent/app", W25_HOME: "/nonexistent/app/installed"}, env || {});
  return spawnSync("sh", ["-c", script], {encoding: "utf8", env: e, timeout: 30000});
}
// The probe calls gst-inspect-1.0 when it is on PATH. A host GStreamer (Homebrew on a Mac)
// makes a probe run depend on this machine, and it can hang well past sh()'s timeout.
function pathWithoutGst() {
  return process.env.PATH.split(path.delimiter).filter(function (d) {
    return !fs.existsSync(path.join(d, "gst-inspect-1.0"));
  }).join(path.delimiter);
}
/* Deletes a folder that a script still running in the background may write into. rmSync's own maxRetries
 * doesn't help there on Node 20: it only tries the empty-folder step again, not the file that just came in. */
function rmTree(dir) {
  for (var i = 0; ; i++) {
    try { fs.rmSync(dir, {recursive: true, force: true}); return; } catch (e) {
      if (e.code !== "ENOTEMPTY" || i === 40) throw e;
      spawnSync("sleep", ["0.05"]);
    }
  }
}
function write(file, text, mode) {
  fs.mkdirSync(path.dirname(file), {recursive: true});
  fs.writeFileSync(file, text || "");
  if (mode) fs.chmodSync(file, mode);
}
// macOS assesses each new executable on first run (~100 ms); hard links to an already-run inode skip that.
var stubs = {};
function exe(file, text, interpreter) {
  var body = "#!" + (interpreter || "/bin/sh") + "\n" + text + "\n";
  fs.mkdirSync(path.dirname(file), {recursive: true});
  // Overwriting a cached stub would hand its new body to every later link of the old one.
  Object.keys(stubs).forEach(function (b) { if (stubs[b] === file) delete stubs[b]; });
  fs.rmSync(file, {force: true});
  try { fs.linkSync(stubs[body], file); } catch (e) { write(file, body, 0o755); stubs[body] = file; }
}

// On Linux, LD_TRACE_LOADED_OBJECTS makes the dynamic linker exit before a
// shell-script loader stub runs. A static interpreter clears it before exec.
var loaderShell;
function loaderInterpreter() {
  if (process.platform !== "linux") return "/bin/sh";
  if (loaderShell) return loaderShell;
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-loader-shell-"));
  process.once("exit", function () { fs.rmSync(dir, {recursive: true, force: true}); });
  var file = path.join(dir, "sh");
  var result = spawnSync(process.env.CC || "cc", ["-static", "-x", "c", "-", "-o", file], {
    input: "#include <stdlib.h>\n#include <unistd.h>\nint main(int argc, char **argv) { (void)argc; unsetenv(\"LD_TRACE_LOADED_OBJECTS\"); argv[0] = \"/bin/sh\"; execv(argv[0], argv); return 127; }\n",
    encoding: "utf8"
  });
  assert.equal(result.status, 0, "build static loader fixture interpreter: " + result.stderr);
  loaderShell = file;
  return loaderShell;
}

// A temporary folder that goes away when the test file ends.
var tempDirs = [];
function tempDir(prefix) {
  if (!tempDirs.length) process.once("exit", function () {
    tempDirs.forEach(function (dir) { fs.rmSync(dir, {recursive: true, force: true}); });
  });
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), prefix));
  tempDirs.push(dir);
  return dir;
}

/* A fixture contains only temporary paths.  Fake commands intentionally fail
 * through environment flags, so each failure is deterministic and observable. */
function fixture() {
  var dir = tempDir("dts-c2-");
  var bin = path.join(dir, "bin");
  var state = path.join(dir, "state"), gst = path.join(state, "gst");
  var target = path.join(dir, "target"), payload = path.join(dir, "payload");
  var mountinfo = path.join(dir, "mountinfo"), registry = path.join(dir, "registry.bin");
  var payloadts = path.join(dir, "payload-ts"), payloadthd = path.join(dir, "payload-thd"), payload51 = path.join(dir, "payload-51");
  [payloadts, payloadthd, payload51].forEach(function (p) { fs.mkdirSync(p, {recursive: true}); });
  // The test clips, as after the app got all of them.
  var clips = path.join(dir, "clips");
  ["DTS-in-mp4.mp4", "DTS-HD-MA-5.1.ts", "DTS-HD-MA-5.1.m2ts", "TrueHD-5.1.mkv"].forEach(function (f) { write(path.join(clips, f), f); });
  fs.mkdirSync(bin, {recursive: true});
  [target, payload, path.join(dir, "etc")].forEach(function (p) { fs.mkdirSync(p, {recursive: true}); });
  ["libgstlibav.so", "libgstisomp4.so", "libgstmatroska.so", "libgstisomp4_1_8.so"].forEach(function (f) {
    write(path.join(payload, f), "payload-" + f);
    write(path.join(target, f), "stock-" + f);
  });
  write(path.join(target, "libgstcoreelements.so"), "\0".repeat(36) + "\0\x02\0\0");
  write(path.join(dir, "etc/gstcool.conf"), "avdec_dca=0\n");
  write(registry, "stock-registry");
  write(mountinfo, "1 0 0:1 / / rw - fake root rw\n");
  exe(path.join(bin, "nyx-cmd"), 'case "$*" in *hardware_id) echo HE_DTV_W22O_AFABATAA;; *product_id) echo OLED65C2PUA;; *board_type) echo o22;; *webos_manufacturing_version) echo 04.40.93.01;; *webos_release) echo 7.4.0;; esac');
  exe(path.join(bin, "sha256sum"), '[ "${FAIL_HASH:-}" = 1 ] && exit 1; case "$1" in *libgstlibav.so) h="' + C.libav + '";; *libgstisomp4.so) h="' + C.iso + '";; *libgstmatroska.so) h="' + C.mkv + '";; *gstcool.conf) h="' + "a".repeat(64) + '";; *) exec /usr/bin/shasum -a 256 "$1";; esac; echo "$h  $1"');
  exe(path.join(bin, "gst-inspect-1.0"), '[ "$1" = --version ] && { echo "GStreamer 1.18.2"; exit 0; }; [ "${FAIL_INSPECT:-}" = 1 ] && exit 1; if [ -n "${GST_REGISTRY_1_0:-}" ] && [ "$#" -eq 0 ]; then printf registry > "$GST_REGISTRY_1_0" || exit 1; fi; exit 0');
  // HANGS names the decoders LG's decodebin3 hangs with. timeout gives 124 then. A missing clip fails.
  exe(path.join(bin, "gst-launch-1.0"), 'case "$*" in *decodebin3*) e=dtsdec51; case "$*" in *audio/x-true-hd*) e=truehddec51;; esac; case " ${HANGS:-} " in *" $e "*) exit 124;; esac; for a in "$@"; do case "$a" in location=*) [ -f "${a#location=}" ]; exit $?;; esac; done;; esac; ' +
    '[ "${FAIL_LAUNCH:-}" = 1 ] && exit 1; out=; for a in "$@"; do case "$a" in location=*) out=${a#location=};; esac; done; [ -n "$out" ] || exit 1; dd if=/dev/zero of="$out" bs=100001 count=1 >/dev/null 2>&1');
  exe(path.join(bin, "timeout"), 'shift; exec "$@"');
  exe(path.join(bin, "stat"), process.platform === "darwin" ? '[ "$1" = -c%s ] && exec /usr/bin/stat -f%z "$2"; exec /usr/bin/stat "$@"' : 'exec /usr/bin/stat "$@"');
  // MISS_DEP reproduces the real shape of an unresolved dependency: the loader
  // SUCCEEDS and reports the missing library in its trace output. FAIL_TRACE is the
  // different case where the loader itself cannot run.
  exe(path.join(bin, "loader"), '[ "${FAIL_TRACE:-}" = 1 ] && { echo "not found"; exit 1; }; ' +
    '[ "${MISS_DEP:-}" = 1 ] && { echo "\tlibgstsubtitle-1.0.so.0 => not found"; exit 0; }; ' +
    // TS_MISS_DEP fails the trace for the TS demuxer ONLY: that case must degrade
    // to MP4/MKV, never fail the whole enable.
    'case "${1:-}" in *libgstmpegtsdemux.so) [ "${TS_MISS_DEP:-}" = 1 ] && { echo "\tlibgstmpegts-1.0.so.0 => not found"; exit 0; };; esac; exit 0', loaderInterpreter());
  [["cp", "/bin/cp"], ["rm", "/bin/rm"], ["rmdir", "/bin/rmdir"], ["mkdir", "/bin/mkdir"], ["mv", "/bin/mv"], ["chmod", "/bin/chmod"], ["ln", "/bin/ln"], ["sed", "/usr/bin/sed"]].forEach(function (entry) {
    exe(path.join(bin, entry[0]), '[ "${FAIL_' + entry[0].toUpperCase() + ':-}" = 1 ] && exit 1; [ -n "${FAIL_' + entry[0].toUpperCase() + '_PATH:-}" ] && { for a in "$@"; do [ "$a" = "$FAIL_' + entry[0].toUpperCase() + '_PATH" ] && exit 1; done; }; exec ' + entry[1] + ' "$@"');
  });
  exe(path.join(bin, "mount"), 'if [ "${FAIL_MOUNT:-}" = 1 ]; then case "${INJECT_STATE_ENTRY:-}" in file) printf foreign > "' + state + '/foreign-entry";; hidden) printf foreign > "' + state + '/.foreign-hidden";; dir) /bin/mkdir "' + state + '/foreign-dir";; symlink) /bin/ln -s "' + dir + '" "' + state + '/foreign-link";; esac; exit 1; fi; target=""; source=""; for a in "$@"; do source="$target"; target="$a"; done; printf "2 1 0:1 %s %s rw - fake fake rw\n" "$source" "$target" >> "' + mountinfo + '"');
  exe(path.join(bin, "umount"), '[ "${FAIL_UMOUNT:-}" = 1 ] && exit 1; target=""; for a in "$@"; do target="$a"; done; tmp="' + mountinfo + '.tmp"; grep -v " $target " "' + mountinfo + '" > "$tmp"; mv "$tmp" "' + mountinfo + '"');
  return {dir: dir, bin: bin, state: state, gst: gst, target: target, payload: payload, payloadts: payloadts, payloadthd: payloadthd, payload51: payload51, clips: clips, dec: path.join(state, "decoders"),
    mountinfo: mountinfo, registry: registry, hook: path.join(dir, "hook"), legacy: path.join(dir, "legacy"),
    init: path.join(state, "init.sh"), env: path.join(state, "env"), hookSource: path.join(state, "hook.sh"), configSource: path.join(state, "gstcool.conf"),
    registrySource: path.join(state, "registry.bin"), gstcool: path.join(dir, "etc/gstcool.conf"),
    core: path.join(target, "libgstcoreelements.so"), loader: path.join(bin, "loader"),
    command: function (name) { return path.join(bin, name); },
    overrides: function () { return {state: state, oldState: path.join(dir, "old/c2"), homeLink: path.join(dir, "home-link"), gst: gst, owner: path.join(state, "owner"), baseline: path.join(state, "baseline"), recovery: path.join(state, "recovery"), init: path.join(state, "init.sh"), env: path.join(state, "env"), hookSource: path.join(state, "hook.sh"), configSource: path.join(state, "gstcool.conf"), registrySource: path.join(state, "registry.bin"), hook: path.join(dir, "hook"), legacyHook: path.join(dir, "legacy"), payload: payload, payloadts: payloadts, payloadthd: payloadthd, payload51: payload51, clips: clips, dec: path.join(state, "decoders"), thdon: path.join(state, "truehd.on"), mcon: path.join(state, "multich.on"), dtson: path.join(state, "dts-send.on"), thdsend: path.join(state, "truehd-send.on"), run: path.join(dir, "run"), mountinfo: mountinfo, gstTarget: target, gstcool: path.join(dir, "etc/gstcool.conf"), core: path.join(target, "libgstcoreelements.so"), loader: path.join(bin, "loader"), inspect: path.join(bin, "gst-inspect-1.0"), mount: path.join(bin, "mount"), umount: path.join(bin, "umount"), cp: path.join(bin, "cp"), rm: path.join(bin, "rm"), rmdir: path.join(bin, "rmdir"), mkdir: path.join(bin, "mkdir"), mv: path.join(bin, "mv"), chmod: path.join(bin, "chmod"), ln: path.join(bin, "ln"), readlink: "/usr/bin/readlink", sed: path.join(bin, "sed")}; }
  };
}
// The self-test's own file goes next to the stubs: test files run at the same time and would share it.
function run(f, script, extra) { return sh(script.split("/tmp/dtsenabler_c2.wav").join(path.join(f.bin, "c2.wav")), Object.assign({PATH: f.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: f.registry}, extra || {})); }
function ok(result, message) { assert.equal(result.status, 0, message + "\n" + result.stderr + "\n" + result.stdout); }

function initFn(name) {
  var body = service.w25InitScriptBody().split("\n");
  var fn = body.slice(body.indexOf(name + "() {"));
  return fn.slice(0, fn.indexOf("}") + 1).join("\n");
}

/* The binds on LG's registry file, as the kernel treats them, with mount, umount, ls, rm and
 * mv stubs in `bin`. `live` is the file's real path; a script may reach it through a symlink.
 *  - a bind goes on top of the stack and umount takes the top one off;
 *  - the path shows the top bind's file ([ -ef ] sees it), with a link count of 0 once that
 *    file was removed or replaced, and nothing can be bound over such a bind (ENOENT);
 *  - a file bound under another bind can be neither removed nor renamed over (EBUSY).
 * Other mount points only get their line in proc/mounts, which lists the real path. */
function bindStack(r, bin, live) {
  var b = path.join(r, "binds"), mounts = path.join(r, "proc/mounts");
  fs.mkdirSync(b, {recursive: true});
  fs.mkdirSync(path.dirname(mounts), {recursive: true});
  fs.linkSync(live, path.join(b, "0"));
  write(path.join(b, "other"), "");
  write(mounts, "");
  var pre = 'B="' + b + '"; LIVE="' + live + '"; n=$(cat "$B/n" 2>/dev/null || echo 0)\n' +
    'is_live() { [ "$(dirname "$1")" -ef "$(dirname "$LIVE")" ] && [ "$(basename "$1")" = "$(basename "$LIVE")" ]; }\n' +
    'stale() { [ "$n" -gt 0 ] && ! [ "$B/$n" -ef "$(cat "$B/$n.src")" ]; }\n' +
    'pinned() { i=1; while [ "$i" -lt "$n" ]; do [ "$1" -ef "$B/$i" ] && return 0; i=$((i + 1)); done; return 1; }\n' +
    'show() { /bin/rm -f "$LIVE"; /bin/ln "$B/$n" "$LIVE"; echo "$n" > "$B/n"\n' +
    '  { cat "$B/other"; i=1; while [ "$i" -le "$n" ]; do echo "$(cat "$B/$i.src") $LIVE bind 0 0"; i=$((i + 1)); done; } > "' + mounts + '"; }\n';
  exe(path.join(bin, "mount"), pre + 's=; t=; for a in "$@"; do s=$t; t=$a; done\n' +
    'if is_live "$t"; then\n' +
    '  stale && { echo "mount: $t: No such file or directory" >&2; exit 1; }\n' +
    '  n=$((n + 1)); /bin/ln "$s" "$B/$n" || exit 1; echo "$s" > "$B/$n.src"\n' +
    'else echo "$s $t bind 0 0" >> "$B/other"; fi; show');
  exe(path.join(bin, "umount"), pre + 'for a in "$@"; do t=$a; done\n' +
    'if is_live "$t"; then [ "$n" -gt 0 ] || exit 1; /bin/rm -f "$B/$n" "$B/$n.src"; n=$((n - 1))\n' +
    'else grep -q " $t " "$B/other" || exit 1; grep -v " $t " "$B/other" > "$B/o"; /bin/mv "$B/o" "$B/other"; fi; show');
  exe(path.join(bin, "ls"), pre + 'if [ "$1" = -ld ] && is_live "$2" && stale; then echo "-rw-r--r-- 0 root root 5 Jan 1 00:00 $2"; else exec /bin/ls "$@"; fi');
  exe(path.join(bin, "rm"), pre + 'for a in "$@"; do pinned "$a" && { echo "rm: can\'t remove \'$a\': Device or resource busy" >&2; exit 1; }; done; exec /bin/rm "$@"');
  exe(path.join(bin, "mv"), pre + 's=; t=; for a in "$@"; do s=$t; t=$a; done\n' +
    'if pinned "$t" || pinned "$s"; then echo "mv: can\'t rename \'$s\': Device or resource busy" >&2; exit 1; fi; exec /bin/mv "$@"');
  return {
    count: function () { return fs.existsSync(path.join(b, "n")) ? Number(fs.readFileSync(path.join(b, "n"), "utf8")) : 0; },
    // The file each bind was made from, bottom first.
    sources: function () {
      var out = [];
      for (var i = 1; i <= this.count(); i++) out.push(fs.readFileSync(path.join(b, i + ".src"), "utf8").trim());
      return out;
    }
  };
}

module.exports = {HOME_PRELUDE: HOME_PRELUDE, APP_DIR, INSTALLED, bindStack, ROOT, SERVICE, serviceSource: serviceLoader.serviceSource, loadService, service, C, sh, pathWithoutGst, write, rmTree, exe, tempDir, fixture, run, ok, initFn};
