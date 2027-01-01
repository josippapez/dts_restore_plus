/* Live view: gathers what live-words.js turns into words. It runs as root next to a playing film,
 * so what it reads and how often is the point of this file.
 *
 * One sample serves every phone, at most one in 2 s, and only when a phone asks. Nothing runs
 * while no phone has the page open. A source never runs twice at a time: one that doesn't
 * answer is killed after its limit and stays out until it is really gone (a task stuck in LG's
 * driver outlives SIGKILL). Whatever talks to LG's driver or a service runs in a process of its
 * own, so a stuck one can't hold this server.
 *
 * Reads, and why each is safe during a film:
 *  - "Sndout EARC Outputtype" and "OnOff" through amixer: the control's get copies five numbers
 *    kept in the kernel (sndout_earc_output_type_get, read in the C1 and C5 kernels). It doesn't
 *    ask the sound chip. Our decoders read the same control during every play.
 *  - LG's sndout file (the [ARC] part): this one asks the sound chip for an underflow count, so
 *    it is read once after a change has settled, never on a timer. Our decoders read it at each
 *    lossless start, and the full report does too.
 *  - Luna: the sound settings and getAudioInputProperty (our decoders ask it during plays), and
 *    LG's videooutput and arccontroller services as a subscription, so LG sends only changes.
 *  - The kernel log through /dev/kmsg: read-only. The buffer is read once at the start and then
 *    only new lines.
 *  - Our own logs in /run, which is memory.
 * Never anything below /proc/aaudio: a status, lstatus or prop file there makes LG's driver send
 * the sound chip a print command, which has crashed it during a play, and printing the graph can
 * lock the driver. Nothing is written, on flash or anywhere else. ES5, core modules only. */
"use strict";

var childProcess = require("child_process");
var fs = require("fs");
var os = require("os");
var words = require("./live-words");

var GAP = 2000;                 // between two samples
var SLOW = 10000;               // for what changes only when somebody changes a setting or a track
var DEADLINE = 4000;            // a sample answers with what it has by then
var IDLE = 20000;               // the followers end this long after the last question
var OUTPUT_MAX = 65536;

var SOUND_KEYS = '{"category":"sound","keys":["soundOutput","soundOutputDigital"]}';
/* cat passes each record on as it comes and ends when the log runs over it; the numbers in the
 * records then say what is new (VideoLog.feed). awk lets through only LG's video decoder lines.
 * A log that stays over 1000 lines a second is not worth following: awk says so and ends. The two
 * minutes after a start don't count, when every driver writes. */
function kernelLog(file) {
  return "n=0; while [ $n -lt 5 ]; do cat '" + file + "' 2>/dev/null; n=$((n + 1)); sleep 2; done | awk '" +
    '{ if (++k % 2000 == 0) { split($0, a, ","); t = a[3] / 1000000; b = t > 120 && t - last < 2 ? b + 1 : 0; last = t; if (b == 3) { print "LIVE busy"; exit } } } ' +
    "/ (init_codec|vdisp_open_instance|vdisp_close_instance|monitor) +[0-9]+: / { print substr($0, 1, 300); fflush() }'";
}

function json(text) { try { return JSON.parse(text); } catch (e) { return null; } }
function valuesOf(text) { return (/: values=(\S+)/.exec(text) || [])[1] || ""; }

