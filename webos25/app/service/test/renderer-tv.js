"use strict";
/* LG's PCM renderer (PCMREN_P0) on kernel 4.4, for the noise guard's tests: the folders below
 * /proc/aaudio, under a temporary root. */
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var {spawn, spawnSync} = require("node:child_process");
var {sh, write} = require("./helpers");

var ZERO = "0x64040004 0\n";

/* status, lstatus and prop make LG's driver send the DSP a print command, which has crashed one.
 * Each is a FIFO with a writer waiting on it, which gets through only if something opens it. */
function aaudio(root) {
  var a = path.join(root, "proc/aaudio"), ren = path.join(a, "processors/dsp1/PCMREN_P0/03180001"), cmd = path.join(ren, "cmd");
  var traps = [], writers = [];
  function trap(file) {
    var opened = path.join(root, "opened" + traps.length);
    fs.mkdirSync(path.dirname(file), {recursive: true});
    assert.equal(spawnSync("mkfifo", [file]).status, 0);
    writers.push(spawn("sh", ["-c", 'exec 3>"$0"; : > "$1"', file, opened], {stdio: "ignore"}));
    // So a test that fails before done() still ends.
    writers[writers.length - 1].unref();
    traps.push({name: path.relative(a, file), opened: opened});
  }
  ["prop", "status", "lstatus"].forEach(function (f) {
    trap(path.join(ren, f));
    trap(path.join(a, "processors/dsp0/lipsync/04230002", f));
  });
  trap(path.join(a, "module/PCMREN_P0/status"));
  write(cmd, "");
  fs.mkdirSync(path.join(a, "instances"));
  fs.symlinkSync("../processors/dsp1/PCMREN_P0/03180001", path.join(a, "instances/03180001"));
  fs.symlinkSync("../processors/dsp0/lipsync/04230002", path.join(a, "instances/04230002"));
  return {
    // The files that were opened although the DSP has to print for them.
    printed: function () { return traps.filter(function (t) { return fs.existsSync(t.opened); }).map(function (t) { return t.name; }); },
    cmd: function () { return fs.readFileSync(cmd, "utf8"); },
    clear: function () { fs.writeFileSync(cmd, ""); },
    // A write to cmd waits until take() reads it.
    hold: function () { fs.rmSync(cmd); assert.equal(spawnSync("mkfifo", [cmd]).status, 0); },
    take: function () { return spawnSync("perl", ["-e", "alarm 5; exec @ARGV", "cat", cmd], {encoding: "utf8"}).stdout; },
    refuse: function () { fs.rmSync(cmd); fs.mkdirSync(cmd); },
    gone: function () { fs.rmSync(path.dirname(ren), {recursive: true}); },
    // One of LG's own decoders, which has a folder while it is open.
    decoder: function (name, open) {
      var d = path.join(a, "processors/dsp0", name);
      if (open) fs.mkdirSync(path.join(d, "02750001"), {recursive: true}); else fs.rmSync(d, {recursive: true});
    },
    done: function () { writers.forEach(function (w) { w.kill("SIGKILL"); }); }
  };
}

/* The watcher of a version before renderer-ok, with PIDFILE naming it: on a plain kill its guard
 * puts the renderer's old type back, which it notes in a file here. */
function oldGuard(root, pidFile) {
  var restored = path.join(root, "restored"), ready = path.join(root, "old-guard");
  fs.mkdirSync(path.dirname(pidFile), {recursive: true});
  var p = spawn("sh", ["-c", 'echo $$ > "$1"; (trap \'echo x > "$2"\' EXIT; trap "exit 0" TERM; : > "$3"; while :; do sleep 0.1; done) & ' +
    (/renderer\.pid$/.test(pidFile) ? 'echo $! > "$1"; ' : "") + "while :; do sleep 0.1; done", "sh", pidFile, restored, ready], {stdio: "ignore"});
  until("the old guard did not start", function () { return fs.existsSync(ready) && fs.readFileSync(pidFile, "utf8"); });
  var pids = [fs.readFileSync(pidFile, "utf8").trim()].concat(spawnSync("pgrep", ["-P", String(p.pid)], {encoding: "utf8"}).stdout.split("\n"))
    .filter(function (pid) { return pid && !/sleep/.test(spawnSync("ps", ["-o", "comm=", "-p", pid], {encoding: "utf8"}).stdout); });
  return {
    pid: pids[0],
    // Its processes that still run (a killed child of this test stays as a zombie until node looks).
    left: function () { return pids.filter(function (pid) { return /^[^Z]/.test(spawnSync("ps", ["-o", "stat=", "-p", pid], {encoding: "utf8"}).stdout.trim()); }); },
    restored: function () { return fs.existsSync(restored); },
    done: function () { pids.concat(p.pid).forEach(function (pid) { try { process.kill(+pid, "SIGKILL"); } catch (e) { /* gone */ } }); }
  };
}

function until(what, ok) {
  for (var i = 0; i < 100 && !ok(); i++) sh("sleep 0.05");
  assert.ok(ok(), typeof what === "function" ? what() : what);
}

module.exports = {ZERO: ZERO, aaudio: aaudio, oldGuard: oldGuard, until: until};
