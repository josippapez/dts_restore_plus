/* DTS Enabler - status rendering: the home screen, receiver-independent cards, the report block.
 * Part of the frontend controller (see core.js); plain script, shares globals with its siblings. */

"use strict";

/* ---------------------------------------------------------------------- */
/* Status rendering                                                        */
/* ---------------------------------------------------------------------- */

var lastSupported = false;
var lastStatus = {};
var recheckTimer = null;

// Two-step "Turn on and try it" (force-enable) arming state. Reset on
// every status render (re-detect) and on focus leaving the button, so a
// remote misclick can never apply it.
var forcePending = false;

function forceButtonReset() {
  forcePending = false;
  var btn = $("btnForce");
  if (btn) { btn.textContent = "Turn on and try it"; }
}

function mechLabel(profile, mech, s) {
  if (profile === "webos25-armel-gst124") return "decoder-inject (patched dtsdec)";
  if (profile === "cx-armv7-gst114" || profile === "webos6-armel-gst116") return "demuxer-override (rebuilt LG libs)";
  if (profile === "webos22-o22-gst118") return s.c2Native ? "experimental demuxers for LG's own DTS decoder" : s.c2Own ? "experimental DTS decoder (stereo) and file readers" : "experimental legacy payload (C2/G2)";
  return mech || "none";
}

// LG's marketing year for a webOS version, as in "webOS 25".
function webosYear(v) { return { 7: 22, 8: 23, 9: 24, 10: 25, 11: 26 }[parseInt(v, 10)]; }

// The TV is busy with something that ends by itself: look again later.
function recheckIn(ms, quiet) {
  if (recheckTimer) return;
  recheckTimer = setTimeout(function () {
    recheckTimer = null;
    refreshStatus(quiet);
  }, ms);
}

