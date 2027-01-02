/* DTS Enabler - actions: refresh status, update banner, enable/disable/uninstall/restart.
 * Part of the frontend controller (see core.js); plain script, shares globals with its siblings. */

"use strict";

/* ---------------------------------------------------------------------- */
/* Actions                                                                 */
/* ---------------------------------------------------------------------- */

// The live status takes seconds, so launch shows the last one this TV reported.
// Presses that change the TV wait for the live one: steps picked from an old status could be wrong.
// Those that only open or close something don't, so a slow check never locks the app.
var STATUS_KEY = "dtsenabler.lastStatus";
var statusLive = false;
var ONLY_OPENS = /^(tile(Sound|Volume|More)|btn(\w+Back|News|NewsAgain|Details|Advanced|Verdict|\w+Report))$/;

function cachedStatus() {
  try {
    var raw = window.localStorage && window.localStorage.getItem(STATUS_KEY);
    return raw ? JSON.parse(raw) : null;
  } catch (e) { return null; }
}

function holdUntilLive(e) {
  if (statusLive && !finishing) return;
  var el = e.target && e.target.closest ? e.target.closest("[data-nav]") : null;
  if (!el || (usedBefore && ONLY_OPENS.test(el.id))) return;
  e.preventDefault();
  e.stopPropagation();
  toast(finishing ? "Finishing the update, one moment…" : "Checking this TV, one moment…", "busy");
}

// quiet keeps the toast of the change that asked for this refresh on screen.
function refreshStatus(quiet) {
  if (!quiet) toast("Detecting target…", "busy");
  return callService("status", {}).then(function (res) {
    statusLive = true;
    try { window.localStorage.setItem(STATUS_KEY, JSON.stringify(res)); } catch (e) {}
    renderStatus(res);
    renderNewsButton();
    if (!quiet && res.cleaningUp) toast("The TV is cleaning up");
    else if (!quiet) toast("Detected: " + (res.profile || "unknown"), res.supported ? "ok" : "err");
    return res;   // callers poll on this (see doAppDts)
  }).catch(function (err) {
    statusLive = true;
    toast("Status failed: " + errText(err), "err");
    setVal("stActive", "Couldn't check", "warn");
    $("heroTitle").textContent = "Couldn't check this TV";
  });
}

/* After an app update the TV keeps the old files until Enable runs again. Where nothing stands in its
 * way (updateWaiting), that happens by itself: when the app opens, and before a switch is turned on.
 * Answers whether the TV uses the app's files now. If it didn't work, the home card offers Apply. */
var finishing = false;
function finishUpdate() {
  if (!lastStatus.updateWaiting) return Promise.resolve(true);
  finishing = true;
  renderStatus(lastStatus);
  toast("Finishing the update…", "busy");
  return callService("finishUpdate", {}).then(function () {
    finishing = false;
    toast("The update is in use now", "ok");
    return refreshStatus(true).then(function () { return true; });
  }, function (e) {
    finishing = false;
    renderStatus(lastStatus);
    toast("The update isn't in use yet: " + errText(e), "err");
    return false;
  });
}

/* Update banner. checkUpdate runs after the first status load, when the user comes back to
 * the app and on Check again. It fails quietly (offline, no release yet): the banner just
 * stays hidden. Update now sends back exactly what checkUpdate answered, which is all the
 * service accepts. The app is killed when the package is replaced, so the progress line
 * only lives until then. */
var offeredUpdate = null;
var updatePoll = null;

function checkUpdate() {
  return callService("checkUpdate", {}).then(function (res) {
    if (!res || !res.newer || !res.ipkUrl || !res.ipkHash) return;
    offeredUpdate = res;
    $("updateLatest").textContent = res.latest;
    $("btnUpdate").hidden = false;
  }).catch(function () {});
}

function pollUpdate(line, failed) {
  callService("updateStatus", {}).then(function (st) {
    if (st.failed) {
      stopUpdatePoll();
      line.textContent = "The update failed: " + (st.errorText || "unknown error");
      failed();
      return;
    }
    var pct = typeof st.progress === "number" ? " " + Math.round(st.progress) + "%" : "";
    line.textContent = (st.statusText || "Updating…") + pct;
    if (st.finished) stopUpdatePoll();
  }).catch(function () {});
}

function stopUpdatePoll() {
  if (updatePoll) { clearInterval(updatePoll); updatePoll = null; }
}

// offer: what checkUpdate or testVersions answered. line shows the progress. failed: lets the user press again.
function startUpdate(method, offer, line, failed) {
  line.hidden = false;
  line.textContent = "Starting the update…";
  callService(method, { ipkUrl: offer.ipkUrl, ipkHash: offer.ipkHash }).then(function () {
    updatePoll = setInterval(function () { pollUpdate(line, failed); }, 2000);
  }).catch(function (err) {
    line.textContent = "The update could not start: " + errText(err);
    failed();
  });
}

function doUpdate() {
  if (!offeredUpdate) return;
  $("btnUpdate").disabled = true;
  $("updateBanner").hidden = false;
  startUpdate("installUpdate", offeredUpdate, $("updateProgress"), function () { $("btnUpdate").disabled = false; });
}

