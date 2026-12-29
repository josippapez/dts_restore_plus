/* DTS Enabler - audio settings: make-up gain, DRC preset, dialogue boost, auto-save, A/B compare.
 * Part of the frontend controller (see core.js); plain script, shares globals with its siblings. */

"use strict";

/* ---------------------------------------------------------------------- */
/* Per-codec make-up gain                                                  */
/* ---------------------------------------------------------------------- */

// Stepper state. The service clamps authoritatively; these bounds just keep
// the on-screen value sane while stepping. Mirrors the config contract.
var GAIN_MIN = -20, GAIN_MAX = 20, GAIN_STEP_DECIMALS = 1;
var gainVal = { dts: 0, truehd: 0 };   // what's on screen

var GAIN_EL = { dts: "gainDts", truehd: "gainTruehd" };

// "+3 dB" when whole, "+2.5 dB" otherwise.
function dbText(v) { return (v > 0 ? "+" : "") + (v % 1 === 0 ? v.toFixed(0) : v.toFixed(GAIN_STEP_DECIMALS)) + " dB"; }

function renderGain(which) {
  var el = $(GAIN_EL[which]);
  if (!el) return;
  el.textContent = dbText(gainVal[which]);
}

function stepGain(which, delta) {
  var v = gainVal[which] + delta;
  if (v < GAIN_MIN) v = GAIN_MIN;
  if (v > GAIN_MAX) v = GAIN_MAX;
  // Avoid float drift accumulating over many 0.5 steps.
  gainVal[which] = Math.round(v * 10) / 10;
  renderGain(which);
  queueSaveGain();
}

/* ---------------------------------------------------------------------- */
/* Per-codec DRC preset (Off/Light/Medium/Night)                          */
/* ---------------------------------------------------------------------- */

// Mirrors the EPIC "Preset mapping" table; the service does the actual
// drc/drc_boost/drc_cut mapping and clamping, this is display-only.
var PRESET_ORDER = ["off", "light", "medium", "night"];
var PRESET_LABEL = { off: "Off", light: "Light", medium: "Medium", night: "Night" };
var presetVal = { dts: "off", truehd: "off" };  // what's on screen

var PRESET_EL = { dts: "presetDts", truehd: "presetTruehd" };

function renderPreset(which) {
  var el = $(PRESET_EL[which]);
  if (!el) return;
  el.textContent = PRESET_LABEL[presetVal[which]] || "Off";
}

function stepPreset(which, dir) {
  var idx = PRESET_ORDER.indexOf(presetVal[which]);
  if (idx < 0) idx = 0;
  idx = (idx + dir + PRESET_ORDER.length) % PRESET_ORDER.length;
  presetVal[which] = PRESET_ORDER[idx];
  renderPreset(which);
  queueSaveGain();
}

/* ---------------------------------------------------------------------- */
/* Per-codec dialogue (center-channel) boost                              */
/* ---------------------------------------------------------------------- */

var CENTER_MIN = -10, CENTER_MAX = 10;
var centerVal = { dts: 0, truehd: 0 };   // what's on screen

var CENTER_EL = { dts: "centerDts", truehd: "centerTruehd" };

function renderCenter(which) {
  var el = $(CENTER_EL[which]);
  if (!el) return;
  el.textContent = dbText(centerVal[which]);
}

function stepCenter(which, delta) {
  var v = centerVal[which] + delta;
  if (v < CENTER_MIN) v = CENTER_MIN;
  if (v > CENTER_MAX) v = CENTER_MAX;
  centerVal[which] = Math.round(v * 10) / 10;
  renderCenter(which);
  queueSaveGain();
}

// Read the current on-device values back, if the service exposes them
// (nice-to-have; on failure the controls just keep their Off/0.0 defaults).
// The live read takes seconds, so launch shows the values last read or saved here.
var GAIN_KEY = "dtsenabler.lastGain";

function applyGain(res) {
  if (!res) return;
  if (typeof res.dts === "number") gainVal.dts = res.dts;
  if (typeof res.truehd === "number") gainVal.truehd = res.truehd;
  if (PRESET_LABEL.hasOwnProperty(res.presetDts)) presetVal.dts = res.presetDts;
  if (PRESET_LABEL.hasOwnProperty(res.presetThd)) presetVal.truehd = res.presetThd;
  if (typeof res.centerDts === "number") centerVal.dts = res.centerDts;
  if (typeof res.centerThd === "number") centerVal.truehd = res.centerThd;
}

function keepGain(res) {
  try { window.localStorage.setItem(GAIN_KEY, JSON.stringify(res)); } catch (e) {}
}

function renderAllGain() {
  renderGain("dts"); renderGain("truehd");
  renderPreset("dts"); renderPreset("truehd");
  renderCenter("dts"); renderCenter("truehd");
  renderVolumeTile();
}

function loadGain() {
  try { applyGain(JSON.parse(window.localStorage.getItem(GAIN_KEY))); } catch (e) {}
  renderAllGain();
  return callService("getMakeupGain", {}).then(function (res) {
    keepGain(res);
    applyGain(res);
  }).catch(function () { /* keep what is shown: the last values, or Off/0.0 */ })
    .then(renderAllGain);
}