function renderStatus(s) {
  s = s || {};
  var profile = s.profile || "unknown";
  var supported = !!s.supported;
  lastSupported = supported;
  lastStatus = s;

  setVal("stProfile", profile, supported ? "ok" : "warn");
  setVal("stMech", mechLabel(profile, s.mechanism, s), supported ? null : "warn");
  setVal("stModel", s.model || "unknown");
  setVal("stOta", s.otaId || "unknown");
  setVal("stFirmware", s.firmwareVersion || "unknown");
  setVal("stWebos", s.webosVersion || "unknown");
  setVal("stGst", s.gstVersion || "unknown");
  setVal("stAbi", s.floatAbi || "unknown");
  setVal("stDisable", s.disableMechanism || "unknown");

  var active = !!s.active;

  // The reused C2 payload supplies MP4 only; W25 has MP4 + TS/M2TS.
  if (profile === "webos25-armel-gst124") {
    var cont = !!s.containersActive;
    setVal("stContainers", cont ? "MP4 / TS / M2TS active" : "inactive", cont ? "ok" : "off");
    // HDR10 is what LG's own player does with profile 7, so it isn't a fault.
    setVal("stP7", s.p7DolbyVision && s.p7Kind !== "none" ? "Dolby Vision"
      : "HDR10, as LG plays it" + (s.p7Why ? ": " + s.p7Why : ""), s.p7DolbyVision ? "ok" : "");
  } else if (profile === "webos22-o22-gst118" || s.ownerMarker) {
    var c2cont = !!s.containersActive;
    // TS/M2TS is optional on C2: the demuxer only binds when it stages and its
    // dependencies resolve on this TV, so report what is actually mounted.
    var c2label = c2cont
      ? (s.tsBound ? "MP4 / TS / M2TS active" : "MP4 active (TS/M2TS unavailable)")
      : "MP4 only (inactive)";
    setVal("stContainers", c2label, c2cont ? "ok" : "off");
    setVal("stP7", "n/a");
  } else {
    setVal("stContainers", "n/a");
    setVal("stP7", "n/a");
  }

  if (!supported) {
    setVal("stVerified", "n/a", "warn");
  } else if (s.verified) {
    // Labels read "LG <family> <model> (...)"; year names are LG's marketing names.
    var fam = /^LG (\S+)/.exec(s.verifiedLabel || "");
    var v = s.webosVersion;
    var year = webosYear(v);
    var tag = [year && "webOS " + year, v && "v" + v, fam && fam[1]].filter(Boolean).join(" / ");
    setVal("stVerified", tag ? "yes (" + tag + ")" : "yes", "ok");
  } else {
    setVal("stVerified", "No, unverified on hardware", "warn");
  }

  // Verdict: drives the DTS patch wording and the report/opt-in block.
  // Falls back to the pre-verdict boolean so the UI still degrades sanely
  // if an older service build ever omits the field.
  var verdict = s.verdict || (supported ? "verified" : "unverified");

  if (s.cleaningUp) {
    setVal("stActive", "Checking again in a few seconds…", "warn");
    recheckIn(5000, true);
  } else if (verdict === "drift") {
    setVal("stActive", "Paused, the firmware changed", "warn");
  } else if (verdict === "gated") {
    // gstcool.conf mentions avdec_dca but the decoder is absent from the firmware on
    // every build checked, so this is not "switched off" and not fixable by a rank
    // change. Do not imply the user can turn it on.
    setVal("stActive", "Not available on this TV", "warn");
  } else if (verdict === "native") {
    // Good news, so it must not land in the "unsupported TV" bucket below: this TV
    // never lost DTS (2023/2024 sets). Shown as ok, because DTS genuinely works.
    setVal("stActive", "Not needed, DTS works natively", "ok");
  } else if (V.canTry(s)) {
    // Turn on and try it is offered below, so this is not a refusal.
    setVal("stActive", (active ? "On" : "Off") + ", untested TV", "warn");
  } else if (verdict === "unverified" || verdict === "refused" || !supported) {
    setVal("stActive", (active ? "On" : "Off") + ", this TV isn't supported", "warn");
  } else if (active) {
    setVal("stActive", verdict === "forced" ? "On, on an untested TV" : "On", verdict === "forced" ? "warn" : "ok");
  } else if (s.bootPending) {
    // The boot hook is installed but has not run yet this boot; "disabled"
    // would be false. Re-check until the hook lands (it runs within ~a minute
    // of power-on; opening the app early races it).
    setVal("stActive", "Turning on at boot…", "warn");
    recheckIn(15000);
  } else {
    setVal("stActive", "Off", "off");
  }

  // Gate the action buttons.
  $("btnEnable").disabled = !supported;
  $("btnDisable").disabled = !supported;
  $("btnUninstall").disabled = !supported && !s.mkvFixRequested;
  renderVerdict(s, verdict);
  renderHookStale(s);
  renderPayloadStale(s);

  // A/B is webOS 25 only. The C2 profile gets TS and M2TS below, when its TS demuxer is bound.
  var canTest = profile === "webos25-armel-gst124" || profile === "webos22-o22-gst118";
  var canW25Test = profile === "webos25-armel-gst124";
  // A C1 or CX plays the TrueHD sample once Decode TrueHD is registered, and no other.
  var thdSample = V.thdSampleOnly(s);
  renderHero(s, verdict, canTest);

  /* Hide whole cards a generation can never use, rather than showing them greyed.
   *
   * A C4 owner (native DTS, nothing to do) or a C3 owner (decoder present but
   * switched off, no mechanism shipped) has no use for loudness sliders or a
   * self-test, and a row of dead controls reads as "this app is broken" rather
   * than "this does not apply to you". The verdict text carries the explanation;
   * the cards just get out of the way.
   *
   * Gain/DRC is webOS-25-only by design, not by omission: it lives inside
   * decoders this project builds, so it only exists where LG's own decoder is
   * gone. On C3/C4-era sets LG's decoder handles loudness itself.
   * Do not widen this to "any supported profile": see docs/MULTI-MODEL.md section 2.6.
   * The home tiles follow the same rule. */
  $("cardGain").hidden = !canW25Test;
  $("tileVolume").hidden = !canW25Test;
  var testCard = $("cardTest");
  if (testCard) testCard.hidden = !(canTest || thdSample);
  $("btnTest").disabled = !canTest;
  $("btnPlayMp4").disabled = !canTest;
  // TS/M2TS is no longer webOS-25-only: the C2 profile gets them when its optional
  // TS demuxer actually bound (s.tsBound), so gate on that rather than the profile.
  var canTsTest = canW25Test || (canTest && !!s.tsBound);
  $("btnPlayTs").disabled = !canTsTest;
  $("btnPlayM2ts").disabled = !canTsTest;
  $("btnPlayTrueHd").disabled = !V.canPlayThd(s);
  // Where the TrueHD sample is all this TV can play, the rest is left out rather than greyed.
  ["tSelfTestText", "tSelfTestRow", "sampleMp4", "sampleTs", "sampleM2ts", "tRtruehd"].forEach(function (id) {
    $(id).hidden = !canTest;
  });

  // Showing DTS tracks in apps: webOS 25 only, and shown only there so the card
  // does not advertise a switch the C2/G2 path cannot honour.
  $("cardAppDts").hidden = !canW25Test;
  $("appDtsNote").hidden = !V.isWebos26(s);
  var appDts = V.appDtsView(s);
  setSwitch("appDts", s.appDtsActive === true, !canW25Test || appDts.disabled);
  setVal("sEdidType", s.edidType || "None");
  var appDtsText = s.appDtsActive && s.appDtsFactory ? "On" : s.appDtsActive
    ? (s.appDtsRequested ? "On" : "Still on. Press the switch to turn it off again")
    : (s.appDtsRequested ? "Not applied. Press the switch to turn it on again" : "Off");
  setSwitchState("sAppDts", appDtsText,
    s.appDtsActive && (s.appDtsRequested || s.appDtsFactory) ? "ok"
      : s.appDtsActive !== (s.appDtsRequested === true) ? "warn" : null, appDts.note);
  var last = s.appDtsLast;
  setVal("sAppDtsLast", last
    ? new Date(last.at * 1000).toLocaleString() + ": " + last.message
    : "None", last ? (last.result === "on" ? "ok" : last.result === "off" ? null : "warn") : null);
  // Full-frame Dolby Vision: the opt-in marker the webOS 25 HEVC parser reads per stream.
  var dvFull = V.dvL5FullView(s);
  $("cardDvFull").hidden = !dvFull.show;
  setSwitch("dvFull", dvFull.checked, !dvFull.show);
  setSwitchState("sDvFull", dvFull.text, dvFull.cls);
  // Dolby Vision MKVs as HDR10: the opt-in marker our MKV reader checks per stream (issue #104).
  var dvHdr10 = V.dvHdr10View(s);
  $("cardDvHdr10").hidden = !dvHdr10.show;
  setSwitch("dvHdr10", dvHdr10.checked, !dvHdr10.show);
  setSwitchState("sDvHdr10", dvHdr10.text, dvHdr10.cls);
  // Profile 7 where LG's RPU library isn't one we know.
  var p7Own = V.p7OwnView(s);
  $("cardP7Own").hidden = !p7Own.show;
  setSwitch("p7Own", p7Own.checked, !p7Own.show);
  setSwitchState("sP7Own", p7Own.text, p7Own.cls);
  // Full Dolby Vision: the second layer of profile 7 films.
  var dvFel = V.dvFelView(s);
  $("cardDvFel").hidden = !dvFel.show;
  setSwitch("dvFel", dvFel.checked, !dvFel.show || dvFel.disabled);
  if (dvFel.show) $("sDvFelDesc").textContent = dvFel.desc;
  setSwitchState("sDvFel", dvFel.text, dvFel.cls, dvFel.note);

  var hi10 = V.hi10View(s);
  $("cardHi10").hidden = !hi10.show;
  setSwitch("hi10", hi10.checked, !hi10.show || hi10.disabled);
  if (hi10.show) $("sHi10Desc").textContent = hi10.desc;
  setSwitchState("sHi10", hi10.text, hi10.cls, hi10.note);
  // A faster decryption library for LG's player on a C1 or CX (discussion 117).
  var https = V.httpsFastView(s);
  $("cardHttpsFast").hidden = !https.show;
  $("sHttpsFastDesc").textContent = https.desc;
  setSwitch("httpsFast", https.checked, !https.show || https.disabled);
  setSwitchState("sHttpsFast", https.text, https.cls, https.note);
  // LG's own MKV reader, patched: TVs that don't get the app's reader.
  var mkv = V.mkvFixView(s);
  $("cardMkvFix").hidden = !mkv.show;
  setSwitch("mkvFix", mkv.checked, !mkv.show || mkv.disabled);
  setSwitchState("sMkvFix", mkv.text, mkv.cls, mkv.note);
  $("btnMkvReport").hidden = !mkv.report;
  // Slow Wi-Fi: any TV on Wi-Fi.
  var wifi = V.wifiCheckView(s);
  $("cardWifiCheck").hidden = !wifi.show;
  setSwitch("wifiCheck", wifi.checked, !wifi.show);
  setSwitchState("sWifiCheck", wifi.text, wifi.cls);
  // TrueHD on LG's own route: the opt-in marker truehdmat reads when TrueHD starts (issue #101).
  var thdNative = V.truehdNativeView(s);
  $("cardThdNative").hidden = !thdNative.show;
  setSwitch("thdNative", thdNative.checked, !thdNative.show || thdNative.disabled);
  setSwitchState("sThdNative", thdNative.text, thdNative.cls, thdNative.note);
  // Dolby Atmos in TrueHD without passthrough: the opt-in marker adecswitch reads when TrueHD starts.
  var thdAtmos = V.truehdAtmosView(s);
  $("cardThdAtmos").hidden = !thdAtmos.show;
  setSwitch("thdAtmos", thdAtmos.checked, !thdAtmos.show || thdAtmos.disabled);
  if (thdAtmos.show) $("sThdAtmosDesc").textContent = thdAtmos.desc;
  setSwitchState("sThdAtmos", thdAtmos.text, thdAtmos.cls, thdAtmos.note);
  // DTS:X to an eARC receiver: any TV whose arccontroller reads an env file (issue #51).
  $("cardDtsx").hidden = !s.dtsxAvailable;
  setSwitch("dtsx", s.dtsxRequested === true, V.dtsxView(s).disabled);
  renderDtsxText(s);
  var mat = V.earcMatView(s);
  $("cardEarcMat").hidden = !mat.show;
  setSwitch("earcMat", mat.checked, mat.disabled);
  setSwitchState("sEarcMat", mat.text, mat.cls);
  renderTested(s);
  renderReceiver(s);
  renderHome(s);
  // A/B compare renders through the patched dtsdec, so it needs the same profile.
  var vol = V.volumeView(s);
  $("btnAb").disabled = vol.abDisabled;
  $("abNote").textContent = vol.abNote;
  $("abNote").hidden = !vol.abNote;
  $("gainNote").textContent = vol.note;
  $("gainNote").hidden = !vol.note;
  Array.prototype.slice.call(document.querySelectorAll("[data-gain], [data-preset], [data-center]"))
    .forEach(function (el) { el.disabled = vol.disabled; });
}

