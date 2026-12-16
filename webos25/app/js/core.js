/* DTS Enabler (universal) - frontend controller.
 *
 * Talks to our own JS service (io.github.josippapez.dtsenabler.service), which detects
 * the TV generation and shells the matching mechanism out as root through the
 * Homebrew Channel exec service. The frontend never touches root directly.
 * Most calls (detect/status/enable/disable/uninstall/test) take no parameters;
 * setMakeupGain is the one exception, sending {dts, truehd} gain dB values plus
 * {presetDts, presetThd} DRC presets (off/light/medium/night) and {centerDts,
 * centerThd} dialogue-boost dB values. The service clamps/validates all of it
 * (gain to [-20,+20], center to [-10,+10], preset against a fixed enum) before
 * any of it ever reaches a shell command.
 *
 * callService() uses webOS.service.request when the platform bridge is present,
 * and falls back to a raw PalmServiceBridge so the UI is testable in a plain
 * browser too.
 */

"use strict";

var SERVICE = "luna://io.github.josippapez.dtsenabler.service";
// js/view.js: what the receiver card, the test and the report show for a status.
var V = window.DtsView;

/* ---------------------------------------------------------------------- */
/* Service bridge                                                          */
/* ---------------------------------------------------------------------- */

function callService(method, params, retried) {
  return callOnce(method, params || {}).catch(function (err) {
    // The bus says our service never read the call: it was shutting down as the
    // call came. Nothing ran, so send it once more.
    if (!retried && err && /^Message not processed/.test(err.errorText || "")) {
      return callService(method, params, true);
    }
    throw err;
  });
}

function callOnce(method, params) {
  return new Promise(function (resolve, reject) {
    if (window.webOS && window.webOS.service && window.webOS.service.request) {
      window.webOS.service.request(SERVICE, {
        method: method,
        parameters: params,
        onSuccess: function (res) {
          if (res && res.returnValue === false) { reject(res); } else { resolve(res); }
        },
        onFailure: function (err) { reject(err); }
      });
      return;
    }
    if (window.PalmServiceBridge) {
      var bridge = new window.PalmServiceBridge();
      bridge.onservicecallback = function (raw) {
        var res;
        try { res = JSON.parse(raw); } catch (e) { reject({ errorText: "bad JSON: " + raw }); return; }
        if (res && res.returnValue === false) { reject(res); } else { resolve(res); }
      };
      bridge.call(SERVICE + "/" + method, JSON.stringify(params));
      return;
    }
    reject({ errorText: "No webOS service bridge available (not running on a TV?)" });
  });
}

/* ---------------------------------------------------------------------- */
/* DOM helpers                                                             */
/* ---------------------------------------------------------------------- */

function $(id) { return document.getElementById(id); }

var toastTimer = null;
function toast(msg, kind) {
  var t = $("toast");
  t.textContent = msg;
  t.className = "toast" + (kind ? " toast--" + kind : "");
  t.hidden = false;
  if (toastTimer) { clearTimeout(toastTimer); toastTimer = null; }
  if (kind !== "busy") {
    toastTimer = setTimeout(function () { t.hidden = true; }, 5200);
  }
}

function setVal(id, text, cls) {
  var el = $(id);
  el.textContent = text;
  el.className = cls ? "val--" + cls : "";
}

function errText(err) {
  if (!err) return "unknown error";
  var text = err.errorText || err.stderr || err.message || JSON.stringify(err);
  // webOS 11 refuses the Homebrew Channel call until the boot hook has added its
  // permission group, and an app update from <= 2.7.42 cannot run Enable to install
  // that hook. The toast is gone in 5s, so the fix stays on screen instead.
  // "Message not processed" is a call lost while a service shut down, not this.
  if (/Denied method call/.test(text)) $("permBlock").hidden = false;
  return text;
}