/* o: {spawn, now, uptime, tv, run (where /run is), kmsg, driver} - the tests set them, the TV uses the defaults. */
function Sampler(o) {
  o = o || {};
  this.spawn = o.spawn || childProcess.spawn;
  this.now = o.now || Date.now;
  this.uptime = o.uptime || os.uptime;
  this.tv = o.tv || "";
  var run = o.run || "/run";
  this.waiting = [];
  this.running = false;
  this.startedAt = -Infinity;
  this.askedAt = -Infinity;
  this.last = null;
  this.born = this.now();
  this.since = -Infinity;       // when the last film ended
  this.key = null;
  this.seenAt = this.born;
  this.mark = "";
  this.markAt = 0;
  this.asked = false;
  this.log = new words.VideoLog();
  this.earcOn = null;
  this.word = null;
  this.driver = "";
  this.video = null;
  this.receiver = null;
  this.settings = null;
  this.input = null;
  var self = this;
  function amixer(name) { return ["amixer", ["-c0", "cget", "name=" + name]]; }
  function luna(uri, payload) { return ["luna-send", ["-n", "1", "-w", "3000", uri, payload]]; }
  function onHdmi() { return !!self.settings && /external_arc$/.test(self.settings.output); }
  // Each keeps its last answer; no answer is null, which reads as unknown.
  this.shots = [
    { run: luna("luna://com.webos.settingsservice/getSystemSettings", SOUND_KEYS), every: SLOW, limit: 3500,
      take: function (t) { self.settings = words.parseSettings(json(t)); } },
    { run: amixer("Sndout EARC Outputtype"), every: GAP, limit: 1500, wants: onHdmi,
      take: function (t) { self.word = words.parseWord(valuesOf(t)); } },
    { run: amixer("Sndout EARC OnOff"), every: SLOW, limit: 1500, wants: onHdmi,
      take: function (t) { var v = valuesOf(t); self.earcOn = v === "1" ? true : v === "0" ? false : null; } },
    // Before webOS 25 the reply has no list: after three of those it is not asked again.
    { run: luna("luna://com.webos.service.audio/tv/getAudioInputProperty", "{}"), every: SLOW, limit: 3500,
      take: function (t) { self.input = words.parseInput(json(t)); return self.input !== null; } }
  ];
  this.driverShot = { run: ["cat", [o.driver || "/proc/lgtv-driver/audio/sndout"]], limit: 3000,
    wants: function () { return onHdmi() && !(self.video && !self.video.on); },
    take: function (t) { self.driver = words.parseDriver(t); } };
  this.followers = [
    { run: ["luna-send", ["-i", "luna://com.webos.service.videooutput/getStatus", '{"subscribe":true}']],
      line: function (l) { self.setVideo(words.parseVideo(json(l))); } },
    { run: ["luna-send", ["-i", "luna://com.webos.service.arccontroller/getARCState", '{"subscribe":true}']],
      line: function (l) { self.receiver = words.parseReceiver(json(l)) || self.receiver; } },
    { run: ["sh", ["-c", kernelLog(o.kmsg || "/dev/kmsg")]],
      line: function (l) { self.log.feed(l, self.uptime()); if (self.log.busy) this.off = true; } }
  ];
  this.files = [run + "/dts25/lgroute.log", run + "/dtsc2/51.log", run + "/dtsc1/last-decision", run + "/dts25/fel.log"]
    .map(function (path) { return { path: path, lines: [], stamp: "" }; });
}

/* LG's service names each play. Once another one, or none, follows, what the logs said until then
 * is old. The sound of the next film can start before its picture, so its start sets nothing. */
Sampler.prototype.setVideo = function (v) {
  if (!v) return;
  if (this.key && v.key !== this.key) this.since = this.seenAt;
  // The track LG named is the last film's, so it is asked again at the next sample.
  if (this.key !== null && v.key !== this.key) { this.input = null; this.shots[3].at = undefined; }
  this.key = v.key;
  this.video = v;
};

/* One command, one answer. done is called once, at the latest after the limit. */
Sampler.prototype.shoot = function (shot, done) {
  if (shot.busy) { done(); return; }
  var text = "", over = false, self = this, child;
  shot.busy = true;
  shot.at = this.now();
  function finish(answer) {
    if (over) return;
    over = true;
    clearTimeout(timer);
    shot.misses = shot.take(answer) === false ? (shot.misses || 0) + 1 : 0;
    if (shot.misses === 3) shot.off = true;
    done();
  }
  var timer = setTimeout(function () {
    finish("");
    child.kill("SIGKILL");
  }, shot.limit);
  child = self.spawn(shot.run[0], shot.run[1], { stdio: ["ignore", "pipe", "ignore"] });
  child.stdout.setEncoding("utf8");
  child.stdout.on("data", function (c) { if (text.length < OUTPUT_MAX) text += c; });
  child.on("error", function () { shot.busy = false; shot.off = true; finish(""); });     // not on this TV
  child.on("close", function () { shot.busy = false; finish(text); });
};

Sampler.prototype.follow = function (f) {
  var now = this.now(), rest = "", child;
  if (f.child || f.off || now - (f.at === undefined ? -Infinity : f.at) < 30000) return;
  f.at = now;
  // A group of its own, so that the end reaches every process of a pipe.
  child = f.child = this.spawn(f.run[0], f.run[1], { stdio: ["ignore", "pipe", "ignore"], detached: true });
  child.stdout.setEncoding("utf8");
  child.stdout.on("data", function (c) {
    if (f.child !== child) return;
    var lines = (rest + c).split("\n");
    rest = lines.pop();
    if (rest.length > OUTPUT_MAX) rest = "";
    lines.forEach(function (l) { f.line(l); });
  });
  child.on("error", function () { f.off = true; if (f.child === child) f.child = null; });
  child.on("close", function () { if (f.child === child) f.child = null; });
};

Sampler.prototype.stop = function () {
  this.followers.forEach(function (f) {
    var child = f.child;
    if (!child) return;
    f.child = null;
    f.at = undefined;
    try { process.kill(-child.pid, "SIGKILL"); } catch (e) { child.kill("SIGKILL"); }
  });
  // What only they knew is old from here on. The key stays: it tells whether the film changed meanwhile.
  this.log = new words.VideoLog();
  this.video = null;
  this.receiver = null;
};
/* The server asks this every few seconds. */
Sampler.prototype.rest = function () {
  if (!this.running && this.now() - this.askedAt > IDLE) this.stop();
};

