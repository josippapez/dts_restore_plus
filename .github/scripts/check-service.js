"use strict";

// Run without node:test on older TV runtimes. Use the existing test loader to stand in for webos-service.
var assert = require("assert");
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
service.get("httpsGetText")("https://github.com/", 1, 1000).then(function () { process.exit(0); }, function (e) {
  if (!/^TypeError/.test(e.name)) process.exit(0);
  console.error(e);
  process.exit(1);
});
