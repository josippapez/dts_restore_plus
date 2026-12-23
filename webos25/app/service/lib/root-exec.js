/* Root exec helper: runs a shell command as root through the Homebrew Channel exec
 * service. Split out of service.js; the code is moved as it was. */
"use strict";

var HBC_EXEC = require("./constants").HBC_EXEC;
var HOME_PRELUDE = require("./constants").HOME_PRELUDE;
var service = require("./runtime").service;

/* =======================================================================
 * Root exec helper (hardened; carried over from the single-target app)
 * ===================================================================== */
/**
 * Run a shell command as root via the Homebrew Channel exec service.
 * Resolves on transport success with {stdout,stderr,returnValue}; rejects
 * only when the Luna call itself fails (HBC missing / TV not rooted).
 */
function rootExec(command, retried) {
  return new Promise(function (resolve, reject) {
    // ls-hubd's LD_PRELOAD (libsystrim) makes every fork ~5x slower; SSH/CLI shells run without it.
    service.call(HBC_EXEC, { command: "unset LD_PRELOAD\n" + HOME_PRELUDE + "\n" + command }, function (msg) {
      var p = (msg && msg.payload) ? msg.payload : {};
      // The Homebrew Channel exec service returns the output in `stdoutString` /
      // `stderrString` (plus base64 `stdoutBytes`/`stderrBytes`) -- NOT `stdout` /
      // `stderr`. Read the *String fields (fall back to the plain names in case a
      // future/other bridge uses them).
      var out = (p.stdoutString !== undefined) ? p.stdoutString : (p.stdout || "");
      var err = (p.stderrString !== undefined) ? p.stderrString : (p.stderr || "");
      var noOutput = p.stdout === undefined && p.stderr === undefined &&
                     p.stdoutString === undefined && p.stderrString === undefined;
      if (p.returnValue === false && noOutput) {
        // The bus says the Homebrew Channel never read the call, so nothing ran:
        // its service was shutting down as the call came. Send it once more.
        if (!retried && /^Message not processed/.test(p.errorText || "")) {
          rootExec(command, true).then(resolve, reject);
          return;
        }
        reject({
          errorText: p.errorText || "exec call failed - is the Homebrew Channel installed and the TV rooted?",
          raw: p
        });
        return;
      }
      resolve({
        stdout: out,
        stderr: err,
        returnValue: p.returnValue !== false
      });
    });
  });
}

module.exports = {
  rootExec: rootExec
};