// A switch already shows on or off, so its line only appears when it says something more.
function setSwitchState(id, text, cls, reason) {
  var el = $(id);
  // A switch that can't be pressed says why, in place of its own state.
  el.textContent = reason || text;
  el.className = "sw__state" + (reason ? " sw__state--why val--warn" : cls ? " val--" + cls : "");
  el.hidden = !reason && /^(On|Off)$/.test(text);
}

function show(id, on) { $(id).hidden = !on; }

function renderDtsxText(s) {
  var t = V.dtsxText(s);
  setSwitchState("sDtsx", t[0], t[1]);
}

// On a switch, aria-checked is the state: there is no checkbox behind it.
function setSwitch(id, on, disabled) {
  var b = $(id);
  b.setAttribute("aria-checked", on ? "true" : "false");
  b.disabled = !!disabled;
}

function wireSwitch(id, fn) {
  $(id).addEventListener("click", function () {
    if (this.disabled) return;
    var on = this.getAttribute("aria-checked") !== "true";
    if (!on) { fn(false); return; }
    finishUpdate().then(function (ok) { if (ok) fn(true); });
  });
}

/* The home screen: one card for the state, tiles for the rest.
 * The state comes from V.hero; the buttons it offers are the ones the old This TV card had. */
var verdictOpen = false;   // the report text under "Send a report"