/* The newest lines of our own logs, 16 KB of each, read again only when one has changed. */
Sampler.prototype.readFile = function (file, done) {
  fs.stat(file.path, function (err, st) {
    if (err || !st.isFile()) { file.lines = []; file.stamp = ""; done(); return; }
    var stamp = st.size + " " + st.mtime.getTime();
    if (stamp === file.stamp) { done(); return; }
    fs.open(file.path, "r", function (err, fd) {
      if (err) { done(); return; }
      var size = Math.min(st.size, 16384), buf = Buffer.alloc(size);
      fs.read(fd, buf, 0, size, st.size - size, function (err, n) {
        fs.close(fd, function () {});
        if (!err) {
          var text = buf.toString("utf8", 0, n), epoch = /^(\d{9,11}) (.*)/.exec(text);
          file.stamp = stamp;
          file.lines = epoch ? [{ at: +epoch[1] * 1000, text: epoch[2] }] : words.stamp(text, st.mtime.getTime());
        }
        done();
      });
    });
  });
};

/* From when on the logs are about this film. The kernel log knows when LG's decoder started; the
 * sound can start before it, so 8 s are left. Without it: every film since this server started,
 * because opening the app for the QR code ended the one before. */
Sampler.prototype.filmStart = function (film) {
  return Math.max(this.since, film && film.age !== null ? this.now() - film.age * 1000 - 8000 : this.born);
};

Sampler.prototype.build = function () {
  var now = this.now(), film = this.log.film(this.uptime());
  if (this.video && !(this.video.on && this.video.from === "film")) film = null;
  if (this.video) this.seenAt = now;
  var from = this.filmStart(film), fel = this.files[3];
  function ofFilm(l) { return l.at >= from; }
  var lines = this.files.slice(0, 3).reduce(function (all, f) { return all.concat(f.lines.filter(ofFilm)); }, [])
    .sort(function (a, b) { return a.at - b.at; });
  // LG's driver is asked once for each state that has lasted 3 s, and its answer goes with that state.
  var newest = lines.filter(function (l) { return !/^ddp: \d+ groups/.test(l.text); }).pop();
  var mark = [this.earcOn, this.word && words.wordText(this.word), this.key, this.settings && this.settings.output, newest && newest.text].join("|");
  if (mark !== this.mark) { this.mark = mark; this.markAt = now; this.driver = ""; this.asked = false; }
  var v = words.view({
    word: this.word, earcOn: this.earcOn, driver: this.driver, settings: this.settings, input: this.input, receiver: this.receiver,
    video: this.video, film: film, fel: words.readFel(fel.lines.filter(ofFilm)), lines: lines, logBusy: this.log.busy, tv: this.tv,
    logs: this.files.some(function (f) { return f.lines.length > 0; })
  }, now);
  v.pending = !this.asked && this.driverShot.wants();      // LG's driver is still to be asked about this state
  return v;
};

/* get(callback): the newest sample, or a new one when that is 2 s old. */
Sampler.prototype.get = function (callback) {
  var self = this, now = this.now(), left = 1, over = false;
  this.askedAt = now;
  if (this.last && !this.running && now - this.startedAt < GAP) { callback(this.last); return; }
  this.waiting.push(callback);
  if (this.running) return;
  this.running = true;
  this.startedAt = now;
  function finish() {
    if (over) return;
    over = true;
    clearTimeout(timer);
    self.last = self.build();
    self.running = false;
    self.waiting.splice(0).forEach(function (cb) { cb(self.last); });
  }
  function done() { if (--left === 0) finish(); }
  function due(shot) {
    return !shot.off && (!shot.wants || shot.wants()) && (shot.at === undefined || now - shot.at >= shot.every - 100);
  }
  var timer = setTimeout(finish, DEADLINE);
  var fresh = this.followers.some(function (f) { return !f.child && !f.off && f.at === undefined; });
  this.followers.forEach(function (f) { self.follow(f); });
  if (fresh) { left++; setTimeout(done, 1200); }           // for the first words of the followers
  this.files.forEach(function (f) { left++; self.readFile(f, done); });
  // The settings come first: they say whether there is an eARC output to ask about.
  left++;
  var first = this.shots[0], rest = function () {
    self.shots.slice(1).filter(due).forEach(function (shot) { left++; self.shoot(shot, done); });
    if (!self.asked && self.driverShot.wants() && self.mark && now - self.markAt >= 3000 &&
        (self.driverAt === undefined || now - self.driverAt >= SLOW)) {
      self.asked = true;
      self.driverAt = now;
      left++;
      self.shoot(self.driverShot, done);
    }
    done();
  };
  if (due(first)) this.shoot(first, rest); else rest();
  done();
};

module.exports = { Sampler: Sampler, kernelLog: kernelLog };
