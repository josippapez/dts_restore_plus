"use strict";

module.exports = function mockWebOS(status, opts = {}, calls = []) {
  return { service: { request: function (_uri, o) {
    calls.push(o.method + " " + JSON.stringify(o.parameters));
    var read = o.method === "status" || o.method === "getMakeupGain";
    var answer = o.method === "status" ? status
      : o.method === "getMakeupGain" && opts.gain ? opts.gain
      : opts.answers && opts.answers[o.method] || { returnValue: true, summary: "ok" };
    // A list answers call by call, its last answer from then on.
    if (Array.isArray(answer)) answer = answer.length > 1 ? answer.shift() : answer[0];
    (read && opts.hold || Promise.resolve()).then(function () { o.onSuccess(answer); });
  } } };
};
