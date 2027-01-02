"use strict";

/* A script sent to the TV has to define every shell function of ours that it calls: sh only says
 * "not found" on stderr, and the answer reads as no. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var get = require("./service-loader").loadService(function () { this.register = function () {}; }).get;

var NONE = [[]], SWITCH = [[true, true], [false, false]], BOOL = [[true], [false]];
var SCRIPTS = [
  ["w25StatusProbe c2StatusProbe c2SelfTest c2InitScriptBody w25InitScriptBody cxInitScriptBody w25Disable w25Uninstall w25SelfTest " +
    "cxDisable cxUninstall hd44RefreshSteps mkvStatusProbe w25RouteLogSteps w25HdReadinessSteps hd44HdmiProbe hd44HoldProbe " +
    "cxEac3Probe c1HttpsProbe c1DvFelProbe c1TrueHdProbe", NONE],
  ["w25AppDtsSteps w25HdmiDtsSteps w25MultichSteps w25ThdAtmosSteps w25DvL5FullSteps w25DvHdr10Steps w25DvFelSteps " +
    "w25TruehdNativeSteps w25RxPlaysDtshdSteps mkvSteps c1HttpsSteps c1TrueHdSteps cxEac3Steps c1DvFelSteps c1PassthroughSteps " +
    "wifiSteps dtsxSteps earcMatSteps hd44HbrSteps hd44Steps hd44HoldSteps", SWITCH],
  ["cxStatusProbe cxEnable c2Enable c2Disable w25Enable", BOOL],
  ["w25PassthroughSteps", [[true, true], [true, false], [false], [true, undefined], [true, true, true, true, true]]],
  ["hd44HdmiSteps", [[1], [0]]]
];

test("every script defines the shell functions it calls", function () {
  var scripts = {DETECT_PROBE: get("DETECT_PROBE")};
  SCRIPTS.forEach(function (group) {
    group[0].split(" ").forEach(function (name) {
      group[1].forEach(function (args) { scripts[name + " " + JSON.stringify(args)] = get(name).apply(null, args); });
    });
  });
  var ours = {};
  Object.keys(scripts).forEach(function (k) {
    (scripts[k].match(/\b(?:w25|c1|c2|cx|hd44|mars)_\w+(?=\(\))/g) || []).forEach(function (f) { ours[f] = true; });
  });
  assert.ok(ours.w25_hd_no_module);
  var missing = [];
  Object.keys(scripts).forEach(function (k) {
    var code = scripts[k].replace(/^\s*#.*$/gm, "");
    Object.keys(ours).forEach(function (f) {
      // Where a command starts, so that a variable or a file of the same name doesn't count.
      var call = new RegExp("(^|[;&|{(!]|\\b(?:if|then|do|elif|else|while|until))[ \\t]*(?:! )?" + f + "(?=$|[ \\t;)&|\"'])", "m");
      if (call.test(code) && code.indexOf(f + "()") === -1) missing.push(k + " calls " + f);
    });
  });
  assert.deepStrictEqual(missing, []);
});
