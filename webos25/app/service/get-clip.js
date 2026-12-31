/* Gets one test clip into the app's folder.
 *
 *   node get-clip.js DIR KEY
 *
 * Started as root by the service's getClip, which can't write there itself. KEY is a name from
 * lib/clips.js. Prints OK, or ERR= and a sentence for the person at the TV. A file only gets its
 * name in DIR once its size and SHA-256 are right. ES5 and core modules only: it runs on the TV's
 * own node, 8.12 on webOS 5 and 6. */
"use strict";

var crypto = require("crypto");
var fs = require("fs");
var https = require("https");
var path = require("path");
var URL = require("url").URL;
var clips = require("./lib/clips");
var GITHUB_HOSTS = require("./lib/constants").GITHUB_HOSTS;

function allowed(u) { return u.protocol === "https:" && GITHUB_HOSTS.test(u.hostname); }

function isClip(file, clip) {
  try {
    return fs.statSync(file).size === clip.size &&
      crypto.createHash("sha256").update(fs.readFileSync(file)).digest("hex") === clip.sha256;
  } catch (e) { return false; }
}

/* Resolves once the clip is in dir. The tests pass opts: their own server and shorter waits. */
function getClip(dir, clip, opts) {
  var o = Object.assign({ base: clips.CLIPS_URL, get: https.get, allowed: allowed,
    stallMs: 20000,       // no data for this long: the connection is gone
    limitMs: 180000       // a C5's Wi-Fi fell to 13 KB/s, which would take 13 minutes
  }, opts);
  var file = path.join(dir, clip.file), part = file + ".part";
  if (isClip(file, clip)) return Promise.resolve();

  return new Promise(function (resolve, reject) {
    var req = null, out = -1, begun = false, over = false, stall = null;
    var limit = setTimeout(function () { end("The download took too long."); }, o.limitMs);
    function alive() {
      clearTimeout(stall);
      stall = setTimeout(function () { end("The connection stopped."); }, o.stallMs);
    }

    function close() {
      var fd = out;
      out = -1;
      if (fd !== -1) fs.closeSync(fd);
    }

    function end(why) {
      if (over) return;
      over = true;
      clearTimeout(limit);
      clearTimeout(stall);
      if (!why) { resolve(); return; }
      if (req) req.destroy();
      close();
      if (begun) try { fs.unlinkSync(part); } catch (e) { /* the reason matters more */ }
      reject(new Error(why));
    }

    function save() {
      try {
        close();
        if (!isClip(part, clip)) { end("The download arrived damaged."); return; }
        fs.chmodSync(part, "644");
        fs.renameSync(part, file);
        end();
      } catch (e) { end("The TV can't save it (" + e.code + ")."); }
    }

    function ask(address, from, hops) {
      var u = null;
      try { u = new URL(address, from); } catch (e) { /* refused below */ }
      if (!u || !o.allowed(u) || hops > 5) { end("GitHub sent the TV to an address the app doesn't trust."); return; }
      // Not get(url, options, callback): Node 8 doesn't know that form.
      req = o.get({ protocol: u.protocol, hostname: u.hostname, port: u.port, path: u.pathname + u.search,
        headers: { "User-Agent": "dts-enabler-test-clips" } }, function (res) {
        var size = 0;
        if (over) return;
        alive();
        if (res.statusCode >= 300 && res.statusCode < 400 && res.headers.location) {
          res.resume();
          ask(res.headers.location, u.href, hops + 1);
          return;
        }
        if (res.statusCode !== 200) { end("GitHub answered with error " + res.statusCode + "."); return; }
        try { out = fs.openSync(part, "w"); begun = true; } catch (e) {
          end("The TV can't save it (" + e.code + ").");
          return;
        }
        // Written at once: with a pipe into a write stream here, the download stopped on a C1 (#172).
        res.on("data", function (b) {
          if (over) return;
          alive();
          size += b.length;
          if (size > clip.size) { end("The download arrived damaged."); return; }
          try { for (var at = 0; at < b.length;) at += fs.writeSync(out, b, at, b.length - at); } catch (e) {
            end("The TV can't save it (" + e.code + ").");
          }
        });
        res.on("end", function () { if (!over) save(); });
        res.on("aborted", function () { end("The connection broke off."); });
        res.on("error", function () { end("The connection broke off."); });
      });
      req.on("error", function (e) { end("The TV can't reach GitHub (" + (e.code || e.message) + ")."); });
    }

    alive();
    ask(o.base + clip.file, undefined, 0);
  });
}

module.exports = { getClip: getClip, allowed: allowed };

if (require.main === module) {
  getClip(process.argv[2], clips.CLIPS[process.argv[3]]).then(function () { return "OK"; }, function (e) {
    return "ERR=" + e.message;
  }).then(function (line) {
    process.stdout.write(line + "\n", function () { process.exit(0); });
  });
}