function doEnable() {
  if (!lastSupported) { toast("DTS was not turned on: this TV is not supported", "err"); return; }
  toast("Turning on DTS…", "busy");
  callService("enable", {}).then(function (r) {
    toast("DTS is on (" + (r.profile || "?") + ")", "ok");
    return refreshStatus();
  }).catch(function (e) { toast("DTS was not turned on: " + errText(e), "err"); });
}

// Two-step "Turn on and try it" (force-enable): a remote misclick must
// not apply it. First press only arms the button (label changes); the
// second press actually calls enable with {force:true}. Arming is reset by
// renderVerdict() on any re-detect, and by a blur listener below on focus
// moving elsewhere (navigation away without a re-detect).
function doForceEnable() {
  if (!forcePending) {
    forcePending = true;
    $("btnForce").textContent = "Press again to turn it on";
    return;
  }
  forcePending = false;
  $("btnForce").textContent = "Turn on and try it";
  toast("Turning on DTS…", "busy");
  callService("enable", { force: true }).then(function (r) {
    toast("DTS is on. Play a film to try it", "ok");
    return refreshStatus();
  }).catch(function (e) { toast("DTS was not turned on: " + errText(e), "err"); });
}

/* Disable/Uninstall can now succeed PARTIALLY, and saying so is the point.
 *
 * The service reports registryReverted:false when LG's plugin registry could not
 * be rebuilt, uninstallDeferred:true when the staged files were kept on purpose
 * because of that, and unmountWarning when an override could not be detached even
 * lazily. Printing "registry restored to stock" over any of those would be exactly
 * the silent-partial-success this whole change exists to remove -- so the happy
 * text is only used when nothing was flagged, and r.warning carries the detail.
 */
function completionToast(r, okText, deferredText) {
  if (r && r.warning) {
    toast((r.uninstallDeferred ? deferredText : okText) + ". " + r.warning, "err");
  } else {
    toast(okText, "ok");
  }
}

function doDisable() {
  toast("Disabling DTS…", "busy");
  callService("disable", {}).then(function (r) {
    completionToast(r,
      "DTS disabled. Reboot the TV so every app drops the patch",
      "DTS disable incomplete");
    return refreshStatus(true);
  }).catch(function (e) { toast("Disable failed: " + errText(e), "err"); });
}

function doUninstall() {
  toast("Uninstalling…", "busy");
  callService("uninstall", {}).then(function (r) {
    completionToast(r,
      "Uninstalled. Reboot the TV so every app drops the patch",
      "Uninstall deferred. Files kept on purpose; reboot and try again");
    return refreshStatus(true);
  }).catch(function (e) { toast("Uninstall failed: " + errText(e), "err"); });
}

// A real restart: with Quick Start+ on, the remote's power button is only standby.
// Press twice, as it stops whatever is playing; moving away resets it.
var restartPending = false;
function restartButtonReset() {
  restartPending = false;
  $("btnRestart").textContent = "Restart TV";
}
function doRestart() {
  if (!restartPending) {
    restartPending = true;
    $("btnRestart").textContent = "Press again to restart now";
    return;
  }
  restartButtonReset();
  toast("Restarting the TV…", "busy");
  callService("rebootTv", {}).catch(function (e) { toast("Could not restart: " + errText(e), "err"); });
}

function doAppDts(on) {
  toast(on ? "Turning on…" : "Turning off…", "busy");
  callService("setAppDts", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doDvFull(on) {
  toast(on ? "Turning on…" : "Turning off…", "busy");
  callService("setDvL5Full", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doDvHdr10(on) {
  toast(on ? "Turning on…" : "Turning off…", "busy");
  callService("setDvHdr10", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doMkvFix(on) {
  toast(on ? "Turning on\u2026" : "Turning off\u2026", "busy");
  callService("setMkvFix", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus(true);
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doWifiCheck(on) {
  toast(on ? "Turning on and checking your Wi-Fi\u2026" : "Turning off\u2026", "busy");
  callService("setWifiCheck", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doP7Own(on) {
  toast(on ? "Turning on…" : "Turning off…", "busy");
  callService("setP7Own", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doDvFel(on) {
  toast(on ? "Turning on…" : "Turning off…", "busy");
  callService("setDvFel", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doHi10(on) {
  toast(on ? "Turning on…" : "Turning off…", "busy");
  callService("setHi10", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doHttpsFast(on) {
  toast(on ? "Turning on…" : "Turning off…", "busy");
  callService("setHttpsFast", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doThdNative(on) {
  toast(on ? "Turning on…" : "Turning off…", "busy");
  callService("setTruehdNative", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doThdAtmos(on) {
  toast(on ? "Turning on…" : "Turning off…", "busy");
  callService("setTruehdAtmos", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doDtsx(on) {
  var arm = on ? V.dtsxView(lastStatus).arm : "";
  if (arm && armedChoice !== "dtsx") {
    armedChoice = "dtsx";
    setSwitchState("sDtsx", arm, "warn");
    return;
  }
  armedChoice = "";
  toast(on ? "Turning on…" : "Turning off…", "busy");
  callService("setDtsx", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}

function doEarcMat(on) {
  toast(on ? "Turning on…" : "Turning off…", "busy");
  callService("setEarcMat", { enabled: on }).then(function (res) {
    toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
    return refreshStatus();
  }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
}