function renderHero(s, verdict, canTest) {
  var h = V.hero(s, finishing);
  var k = V.kind(s);
  var unsupported = h.state === "unsupported";
  $("hero").setAttribute("data-state", h.state);
  $("heroTitle").textContent = h.title;
  $("heroText").textContent = h.text;
  // "On", "Off" and the untested readings only repeat the title and text; the others (paused, turning on at boot) add to them.
  $("stActive").hidden = h.state === "try" || /^(On|Off)$|^On, on an untested TV$/.test($("stActive").textContent);
  // The check is the guided receiver test (webOS 25, C1), the self-test (webOS 25, C2) or the
  // TrueHD sample (CX).
  show("btnCheck", h.state === "on" && (canTest || k === "w25" || k === "c1" || V.thdSampleOnly(s)));
  show("btnEnable", h.state === "off" || h.state === "refresh");
  $("btnEnable").textContent = h.state === "refresh" ? "Apply" : "Turn on";
  show("btnDisable", h.state === "on" || (h.state === "refresh" && !!s.active));
  show("btnVerdict", unsupported);
  show("btnTellUs", h.state === "on" && verdict === "forced");
  show("verdictReason", unsupported);
  $("verdictBlock").hidden = !(unsupported && verdictOpen);
  $("btnVerdict").setAttribute("aria-expanded", unsupported && verdictOpen ? "true" : "false");
}

