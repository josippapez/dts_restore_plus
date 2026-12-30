/* Luna method getClip: puts a test clip into the app's folder, where the page plays it and the
 * self-test reads it. */
"use strict";

var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var CLIPS = require("./clips").CLIPS;
var PAYLOAD_TESTS = require("./constants").PAYLOAD_TESTS;
var SERVICE_DIR = require("./constants").SERVICE_DIR;
var parseKv = require("./parse-kv").parseKv;
var rootExec = require("./root-exec").rootExec;
var service = require("./runtime").service;

// The package has no testfiles folder.
function getClipSteps(node, helper, key) {
  return [
    APPBASE_PRELUDE,
    'mkdir -p "' + PAYLOAD_TESTS + '" && chmod 755 "' + PAYLOAD_TESTS + '"',
    '"' + node + '" "' + helper + '" "' + PAYLOAD_TESTS + '" ' + key + ' </dev/null 2>&1',
    'exit 0'
  ].join("\n");
}

var clipRuns = {};      // key -> its download, so that a second ask waits for it instead of writing the same file

/* getClip: {clip} is a key of CLIPS, and only such a key reaches the shell. */
service.register("getClip", function (message) {
  var key = message.payload && message.payload.clip;
  var node = process.execPath, helper = SERVICE_DIR + "/get-clip.js", safe = /^\/[\w\/.+-]+$/;
  if (!Object.prototype.hasOwnProperty.call(CLIPS, key)) {
    message.respond({ returnValue: false, errorText: "No such test clip." });
    return;
  }
  if (!safe.test(node) || !safe.test(helper)) {
    message.respond({ returnValue: false, errorText: "Unexpected install path: " + node + " " + helper });
    return;
  }
  if (!clipRuns[key]) {
    clipRuns[key] = rootExec(getClipSteps(node, helper, key)).then(function (r) {
      delete clipRuns[key];
      if (!/^OK$/m.test(r.stdout)) throw new Error(parseKv(r.stdout).ERR || "The download didn't finish.");
    }, function (e) {
      delete clipRuns[key];
      throw e;
    });
  }
  clipRuns[key].then(function () {
    message.respond({ returnValue: true });
  }, function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});
