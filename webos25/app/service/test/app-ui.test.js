"use strict";
/* What the app shows for a given status: js/app.js run against a stub DOM and a
 * service bridge that answers every call with that status. */
var test = require("node:test");
var assert = require("node:assert");
var fs = require("node:fs");
var path = require("node:path");
var vm = require("node:vm");

var APP = path.join(__dirname, "..", "..", "js", "app.js");

function element(id) {
  return new Proxy({ id: id, hidden: true, style: {}, dataset: {}, children: [],
    classList: { add: function () {}, remove: function () {}, toggle: function () {}, contains: function () { return false; } }
  }, {
    get: function (t, k) { return k in t ? t[k] : function () { return null; }; },
    set: function (t, k, v) { t[k] = v; return true; }
  });
}

async function render(status) {
  var els = {};
  var document = {
    readyState: "complete", activeElement: null, body: element("body"),
    getElementById: function (id) { return els[id] || (els[id] = element(id)); },
    querySelectorAll: function () { return []; }, querySelector: function () { return null; },
    createElement: element, addEventListener: function () {}
  };
  var window = { addEventListener: function () {}, webOS: { service: { request: function (uri, o) {
    Promise.resolve().then(function () { o.onSuccess(status); });
  } } } };
  vm.runInNewContext(fs.readFileSync(APP, "utf8"), { window: window, document: document, console: console,
    setTimeout: setTimeout, clearTimeout: clearTimeout, setInterval: function () { return 0; }, clearInterval: function () {} });
  await new Promise(function (r) { setTimeout(r, 50); });
  return els;
}

function status(webos) {
  return { returnValue: true, supported: true, profile: "webos25-armel-gst124", webosVersion: webos };
}

test("the receiver card warns about DTS noise on webOS 26 only", async function () {
  // The stub DOM makes up any id; the real page has to have this one.
  assert.match(fs.readFileSync(path.join(__dirname, "..", "..", "index.html"), "utf8"), /id="ptWebos26"[^>]* hidden>/);
  for (var v of ["11.2.0", "11.0.1"]) {
    var on = await render(status(v));
    assert.strictEqual(on.cardPassthrough.hidden, false, "the receiver card is shown on " + v);
    assert.strictEqual(on.ptWebos26.hidden, false, v);
  }
  for (var w of ["10.3.1", "6.5.0", "1.1.0", "unknown"]) {
    assert.strictEqual((await render(status(w))).ptWebos26.hidden, true, w);
  }
});

test("the 5.1 PCM card is for webOS 25 TVs and shows what it waits for", async function () {
  assert.match(fs.readFileSync(path.join(__dirname, "..", "..", "index.html"), "utf8"), /id="cardMultich" hidden>/);
  var base = status("11.2.0");
  var off = await render(base);
  assert.strictEqual(off.cardMultich.hidden, false);
  assert.strictEqual(off.multich.checked, false);
  assert.strictEqual(off.multich.disabled, false);
  assert.strictEqual(off.sMultich.textContent, "off");
  var waiting = await render(Object.assign({}, base, { multichRequested: true }));
  assert.strictEqual(waiting.multich.checked, true);
  assert.match(waiting.sMultich.textContent, /waiting for an eARC receiver/);
  var on = await render(Object.assign({}, base, { multichRequested: true, multichToReceiver: true }));
  assert.strictEqual(on.sMultich.textContent, "on");
  var c1 = await render(Object.assign({}, base, { profile: "webos6-armel-gst116" }));
  assert.strictEqual(c1.cardMultich.hidden, true);
});
