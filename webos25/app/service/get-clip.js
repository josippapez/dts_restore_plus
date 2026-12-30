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
    var req = null, out = null, over = false;
    var limit = setTimeout(function () { end("The download took too long."); }, o.limitMs);

    function end(why) {
      if (over) return;
      over = true;
      clearTimeout(limit);
      if (!why) { resolve(); return; }
      if (req) req.destroy();
      if (out) { out.destroy(); fs.unlinkSync(part); }
      reject(new Error(why));
    }

    function save() {
      try {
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
        if (res.statusCode >= 300 && res.statusCode < 400 && res.headers.location) {
          res.resume();
          ask(res.headers.location, u.href, hops + 1);
          return;
        }
        if (res.statusCode !== 200) { end("GitHub answered with error " + res.statusCode + "."); return; }
        try { out = fs.createWriteStream(part, { fd: fs.openSync(part, "w") }); } catch (e) {
          end("The TV can't save it (" + e.code + ").");
          return;
        }
        res.on("data", function (b) {
          size += b.length;
          if (size > clip.size) end("The download arrived damaged.");
        });
        res.on("aborted", function () { end("The connection broke off."); });
        res.on("error", function () { end("The connection broke off."); });
        out.on("error", function (e) { end("The TV can't save it (" + e.code + ")."); });
        out.on("finish", save);
        res.pipe(out);
      });
      req.setTimeout(o.stallMs, function () { end("The connection stopped."); });
      req.on("error", function (e) { end("The TV can't reach GitHub (" + (e.code || e.message) + ")."); });
    }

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
