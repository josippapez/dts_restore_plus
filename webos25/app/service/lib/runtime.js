/* Process-wide runtime: the optional hash helpers, the call-counting KeepAlive, and
 * the one webos-service instance every Luna method registers on. Split out of
 * service.js; the code is moved as it was. */
"use strict";

var PKG_ID = require("./constants").PKG_ID;

var Service = require("webos-service");

/* md5 of a string, used only to cross-check the installed boot script against the
 * one this build would write (see hookStaleness). Guarded because the gate-stamp
 * comparison is the primary signal and must not be taken down by an unavailable
 * core module: without this, staleness is judged on the stamp alone. */
var md5hex = null;
var sha256hex = null;
try {
  var _crypto = require("crypto");
  md5hex = function (str) { return _crypto.createHash("md5").update(str, "utf8").digest("hex"); };
  sha256hex = function (str) { return _crypto.createHash("sha256").update(str, "utf8").digest("hex"); };
} catch (e) {
  md5hex = null;
  sha256hex = null;
}

/* webos-service exits 5 s after its last call ends, and stops that timer for a new
 * call only once LG's activity manager has answered for it. A call that came in at
 * the 5 s mark was lost and its caller got "Message not processed" (issue #70).
 * Like the Homebrew Channel's own service: count calls here, and exit once none has
 * run for 30 s. */
var IDLE_EXIT_MS = 30000;
function KeepAlive(idleMs, exit) {
  this.calls = 0;
  this.timer = null;
  this.idleMs = idleMs;
  this.exit = exit;
  this.idle();
}
KeepAlive.prototype.idle = function () {
  var self = this;
  clearTimeout(this.timer);
  this.timer = setTimeout(function () {
    if (self.calls === 0) self.exit(); else self.idle();
  }, this.idleMs);
};
KeepAlive.prototype.create = function (spec, callback) {
  this.calls++;
  if (callback) callback({ returnValue: true });
};
// webos-service reads an adopt's answer from .payload.
KeepAlive.prototype.adopt = function (activity, callback) {
  this.calls++;
  if (callback) callback({ payload: { returnValue: true } });
};
KeepAlive.prototype.complete = function (activity, callback) {
  if (--this.calls === 0) this.idle();
  if (callback) callback({ returnValue: true });
};
var service = new Service(PKG_ID, new KeepAlive(IDLE_EXIT_MS, function () { process.exit(0); }));

module.exports = {
  md5hex: md5hex,
  sha256hex: sha256hex,
  service: service
};
