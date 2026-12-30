"use strict";
/* Debug info was half of the package after the test clips went. A branch from before that can
 * bring it back in a merge, and nothing on a TV would show it. */
var test = require("node:test");
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var spawnSync = require("node:child_process").spawnSync;
var ROOT = require("./helpers.js").ROOT;

// The section names of a 32-bit little-endian ELF file.
function sections(file) {
  var b = fs.readFileSync(file), at = b.readUInt32LE(32), size = b.readUInt16LE(46), count = b.readUInt16LE(48);
  var names = b.readUInt32LE(at + b.readUInt16LE(50) * size + 16), out = [];
  for (var i = 0; i < count; i++) {
    var from = names + b.readUInt32LE(at + i * size);
    out.push(b.toString("latin1", from, b.indexOf(0, from)));
  }
  return out;
}

test("the libraries we ship have no debug info and no symbol table", function () {
  var git = spawnSync("git", ["ls-files", "gst", "webos25/restore"], { cwd: ROOT, encoding: "utf8" });
  var files = git.stdout.split("\n").filter(function (f) { return /\.so(\.\d+)*$/.test(f); });
  assert.ok(files.length > 30, "found the libraries");
  // Its patch lies outside every section, so strip would remove it (RELEASING.md).
  var kept = files.splice(files.indexOf("gst/libgstmatroska.so"), 1)[0];
  assert.ok(sections(path.join(ROOT, kept)).indexOf(".debug_info") !== -1, "this test can see debug info");
  var heavy = files.filter(function (f) {
    return sections(path.join(ROOT, f)).some(function (s) { return /^\.debug|^\.symtab$/.test(s); });
  });
  assert.deepEqual(heavy, [], "strip these: RELEASING.md, \"No debug info in the libraries\"");
});