function renderHome(s) {
  // The model comes with a region suffix (OLED77C51LA.DEUQLJP): only the part before the dot names it.
  var model = s.model ? "LG " + String(s.model).split(".")[0] : "";
  var year = webosYear(s.webosVersion);
  $("hdrModel").textContent = [model, year ? "webOS " + year : ""].filter(Boolean).join(" \u00b7 ");
  var sound = V.soundSummary(s);
  show("tileSound", !!sound);
  $("tileSoundSum").textContent = sound;
  renderVolumeTile();
}

function renderVolumeTile() {
  $("tileVolumeSum").textContent = V.volumeSummary({ dts: gainVal.dts, truehd: gainVal.truehd });
}

/* Installed-boot-script staleness.
 *
 * The boot script on the TV is only rewritten by Enable (or the CLI installer),
 * so a TV enabled under an older app keeps that script -- and its verified-sets
 * table -- until Enable runs again. The service compares the installed stamp
 * against the one this build ships and reports hookStale. finishUpdate runs Enable
 * while DTS is on; where it doesn't, this note stays. Applies even on a verified
 * TV, which is why it lives outside the verdict block.
 */
function renderHookStale(s) {
  var note = $("hookStaleNote");
  if (!note) return;
  var stale = !!s.hookStale && !!s.supported;
  note.hidden = !stale;
  if (stale && s.hookGateVersion && s.appGateVersion) {
    note.setAttribute("data-versions", "installed " + s.hookGateVersion + ", app " + s.appGateVersion);
  }
}

/* "The staged decoders are older than the ones this app version ships."
 *
 * The sibling of renderHookStale, for the payload rather than the boot script.
 * An app update replaces the bundled .so but never re-runs Enable, so the TV
 * keeps decoding with whatever it was last enabled with -- and unlike the boot
 * script the binaries carry no version stamp, so the service compares md5s
 * instead. Only finishUpdate re-stages, and only while DTS is on, so a mechanism
 * the user chose to Disable stays off.
 *
 * The reason text is rendered from the service (it names the files that differ)
 * rather than hard-coded, so the note says which decoder is behind.
 */
