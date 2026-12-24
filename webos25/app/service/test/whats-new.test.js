"use strict";
/* The text of the What's new screen: js/whats-new.js. */
var test = require("node:test");
var assert = require("node:assert");
var N = require("../../js/whats-new.js");
var KINDS = ["w25", "c1", "c2", "cx", "native"];

test("the app's version has an entry, and the list is newest first", function () {
  var versions = N.NEWS.map(function (n) { return n.version; });
  assert.ok(versions.indexOf(require("../../appinfo.json").version) >= 0, "add this version to js/whats-new.js");
  assert.deepStrictEqual(versions, versions.slice().sort(function (a, b) { return N.compare(b, a); }));
  assert.strictEqual(new Set(versions).size, versions.length);
});

test("every item has a heading and text, and names only kinds of TV the app knows", function () {
  N.NEWS.forEach(function (n) {
    assert.ok(n.items.length, n.version);
    n.items.forEach(function (i) {
      assert.match(i.text, /^[A-Z].*\.$/, n.version);
      assert.ok(N.TYPES.some(function (t) { return t[0] === i.type; }), n.version + ": " + i.type);
      (i.tvs || []).forEach(function (t) { assert.ok(KINDS.indexOf(t) >= 0, n.version + ": " + t); });
    });
  });
});

test("a TV sees its own changes, up to the version it has", function () {
  var versions = function (kind, v) { return N.forTv(kind, v).map(function (n) { return n.version; }); };
  assert.deepStrictEqual(versions("c1", "2.114.1"), ["2.114.0", "2.113.0"]);
  assert.deepStrictEqual(versions("w25", "2.114.0"), ["2.114.0", "2.113.1", "2.112.3", "2.112.0"]);
  assert.deepStrictEqual(versions("none", "2.114.1"), []);
  assert.strictEqual(N.hasNew("w25", "2.114.1", "2.114.0"), true);
  // 2.114.1 only fixed webOS 25 and 26.
  assert.strictEqual(N.hasNew("c1", "2.114.1", "2.114.0"), false);
  assert.strictEqual(N.hasNew("w25", "2.114.0", "2.114.1"), false);
});

test("items go under New, Improved and Fixed, and a heading without items is left out", function () {
  assert.deepStrictEqual(N.groups([{ type: "fix", text: "A." }, { type: "new", text: "B." }, { type: "fix", text: "C." }])
    .map(function (g) { return [g.title].concat(g.items.map(function (i) { return i.text; })); }),
  [["New", "B."], ["Fixed", "A.", "C."]]);
});
