"use strict";
/* The service's own Luna traffic: it stays up while calls run (issue #70), and an exec
 * call the bus reports as never read is sent once more. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var h = require("./helpers");

function wait(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }

test("webos-service gets our call count, which exits only after 30 s without a call", function () {
  var keepAlive = h.loadService().bus.keepAlive;
  assert.strictEqual(typeof (keepAlive && keepAlive.create), "function", "the service hands webos-service its own activity manager");
  assert.strictEqual(keepAlive.idleMs, 30000);
});

test("a call is counted as it comes in, so the idle exit cannot fire under it", async function () {
  var s = h.loadService();
  var exits = 0, ran = false;
  var keepAlive = new s.KeepAlive(40, function () { exits++; });
  // webos-service runs the method from this callback; it must not wait for LG's activity manager.
  keepAlive.create("enable", function () { ran = true; });
  assert.strictEqual(ran, true);
  await wait(100);
  assert.strictEqual(exits, 0, "no exit while the call runs");
  keepAlive.complete({}, null);
  await wait(100);
  assert.strictEqual(exits, 1);
});

test("an exec call the bus says was never read is sent once more, and only once", async function () {
  var lost = {returnValue: false, errorCode: -1, errorText: "Message not processed."};
  var s = h.loadService();
  s.bus.replies.push(lost, {returnValue: true, stdoutString: "OK\n", stderrString: ""});
  var r = await s.rootExec("echo OK");
  assert.strictEqual(r.stdout, "OK\n");
  assert.strictEqual(s.bus.calls.length, 2);

  s = h.loadService();
  s.bus.replies.push(lost, lost, {returnValue: true, stdoutString: "OK\n", stderrString: ""});
  await assert.rejects(s.rootExec("echo OK"), {errorText: "Message not processed."});
  assert.strictEqual(s.bus.calls.length, 2);

  s = h.loadService();
  s.bus.replies.push({returnValue: false, errorText: 'Denied method call "exec" for category "/"'});
  await assert.rejects(s.rootExec("echo OK"), {errorText: 'Denied method call "exec" for category "/"'});
  assert.strictEqual(s.bus.calls.length, 1);
});