function renderPayloadStale(s) {
  var note = $("payloadStaleNote");
  if (!note) return;
  var stale = !!s.payloadStale;
  note.hidden = !stale;
  if (!stale) return;
  var reason = $("payloadStaleReason");
  if (reason) reason.textContent = s.payloadStaleReason || "The staged decoders differ from the ones this app version ships.";
  if (s.payloadStaleFiles && s.payloadStaleFiles.length) {
    note.setAttribute("data-files", s.payloadStaleFiles.join(" "));
  }
}

/* Verdict report block + the "Turn on and try it" opt-in.
 *
 * Filled whenever the verdict isn't verified/forced (the home card shows it under "Send a report"): the human reason, the
 * six values a maintainer needs to add the set to the verified table
 * (PRODUCT_ID, WEBOS_RELEASE, GST_VERSION, and the three measured stock
 * plugin md5s), and the report-issue line. The force button only appears
 * when the service says this TV's dynamic dependencies actually resolve
 * (canForce) and the verdict is exactly "unverified" -- drift/refused never
 * get an opt-in.
 */
function hashOrNote(v) {
  return v ? v : "n/a (unmeasurable, our binds are already active)";
}

function renderVerdict(s, verdict) {
  var showBlock = verdict !== "verified" && verdict !== "forced";
  if (showBlock) {
    setVal("verdictReason", s.verdictReason ||
      "This TV does not match a supported profile, so Turn on is refused.");
    var measured = s.measured || {};
    $("verdictReport").textContent =
      "PRODUCT_ID=" + (s.model || "unknown") + "\n" +
      "HARDWARE_ID=" + (s.otaId || "unknown") + "\n" +
      "FIRMWARE=" + (s.firmwareVersion || "unknown") + "\n" +
      "WEBOS_RELEASE=" + (s.webosVersion || "unknown") + "\n" +
      "GST_VERSION=" + (s.gstVersion || "unknown") + "\n" +
      "libgstlibav.so=" + hashOrNote(measured.libgstlibav) + "\n" +
      "libgstisomp4.so=" + hashOrNote(measured.libgstisomp4) + "\n" +
      (measured.libgstmatroska ? "libgstmatroska.so=" + hashOrNote(measured.libgstmatroska)
                               : "libgstmpegtsdemux.so=" + hashOrNote(measured.libgstmpegtsdemux));
  }

  // The opt-in only ever applies to "unverified" (never drift/refused), and
  // only when the service confirms our dynamic deps resolve on this TV.
  var canForceNow = V.canTry(s);
  var btn = $("btnForce");
  btn.hidden = !canForceNow;
  btn.disabled = !canForceNow;
  $("forceWarning").hidden = !canForceNow;
  // Any re-detect (this function runs on every status render) drops the arm.
  forceButtonReset();
  return showBlock;
}

/* Map a self-test verdict to a status cell. */
function renderTestResults(res) {
  var r = (res && res.results) || {};
  [["mp4", "tRmp4"], ["ts", "tRts"], ["m2ts", "tRm2ts"], ["truehd", "tRtruehd"]].forEach(function (pair) {
    var v = r[pair[0]] || {};
    var verdict = v.verdict || "—";
    var cls = verdict === "PASS" ? "ok" : (verdict === "FAIL" ? "warn" : null);
    // A native C2 install only checks that the demuxer hands out DTS.
    var label = verdict === "PASS" ? (v.demuxOnly ? "PASS (DTS demuxed)" : "PASS (decoded)")
              : verdict === "FAIL" ? (v.demuxOnly ? "FAIL (no DTS stream)" : "FAIL (no audio)")
              : verdict === "MISSING" ? "Not downloaded yet" : "Not run yet";
    setVal(pair[1], label, cls);
  });
}