/* There is no Save button: a change is saved a moment after the last press, so a run of
 * presses is one call. A/B flushes a pending save first, so B is what is on screen. */
var GAIN_SAVE_MS = 700;
var gainTimer = null;

function queueSaveGain() {
  renderVolumeTile();
  $("gainSaved").textContent = "Saving…";
  if (gainTimer) clearTimeout(gainTimer);
  gainTimer = setTimeout(saveGain, GAIN_SAVE_MS);
}

function flushGain() {
  if (!gainTimer) return Promise.resolve();
  clearTimeout(gainTimer);
  return saveGain();
}

function saveGain() {
  gainTimer = null;
  return callService("setMakeupGain", {
    dts: gainVal.dts, truehd: gainVal.truehd,
    presetDts: presetVal.dts, presetThd: presetVal.truehd,
    centerDts: centerVal.dts, centerThd: centerVal.truehd
  }).then(function (r) {
    // A press made while this was in flight has its own save queued: leave the screen alone.
    if (gainTimer) return;
    // Reflect the server-clamped/validated values back into the controls.
    applyGain(r);
    keepGain(r);
    renderAllGain();
    $("gainSaved").textContent = "Saved. Applies from the next video.";
  }).catch(function (e) {
    $("gainSaved").textContent = "Couldn't save. Press a button to try again.";
    toast("Save failed: " + errText(e), "err");
  });
}

/* ---------------------------------------------------------------------- */
/* A/B compare (the DTS test clip: DRC off vs the saved settings)         */
/* ---------------------------------------------------------------------- */

// Filled by abPreview; each is {url, bytes, rendered, meanDb, peakDb, ...}.
// The service stamps a fresh basename into `url` on every render, so the
// player can never serve a previous take -- and the URL must stay free of a
// "?r=" cache-buster: webOS's starfish pipeline does not strip the query, so
// it looks for a file literally named "..._a.wav?r=1" and refuses the clip.
var abState = { a: null, b: null };

function abDb(v) {
  if (typeof v !== "number") return "n/a";
  return (v > 0 ? "+" : "") + v.toFixed(1) + " dB";
}

function abVariantText(v) {
  if (!v) return "Not run yet";
  if (!v.rendered) return "render failed";
  var s = Math.round(v.bytes / 1024) + " KB";
  if (typeof v.meanDb === "number") s += " · mean " + abDb(v.meanDb) + ", peak " + abDb(v.peakDb);
  return s;
}

function abSetPlayEnabled() {
  $("btnAbA").disabled = !(abState.a && abState.a.rendered);
  $("btnAbB").disabled = !(abState.b && abState.b.rendered);
}

function doAbRender() {
  $("btnAb").disabled = true;
  abState.a = abState.b = null;
  abSetPlayEnabled();
  setVal("abA", "rendering…"); setVal("abB", "rendering…");
  setVal("abDelta", "Not run yet"); setVal("abConf", "Not run yet");
  toast("Rendering A/B on the TV (a few seconds)…", "busy");

  flushGain().then(function () { return needClips(["mp4"], sayClip); }).then(function () {
    toast("Rendering A/B on the TV (a few seconds)…", "busy");
    return callService("abPreview", {});
  }).then(function (res) {
    abState.a = res.a || null;
    abState.b = res.b || null;
    setVal("abA", abVariantText(res.a), res.a && res.a.rendered ? "ok" : "warn");
    setVal("abB", abVariantText(res.b), res.b && res.b.rendered ? "ok" : "warn");

    if (res.measured && typeof res.deltaMeanDb === "number") {
      setVal("abDelta", abDb(res.deltaMeanDb) + " mean, " + abDb(res.deltaPeakDb) + " peak",
             res.deltaMeanDb === 0 ? "warn" : "ok");
    } else {
      setVal("abDelta", "not measured: " + (res.measureNote || "no numbers available"), "warn");
    }

    setVal("abConf", res.configUnchanged ? "unchanged (" + res.configProof + ")"
                                         : "CHECK: " + (res.configProof || "could not verify"),
           res.configUnchanged ? "ok" : "warn");

    abSetPlayEnabled();
    if (abState.a || abState.b) {
      toast("A/B ready. Play A, then B, and listen to the same clip twice.", "ok");
    } else {
      toast("A/B render produced nothing playable; see the numbers above.", "err");
    }
  }).catch(function (e) {
    setVal("abA", "Not run yet"); setVal("abB", "Not run yet");
    setVal("abDelta", "Not run yet"); setVal("abConf", "Not run yet");
    abSetPlayEnabled();
    toast("A/B failed: " + errText(e), "err");
  }).then(function () {
    $("btnAb").disabled = V.volumeView(lastStatus).abDisabled;
  });
}

function doAbPlay(which) {
  var v = abState[which];
  if (!v || !v.rendered) return;
  var p = $("abPlayer");
  p.hidden = false;
  p.src = v.url;
  toast("Playing " + v.label, "busy");
  var pr = p.play();
  if (pr && typeof pr.catch === "function") {
    pr.catch(function () {
      toast("The in-app player refused the rendered clip; the measured numbers above still hold.", "err");
    });
  }
  p.scrollIntoView({ block: "nearest" });
}
