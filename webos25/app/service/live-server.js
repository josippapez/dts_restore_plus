/* Live view: a page for a phone on the same network that shows what the TV does with the sound
 * and the picture while a film plays.
 *
 *   node live-server.js DIR PORT
 *
 * DIR/token holds 32 hex digits, DIR/tv one line about the TV. Only /TOKEN (the page) and
 * /TOKEN/now.json (the newest sample) answer, only to a GET, and only to an address of a home
 * network. Anything else gets a 404. It writes its pid to DIR/server.pid once it listens. It ends
 * 30 minutes after the last question, after 6 hours, or within 10 seconds of the app being
 * updated or removed. Turn off and Remove from TV stop it (lib/methods-live.js). Started detached
 * by the service's shareLive. ES5 and core modules only: it runs on the TV's own node. */
"use strict";

var http = require("http");
var fs = require("fs");
var live = require("./lib/live-sample");

var UNUSED = 30 * 60000, LONGEST = 6 * 3600000;

/* 10.x, 172.16-31.x, 192.168.x, 169.254.x and the TV itself, also as ::ffff:192.168.1.2. */
function isHome(address) {
  var ip = String(address || "").replace(/^::ffff:/, "");
  return /^(10|127)\.\d+\.\d+\.\d+$|^192\.168\.\d+\.\d+$|^172\.(1[6-9]|2\d|3[01])\.\d+\.\d+$|^169\.254\.\d+\.\d+$/.test(ip);
}

/* o: {token, page, sampler, onUse}. onUse is called for each question that gets an answer. */
function handler(o) {
  return function (req, res) {
    var head = { "Cache-Control": "no-store", "Referrer-Policy": "no-referrer", "X-Content-Type-Options": "nosniff" };
    var url = (req.url || "").split("?")[0], page = url === "/" + o.token, now = url === "/" + o.token + "/now.json";
    if (req.method !== "GET" || !(page || now) || !isHome(req.socket.remoteAddress)) {
      head["Content-Type"] = "text/plain; charset=utf-8";
      res.writeHead(404, head);
      res.end("Not found\n");
      return;
    }
    o.onUse();
    if (page) {
      head["Content-Type"] = "text/html; charset=utf-8";
      head["Content-Security-Policy"] = "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'; " +
        "base-uri 'none'; form-action 'none'; frame-ancestors 'none'";
      res.writeHead(200, head);
      res.end(o.page);
      return;
    }
    o.sampler.get(function (view) {
      head["Content-Type"] = "application/json; charset=utf-8";
      res.writeHead(200, head);
      res.end(JSON.stringify(view));
    });
  };
}

/* Whether to end: unused for too long, or running for too long. */
function expired(now, startedAt, usedAt) { return now - usedAt >= UNUSED || now - startedAt >= LONGEST; }

function main(dir, port) {
  var token = fs.readFileSync(dir + "/token", "utf8").trim();
  var tv = "";
  try { tv = fs.readFileSync(dir + "/tv", "utf8").trim().replace(/[^\w .,-]/g, "").slice(0, 120); } catch (e) {}
  if (!/^[0-9a-f]{32}$/.test(token) || !(port > 0)) {
    console.error("usage: live-server.js DIR PORT, with 32 hex digits in DIR/token");
    process.exit(2);
  }
  var startedAt = Date.now(), usedAt = startedAt, built = fs.statSync(__filename);
  var sampler = new live.Sampler({ tv: tv });
  var server = http.createServer(handler({
    token: token, page: fs.readFileSync(__dirname + "/live-page.html", "utf8"), sampler: sampler,
    onUse: function () { usedAt = Date.now(); }
  }));
  server.maxConnections = 32;
  server.setTimeout(20000);
  process.on("exit", function () { sampler.stop(); });
  process.on("SIGTERM", function () { process.exit(0); });
  server.on("error", function (e) { console.error(e.message); process.exit(1); });
  server.listen(port, "0.0.0.0", function () { fs.writeFileSync(dir + "/server.pid", String(process.pid)); });
  setInterval(function () {
    sampler.rest();
    if (expired(Date.now(), startedAt, usedAt)) process.exit(0);
    fs.stat(__filename, function (err, st) {
      if (err || st.ino !== built.ino || st.mtime.getTime() !== built.mtime.getTime()) process.exit(0);
    });
  }, 10000);
}

if (require.main === module) main(process.argv[2], parseInt(process.argv[3], 10));
module.exports = { handler: handler, isHome: isHome, expired: expired, UNUSED: UNUSED, LONGEST: LONGEST };
