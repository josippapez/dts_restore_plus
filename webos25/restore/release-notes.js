#!/usr/bin/env node
/* release-notes.js -- prints the What's new text of one version (app/js/whats-new.js) as the
 * list for its GitHub release page. Exit 1 if that version has no entry.
 *
 * Usage: node webos25/restore/release-notes.js 2.115.0
 */
"use strict";
var News = require("../app/js/whats-new.js");

var TVS = {
  w25: "webOS 25 and 26",
  c1: "C1, G1, A1",
  cx: "CX",
  c2: "C2, G2, CS on webOS 22 to 24",
  native: "TVs with LG's own DTS decoder"
};

var version = String(process.argv[2] || "").replace(/^webos25-/, "");
var entry = News.NEWS.filter(function (n) { return n.version === version; })[0];
if (!entry) {
  console.error("release-notes: no entry for '" + version + "' in webos25/app/js/whats-new.js");
  process.exit(1);
}
console.log(News.groups(entry.items).map(function (g) {
  return "### " + g.title + "\n" + g.items.map(function (i) {
    return "- " + (i.tvs ? "**" + i.tvs.map(function (t) { return TVS[t]; }).join(", ") + ":** " : "") + i.text;
  }).join("\n");
}).join("\n\n"));
