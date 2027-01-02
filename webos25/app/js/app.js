/* DTS Enabler - startup: wires the page up and starts the first status load.
 * Part of the frontend controller (see core.js). Loads last: it runs at load time and needs
 * everything the sibling scripts define. */

"use strict";

/* ---------------------------------------------------------------------- */
/* Wire up                                                                 */
/* ---------------------------------------------------------------------- */

// The Sound screen opens on the choice that is picked now.
function homeSoundStart() { return $("cardReceiver").hidden ? $("listenTv") : $("rxTile-" + V.choiceOf(lastStatus)); }

function loadVersion() {
  if (typeof XMLHttpRequest === "undefined") return;
  var x = new XMLHttpRequest();
  x.open("GET", "appinfo.json");
  x.onload = function () {
    var v = "";
    try { v = JSON.parse(x.responseText).version; } catch (e) { /* no version line */ }
    if (!v) return;
    $("hdrVersion").textContent = "Version " + v;
    appVersion = v;
    renderNewsButton();
  };
  x.send();
}

function init() {
  $("btnEnable").addEventListener("click", doEnable);
  $("btnDisable").addEventListener("click", doDisable);
  $("btnUninstall").addEventListener("click", doUninstall);
  $("btnRestart").addEventListener("click", doRestart);
  $("btnRestart").addEventListener("blur", restartButtonReset);
  $("btnRefresh").addEventListener("click", function () { refreshStatus(); checkUpdate(); });
  // The TV keeps the app open in the background, so a new version can come out while it waits.
  document.addEventListener("visibilitychange", function () { if (!document.hidden) checkUpdate(); });
  // LG's settings open over the app without hiding it, and the sound output can change there.
  window.addEventListener("focus", function () { if (statusLive) refreshStatus(true); });
  $("btnUpdate").addEventListener("click", doUpdate);
  $("btnNews").addEventListener("click", function () { openNews(this); });
  $("btnTestVersions").addEventListener("click", function () { openTestVersions(this); });
  $("btnDetails").addEventListener("click", function () {
    var open = this.getAttribute("aria-expanded") !== "true";
    $("techDetails").hidden = !open;
    this.setAttribute("aria-expanded", open ? "true" : "false");
  });
  $("btnForce").addEventListener("click", doForceEnable);
  // Navigation away from the armed button (without a re-detect) also
  // disarms it: a misclick elsewhere must never leave it primed.
  $("btnForce").addEventListener("blur", forceButtonReset);
  $("btnVerdict").addEventListener("click", function () {
    verdictOpen = !verdictOpen;
    renderHero(lastStatus, lastStatus.verdict || (lastSupported ? "verified" : "unverified"), false);
    if (verdictOpen) $("verdictBlock").scrollIntoView({ block: "nearest" });
  });
  $("btnTellUs").addEventListener("click", function () { openReport(this); });
  $("btnCheck").addEventListener("click", function () { openTest(this); });
  $("tileSound").addEventListener("click", function () { openScreen("sound", this); setFocus(homeSoundStart()); });
  $("tileVolume").addEventListener("click", function () { openScreen("volume", this); setFocus($("gDtsUp")); });
  $("tileMore").addEventListener("click", function () { openScreen("settings", this); setFocus($("btnDetails")); });
  ["btnSoundBack", "btnVolumeBack", "btnSettingsBack", "btnTestBack", "btnReportBack", "btnNewsBack",
    "btnTestVersionsBack"].forEach(function (id) {
    $(id).addEventListener("click", goBack);
  });
  $("listenTv").addEventListener("click", function () { listenPick = "tv"; renderReceiver(lastStatus); });
  $("listenRx").addEventListener("click", function () { listenPick = "rx"; renderReceiver(lastStatus); });
  $("btnAdvanced").addEventListener("click", function () {
    var open = this.getAttribute("aria-expanded") !== "true";
    $("advancedBody").hidden = !open;
    this.setAttribute("aria-expanded", open ? "true" : "false");
    $("advancedLabel").textContent = open ? "Hide dialogue and compression" : "Dialogue and compression";
  });
  $("btnClips").addEventListener("click", function () { clipsOpen(this.getAttribute("aria-expanded") !== "true"); });
  $("btnTest").addEventListener("click", function () { runSelfTest(false); });
  $("btnPlayMp4").addEventListener("click", function () { doPlay("mp4"); });
  $("btnPlayTs").addEventListener("click", function () { doPlay("ts"); });
  $("btnPlayM2ts").addEventListener("click", function () { doPlay("m2ts"); });
  $("btnPlayTrueHd").addEventListener("click", function () { doPlay("truehd"); });
  wireSwitch("appDts", doAppDts);
  wireSwitch("dtsx", doDtsx);
  $("dtsx").addEventListener("blur", function () {
    if (armedChoice === "dtsx") { armedChoice = ""; renderDtsxText(lastStatus); }
  });
  wireSwitch("earcMat", doEarcMat);
  wireSwitch("dvFull", doDvFull);
  wireSwitch("dvHdr10", doDvHdr10);
  wireSwitch("p7Own", doP7Own);
  wireSwitch("dvFel", doDvFel);
  wireSwitch("hi10", doHi10);
  wireSwitch("httpsFast", doHttpsFast);
  wireSwitch("mkvFix", doMkvFix);
  wireSwitch("wifiCheck", doWifiCheck);
  $("btnMkvReport").addEventListener("click", function () { openReport(this); });
  wireSwitch("thdNative", doThdNative);
  wireSwitch("thdAtmos", doThdAtmos);
  $("btnRouteLog").addEventListener("click", function () {
    var box = $("routeLog");
    box.hidden = false;
    box.textContent = "Reading…";
    callService("routeLog", {}).then(function (r) {
      box.textContent = r.log ? r.log : "No receiver log yet. Play something with the receiver on, then try again.";
      // The remote cannot scroll this box, so show its end: the newest lines.
      box.scrollTop = box.scrollHeight;
    }, function (e) {
      box.textContent = "Could not read the log: " + (e && (e.errorText || e.message) || e);
    });
  });
  ["off", "dts", "dd", "dtshd"].forEach(function (id) {
    var b = $("rxTile-" + id);
    b.addEventListener("click", function () { pickChoice(id); });
    // Moving away disarms a pending second press.
    b.addEventListener("blur", function () { if (armedChoice === id) renderReceiver(lastStatus); });
  });
  wireSwitch("multich", function (on) {
    runPlan([{ method: "setMultich", params: { enabled: on } }],
      on ? "Turning on 5.1 PCM…" : "Turning off 5.1 PCM…");
  });
  wireSwitch("dtsSend", function (on) {
    runPlan([{ method: "setDtsSend", params: { enabled: on } }],
      on ? "Turning on DTS to the receiver…" : "Turning off DTS to the receiver…");
  });
  wireSwitch("hdmiDts", doHdmiDts);
  $("hdmiDts").addEventListener("blur", function () { if (armedChoice === "hdmiDts") renderReceiver(lastStatus); });
  [1, 2, 3, 4].forEach(function (n) {
    $("hdmiDtsIn" + n).addEventListener("click", function () { pickHdmiDtsInput(n); });
  });
  wireSwitch("hdmiHold", function (on) {
    runPlan([{ method: "setHdmiHold", params: { enabled: on } }],
      on ? "Turning on Prevent short dropouts…" : "Turning off Prevent short dropouts…");
  });
  wireSwitch("rxPlaysDtshd", function (on) {
    runPlan([{ method: "setRxPlaysDtshd", params: { enabled: on } }],
      on ? "Sending DTS-HD to the receiver…" : "Letting the TV decode DTS again…");
  });
  wireSwitch("hbr", function (on) {
    runPlan([{ method: "setHd44Hbr", params: { enabled: on } }],
      on ? "Turning on full-rate DTS-HD…" : "Turning off full-rate DTS-HD…");
  });
  wireSwitch("dtsEac3", function (on) {
    runPlan([{ method: "setDtsEac3", params: { enabled: on } }],
      on ? "Turning on Dolby Digital Plus for DTS…" : "Turning off Dolby Digital Plus for DTS…");
  });
  wireSwitch("c1TrueHd", function (on) {
    runPlan([{ method: "setC1TrueHd", params: { enabled: on } }],
      on ? "Turning on TrueHD decoding…" : "Turning off TrueHD decoding…");
  });
  $("btnRxTest").addEventListener("click", function () { openTest(this); });
  $("btnRxReport").addEventListener("click", function () { openReport(this); });
  $("btnListenReport").addEventListener("click", function () { openReport(this); });
  $("btnCheckReport").addEventListener("click", function () { openReport(this); });
  $("btnRepShare").addEventListener("click", doShare);
  $("btnTPlay").addEventListener("click", function () { testPlay("dts"); });
  $("btnTPlayThd").addEventListener("click", function () { testPlay("truehd"); });
  $("btnTAgain").addEventListener("click", function () { openTest(this); });
  $("btnTHome").addEventListener("click", goHome);
  $("btnTReport").addEventListener("click", function () { openReport(this); });
  $("tVideo").addEventListener("error", function () {
    if (currentScreen === "test" && testRun.step < 4) {
      toast("The in-app player couldn't play the sample. Try a file from USB in the Media Player.", "err");
    }
  });
  Array.prototype.slice.call(document.querySelectorAll("[data-display]")).forEach(function (b) {
    b.addEventListener("click", function () { testAnswerDisplay(b.getAttribute("data-display")); });
  });
  Array.prototype.slice.call(document.querySelectorAll("[data-skip]")).forEach(function (b) {
    b.addEventListener("click", function () { testAnswerSkip(b.getAttribute("data-skip")); });
  });
  $("btnAb").addEventListener("click", doAbRender);
  $("btnAbA").addEventListener("click", function () { doAbPlay("a"); });
  $("btnAbB").addEventListener("click", function () { doAbPlay("b"); });
  // A <video>/<audio> src that the pipeline can't handle fails via `error` on
  // the element, not via the play() promise, so report that path too.
  $("abPlayer").addEventListener("error", function () {
    toast("The in-app player couldn't load the rendered clip; the measured numbers above still hold.", "err");
  });
  // Don't leave ~1 MB of rendered wav in the app directory after we're gone.
  window.addEventListener("pagehide", function () {
    callService("abCleanup", {}).catch(function () { /* best effort */ });
  });

  // Gain +/- steppers (data-gain = which codec, data-step = delta in dB).
  var stepBtns = document.querySelectorAll("[data-gain][data-step]");
  for (var i = 0; i < stepBtns.length; i++) {
    stepBtns[i].addEventListener("click", function () {
      stepGain(this.getAttribute("data-gain"), parseFloat(this.getAttribute("data-step")));
    });
  }

  // DRC preset cycling buttons (data-preset = which codec, data-pdir = +1/-1).
  var presetBtns = document.querySelectorAll("[data-preset][data-pdir]");
  for (var j = 0; j < presetBtns.length; j++) {
    presetBtns[j].addEventListener("click", function () {
      stepPreset(this.getAttribute("data-preset"), parseInt(this.getAttribute("data-pdir"), 10));
    });
  }

  // Dialogue (center) boost +/- steppers (data-center = which codec, data-step = delta in dB).
  var centerBtns = document.querySelectorAll("[data-center][data-step]");
  for (var k = 0; k < centerBtns.length; k++) {
    centerBtns[k].addEventListener("click", function () {
      stepCenter(this.getAttribute("data-center"), parseFloat(this.getAttribute("data-step")));
    });
  }

  Array.prototype.slice.call(document.querySelectorAll("[data-nav]")).forEach(wirePointerFocus);
  wireScrollHints();
  document.addEventListener("keydown", onKey);
  document.addEventListener("click", holdUntilLive, true);

  // Start on the card's main button: the live status may change which one that is.
  var cached = cachedStatus();
  usedBefore = !!cached;
  if (cached) renderStatus(cached);
  var start = homeStart();
  setFocus(start);
  refreshStatus().then(finishUpdate).then(function () {
    if (start.classList.contains("is-focused")) setFocus(homeStart());
    return checkUpdate();
  });
  loadGain();
  loadVersion();
}

if (document.readyState === "loading") {
  document.addEventListener("DOMContentLoaded", init);
} else {
  init();
}
