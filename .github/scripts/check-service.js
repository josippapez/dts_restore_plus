"use strict";

// Run without node:test on older TV runtimes. Use the existing test loader to stand in for webos-service.
var assert = require("assert");
var crypto = require("crypto");
var fs = require("fs");
var http = require("http");
var os = require("os");
var path = require("path");
var getClip = require("../../webos25/app/service/get-clip").getClip;
var loader = require("../../webos25/app/service/test/service-loader");
var commands = require("../../webos25/app/service/services.json").services[0].commands;
var handlers = {};
var service = loader.loadService(function FakeService() {
  this.register = function (name, handler) { handlers[name] = handler; };
});

commands.forEach(function (command) {
  assert.strictEqual(typeof handlers[command.name], "function", command.name);
});

// Exercise Buffer and zlib while generating the script, without executing it.
assert.ok(service.get("w25Enable")(false).length > 0);

// The update check fails quietly in the app, so a call this Node doesn't know has to show here.
var update = service.get("httpsGetText")("https://github.com/", 1, 1000).then(function () {}, function (e) {
  if (/^TypeError/.test(e.name)) { console.error(e); process.exit(1); }
});

// get-clip.js is a program of its own. On this Node, too, it has to follow a redirect, notice a
// download that breaks off, and save a whole one.
var body = crypto.randomBytes(200000);
var clip = { file: "clip", size: body.length, sha256: crypto.createHash("sha256").update(body).digest("hex") };
var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-clip-"));
var downloads = 0;
var server = http.createServer(function (req, res) {
  if (req.url === "/clip") { res.writeHead(302, { Location: "/moved" }); res.end(); return; }
  res.writeHead(200, { "Content-Length": body.length });
  if (++downloads > 1) { res.end(body); return; }
  res.write(body.slice(0, 1000));
  setTimeout(function () { res.destroy(); }, 50);
}).listen(0, "127.0.0.1", function () {
  var opts = { base: "http://127.0.0.1:" + server.address().port + "/", get: http.get, stallMs: 2000, limitMs: 5000,
    allowed: function (u) { return u.hostname === "127.0.0.1"; } };
  getClip(dir, clip, opts).then(function () { throw new Error("a broken download was accepted"); }, function (e) {
    assert.strictEqual(e.message, "The connection broke off.");
    assert.deepStrictEqual(fs.readdirSync(dir), []);
    return getClip(dir, clip, opts);
  }).then(function () {
    assert.ok(fs.readFileSync(path.join(dir, "clip")).equals(body));
    return update;
  }).then(function () {
    process.exit(0);
  }).catch(function (e) {
    console.error(e);
    process.exit(1);
  });
});
