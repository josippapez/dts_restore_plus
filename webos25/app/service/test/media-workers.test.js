"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var {ROOT, service, sh, write, ok} = require("./helpers");

var init = service.w25InitScriptBody();
var workerRefresh = init.match(/^w25_refresh_media_workers\(\) \([\s\S]*?^\)/m)[0];

// From a C5 (webOS 25): nothing plays, an HDMI input is in the background.
var LEFTOVERS = [
  {currentAppId: "com.webos.app.hdmi4", type: "avconnector", is_foreground: false, resource: []},
  {type: "media", is_foreground: false, resource: []},
  {currentAppId: "com.webos.app.hdmi4", type: "tv", resource: [{index: 3, resource: "HDMI_INPUT"}, {index: 1, resource: "ADEC"}]},
  {type: "vtclient", is_foreground: false, resource: []}
];
function video(pid) {
  return Object.assign({type: "media", mediaState: "play", resource: [{index: 0, resource: "VDEC"}]}, pid ? {pid: pid} : {});
}

test("worker refresh requires two idle snapshots and rechecks process identity", function (t) {
  var proc = fs.mkdtempSync(path.join(os.tmpdir(), "dts-media-workers-"));
  t.after(function () { fs.rmSync(proc, {recursive: true, force: true}); });

  var stat = "42 (media worker) S" + " 0".repeat(18);
  write(path.join(proc, "42/cmdline"), "/usr/sbin/starfish-media-pipeline\0pipeline_process\0");

  function refresh(first, second, options) {
    write(path.join(proc, "42/stat"), stat + " 100\n");
    var result = sh([
      workerRefresh,
      'pidof() { echo 42; }',
      'timeout() {',
      '  if [ "$w25_pool_check" = 1 ]; then printf "%s" "$FIRST"; return; fi',
      '  [ "$REUSED" = 0 ] || printf "%s 101\n" "$STAT" > "$PROC/42/stat"',
      '  [ "$TIMEOUT" = 0 ] || return 124',
      '  printf "%s" "$SECOND"',
      '}',
      'w25_log() { :; }',
      'kill() { printf "%s\n" "$*"; }',
      'w25_refresh_media_workers "$PROC"'
    ].join("\n"), Object.assign({
      PROC: proc, STAT: stat, FIRST: first, SECOND: second,
      REUSED: "0", TIMEOUT: "0"
    }, options));
    ok(result, "refresh media workers");
    return result.stdout.trim();
  }

  assert.equal(refresh("[]", "[ ]"), "-TERM 42");
  assert.equal(refresh("[]", '[{"pid":42}]'), "");
  assert.equal(refresh("[{}]", "[]"), "");
  assert.equal(refresh("[]", "[]", {TIMEOUT: "1"}), "");
  var idle = JSON.stringify(LEFTOVERS, null, 1);
  var list = function (entry) { return JSON.stringify(LEFTOVERS.concat(entry)); };
  assert.equal(refresh(idle, idle), "-TERM 42", "TV inputs and leftovers don't keep an idle player");
  assert.equal(refresh(idle, list(video(42))), "", "a player that got a video");
  assert.equal(refresh(list(video(42)), idle), "", "a player whose video just ended");
  assert.equal(refresh(list(video(420)), list(video(420))), "-TERM 42", "the video of another player");
  assert.equal(refresh(idle, list(video())), "", "a video without a player");
  assert.equal(refresh(idle, idle.slice(0, -1)), "", "a reply cut short");
  assert.equal(refresh("[]", "[]", {REUSED: "1"}), "");
});

test("Enable delegates worker refresh to the registry commit", function () {
  var enable = service.w25Enable(false);
  var install = fs.readFileSync(path.join(ROOT, "webos25/restore/install.sh"), "utf8");
  for (var script of [enable, install]) {
    assert.doesNotMatch(script, /killall starfish-media-pipeline/);
  }
  assert.match(init, /if w25_bind_registry [^\n]*\n[^\n]*\n    w25_refresh_media_workers/);
});
