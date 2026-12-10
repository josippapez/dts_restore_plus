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
(function () {
  "use strict";

  var SERVICE = "luna://io.github.josippapez.dtsenabler.service";
  // js/view.js: what the receiver card, the test and the report show for a status.
  var V = window.DtsView;

  /* ---------------------------------------------------------------------- */
  /* Service bridge                                                          */
  /* ---------------------------------------------------------------------- */

  function callService(method, params) {
    params = params || {};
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
    if (/Message not processed|Denied method call/.test(text)) $("permBlock").hidden = false;
    return text;
  }

  /* ---------------------------------------------------------------------- */
  /* Status rendering                                                        */
  /* ---------------------------------------------------------------------- */

  var lastSupported = false;
  var lastStatus = {};
  var bootPendingTimer = null;

  // Two-step "Try anyway (experimental)" force-enable arming state. Reset on
  // every status render (re-detect) and on focus leaving the button, so a
  // remote misclick can never apply it.
  var forcePending = false;

  function forceButtonReset() {
    forcePending = false;
    var btn = $("btnForce");
    if (btn) { btn.textContent = "Try anyway (experimental)"; }
  }

  function mechLabel(profile, mech, c2Native) {
    if (profile === "webos25-armel-gst124") return "decoder-inject (patched dtsdec)";
    if (profile === "cx-armv7-gst114" || profile === "webos6-armel-gst116") return "demuxer-override (rebuilt LG libs)";
    if (profile === "webos22-o22-gst118") return c2Native ? "experimental demuxers for LG's own DTS decoder" : "experimental legacy payload (C2/G2)";
    return mech || "none";
  }

  function renderStatus(s) {
    s = s || {};
    var profile = s.profile || "unknown";
    var supported = !!s.supported;
    lastSupported = supported;
    lastStatus = s;

    setVal("stProfile", profile, supported ? "ok" : "warn");
    setVal("stMech", mechLabel(profile, s.mechanism, s.c2Native), supported ? null : "warn");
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
    } else if (profile === "webos22-o22-gst118" || s.ownerMarker) {
      var c2cont = !!s.containersActive;
      // TS/M2TS is optional on C2: the demuxer only binds when it stages and its
      // dependencies resolve on this TV, so report what is actually mounted.
      var c2label = c2cont
        ? (s.tsBound ? "MP4 / TS / M2TS active" : "MP4 active (TS/M2TS unavailable)")
        : "MP4 only (inactive)";
      setVal("stContainers", c2label, c2cont ? "ok" : "off");
    } else {
      setVal("stContainers", "n/a");
    }

    if (!supported) {
      setVal("stVerified", "n/a", "warn");
    } else if (s.verified) {
      // Labels read "LG <family> <model> (...)"; year names are LG's marketing names.
      var fam = /^LG (\S+)/.exec(s.verifiedLabel || "");
      var v = s.webosVersion;
      var year = { 7: 22, 8: 23, 9: 24, 10: 25 }[parseInt(v, 10)];
      var tag = [year && "webOS " + year, v && "v" + v, fam && fam[1]].filter(Boolean).join(" / ");
      setVal("stVerified", tag ? "yes (" + tag + ")" : "yes", "ok");
    } else {
      setVal("stVerified", "NO - unverified on hardware", "warn");
    }

    // Verdict: drives the DTS patch wording and the report/opt-in block.
    // Falls back to the pre-verdict boolean so the UI still degrades sanely
    // if an older service build ever omits the field.
    var verdict = s.verdict || (supported ? "verified" : "unverified");

    if (verdict === "drift") {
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
    } else if (verdict === "unverified" && s.canForce) {
      // Try anyway is offered below, so this is not a refusal.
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
      if (!bootPendingTimer) {
        bootPendingTimer = setTimeout(function () {
          bootPendingTimer = null;
          refreshStatus();
        }, 15000);
      }
    } else {
      setVal("stActive", "Off", "off");
    }

    // Gate the action buttons.
    $("btnEnable").disabled = !supported;
    $("btnDisable").disabled = !supported;
    $("btnUninstall").disabled = !supported;
    renderVerdict(s, verdict);
    renderHookStale(s);
    renderPayloadStale(s);

    // C2/G2 has MP4 self-test/play only. W25 additionally has TS/M2TS and A/B.
    var canTest = profile === "webos25-armel-gst124" || profile === "webos22-o22-gst118";
    var canW25Test = profile === "webos25-armel-gst124";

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
     * gone. On C3/C4-era sets LG's decoder handles loudness itself. Do not widen
     * this to "any supported profile" -- see docs/MULTI-MODEL.md section 2.6.
     * Actions stays visible throughout, because Refresh / re-detect is useful on
     * every TV even when Enable is not. */
    var gainCard = $("cardGain");
    if (gainCard) gainCard.hidden = !canW25Test;
    var testCard = $("cardTest");
    if (testCard) testCard.hidden = !canTest;
    $("btnTest").disabled = !canTest;
    $("btnPlayMp4").disabled = !canTest;
    // TS/M2TS is no longer webOS-25-only: the C2 profile gets them when its optional
    // TS demuxer actually bound (s.tsBound), so gate on that rather than the profile.
    var canTsTest = canW25Test || (canTest && !!s.tsBound);
    $("btnPlayTs").disabled = !canTsTest;
    $("btnPlayM2ts").disabled = !canTsTest;
    // TrueHD is webOS-25 only: the C2/G2 payload ships no TrueHD decoder at all.
    $("btnPlayTrueHd").disabled = !canW25Test;

    // Showing DTS tracks in apps: webOS 25 only, and shown only there so the card
    // does not advertise a switch the C2/G2 path cannot honour.
    var appDtsCard = $("cardAppDts");
    if (appDtsCard) appDtsCard.hidden = !canW25Test;
    $("btnAppDtsOn").disabled = $("btnAppDtsOff").disabled = !canW25Test;
    $("btnAppDtsOn").hidden = s.appDtsActive === true;
    $("btnAppDtsOff").hidden = s.appDtsActive !== true;
    setVal("sEdidType", s.edidType || "—");
    var appDtsText = s.appDtsActive
      ? (s.appDtsRequested ? "On" : "Still on. Press Turn off again")
      : (s.appDtsRequested ? "Not applied. Press Turn on again" : "Off");
    setVal("sAppDts", appDtsText,
      s.appDtsActive && s.appDtsRequested ? "ok"
        : s.appDtsActive !== (s.appDtsRequested === true) ? "warn" : null);
    var last = s.appDtsLast;
    setVal("sAppDtsLast", last
      ? new Date(last.at * 1000).toLocaleString() + ": " + last.message
      : "—", last ? (last.result === "on" ? "ok" : "warn") : null);
    // DTS:X to an eARC receiver: any TV whose arccontroller reads an env file (issue #51).
    $("cardDtsx").hidden = !s.dtsxAvailable;
    $("btnDtsxOn").disabled = $("btnDtsxOff").disabled = !s.dtsxAvailable;
    $("btnDtsxOn").hidden = s.dtsxRequested === true;
    $("btnDtsxOff").hidden = s.dtsxRequested !== true;
    var dtsx = V.dtsxText(s);
    setVal("sDtsx", dtsx[0], dtsx[1]);
    renderTested(s);
    renderReceiver(s);
    // A/B compare renders through the patched dtsdec, so it needs the same profile.
    $("btnAb").disabled = !canW25Test;
    Array.prototype.slice.call(document.querySelectorAll("[data-gain], [data-preset], [data-center]"))
      .forEach(function (el) { el.disabled = !canW25Test; });
    $("btnSaveGain").disabled = !canW25Test;
  }

  /* Installed-boot-script staleness.
   *
   * The boot script on the TV is only rewritten by Enable (or the CLI installer),
   * so a TV enabled under an older app keeps that script -- and its verified-sets
   * table -- until Enable is pressed again. The service compares the installed
   * stamp against the one this build ships and reports hookStale; we surface it as
   * a note rather than silently rewriting a privileged script on detect. Applies
   * even on a verified TV, which is why it lives outside the verdict block.
   */
  function renderHookStale(s) {
    var note = $("hookStaleNote");
    if (!note) return;
    var stale = !!s.hookStale;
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
   * instead. Same policy: surface it, never silently re-stage on detect, since
   * that would re-apply a mechanism the user may have chosen to Disable.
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

  /* Verdict report block + "Try anyway (experimental)" opt-in.
   *
   * Shown whenever the verdict isn't verified/forced: the human reason, the
   * six values a maintainer needs to add the set to the verified table
   * (PRODUCT_ID, WEBOS_RELEASE, GST_VERSION, and the three measured stock
   * plugin md5s), and the report-issue line. The force button only appears
   * when the service says this TV's dynamic dependencies actually resolve
   * (canForce) and the verdict is exactly "unverified" -- drift/refused never
   * get an opt-in.
   */
  function hashOrNote(v) {
    return v ? v : "n/a (unmeasurable — our binds are already active)";
  }

  function renderVerdict(s, verdict) {
    var showBlock = verdict !== "verified" && verdict !== "forced";
    $("verdictBlock").hidden = !showBlock;

    if (showBlock) {
      setVal("verdictReason", s.verdictReason ||
        "This TV does not match a supported profile, so Enable is refused.");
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
    var canForceNow = verdict === "unverified" && !!s.canForce;
    var btn = $("btnForce");
    btn.hidden = !canForceNow;
    btn.disabled = !canForceNow;
    $("forceWarning").hidden = !canForceNow;
    // Any re-detect (this function runs on every status render) drops the arm.
    forceButtonReset();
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
                : verdict === "MISSING" ? "sample missing" : "Not run yet";
      setVal(pair[1], label, cls);
    });
  }

  /* ---------------------------------------------------------------------- */
  /* Actions                                                                 */
  /* ---------------------------------------------------------------------- */

  // The live status takes seconds, so launch shows the last one this TV reported.
  // Presses wait for the live one: steps picked from an old status could be wrong.
  var STATUS_KEY = "dtsenabler.lastStatus";
  var statusLive = false;

  function cachedStatus() {
    try {
      var raw = window.localStorage && window.localStorage.getItem(STATUS_KEY);
      return raw ? JSON.parse(raw) : null;
    } catch (e) { return null; }
  }

  function holdUntilLive(e) {
    if (statusLive) return;
    var el = e.target && e.target.closest ? e.target.closest("[data-nav]") : null;
    if (!el) return;
    e.preventDefault();
    e.stopPropagation();
    toast("Checking this TV, one moment…", "busy");
  }

  // quiet keeps the toast of the change that asked for this refresh on screen.
  function refreshStatus(quiet) {
    if (!quiet) toast("Detecting target…", "busy");
    return callService("status", {}).then(function (res) {
      statusLive = true;
      try { window.localStorage.setItem(STATUS_KEY, JSON.stringify(res)); } catch (e) {}
      renderStatus(res);
      if (!quiet) toast("Detected: " + (res.profile || "unknown"), res.supported ? "ok" : "err");
      return res;   // callers poll on this (see doAppDts)
    }).catch(function (err) {
      statusLive = true;
      toast("Status failed: " + errText(err), "err");
      setVal("stActive", "Couldn't check", "warn");
    });
  }

  /* Update banner. checkUpdate runs once after the first status load and fails quietly
   * (offline, no release yet): the banner just stays hidden. Update now sends back exactly
   * what checkUpdate answered, which is all the service accepts. The app is killed when
   * the package is replaced, so the progress line only lives until then. */
  var offeredUpdate = null;
  var updatePoll = null;

  function checkUpdate() {
    return callService("checkUpdate", {}).then(function (res) {
      if (!res || !res.newer || !res.ipkUrl || !res.ipkHash) return;
      offeredUpdate = res;
      $("updateLatest").textContent = res.latest;
      $("updateCurrent").textContent = res.current;
      $("updateBanner").hidden = false;
    }).catch(function () {});
  }

  function pollUpdate() {
    callService("updateStatus", {}).then(function (st) {
      if (st.failed) {
        stopUpdatePoll();
        $("updateProgress").textContent = "The update failed: " + (st.errorText || "unknown error");
        $("btnUpdate").disabled = false;
        return;
      }
      var pct = typeof st.progress === "number" ? " " + Math.round(st.progress) + "%" : "";
      $("updateProgress").textContent = (st.statusText || "Updating…") + pct;
      if (st.finished) stopUpdatePoll();
    }).catch(function () {});
  }

  function stopUpdatePoll() {
    if (updatePoll) { clearInterval(updatePoll); updatePoll = null; }
  }

  function doUpdate() {
    if (!offeredUpdate) return;
    $("btnUpdate").disabled = true;
    $("updateProgress").hidden = false;
    $("updateProgress").textContent = "Starting the update…";
    callService("installUpdate", { ipkUrl: offeredUpdate.ipkUrl, ipkHash: offeredUpdate.ipkHash }).then(function () {
      updatePoll = setInterval(pollUpdate, 2000);
    }).catch(function (err) {
      $("updateProgress").textContent = "The update could not start: " + errText(err);
      $("btnUpdate").disabled = false;
    });
  }

  function doEnable() {
    if (!lastSupported) { toast("Enable refused: unsupported profile", "err"); return; }
    toast("Enabling DTS…", "busy");
    callService("enable", {}).then(function (r) {
      toast("DTS enabled (" + (r.profile || "?") + ")", "ok");
      return refreshStatus();
    }).catch(function (e) { toast("Enable failed: " + errText(e), "err"); });
  }

  // Two-step "Try anyway (experimental)" force-enable: a remote misclick must
  // not apply it. First press only arms the button (label changes); the
  // second press actually calls enable with {force:true}. Arming is reset by
  // renderVerdict() on any re-detect, and by a blur listener below on focus
  // moving elsewhere (navigation away without a re-detect).
  function doForceEnable() {
    if (!forcePending) {
      forcePending = true;
      $("btnForce").textContent = "Press again to apply on an unverified TV";
      return;
    }
    forcePending = false;
    $("btnForce").textContent = "Try anyway (experimental)";
    toast("Force-enabling on an unverified TV…", "busy");
    callService("enable", { force: true }).then(function (r) {
      toast("DTS force-enabled (unverified TV) — " + (r.profile || "?"), "ok");
      return refreshStatus();
    }).catch(function (e) { toast("Force-enable failed: " + errText(e), "err"); });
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
      toast((r.uninstallDeferred ? deferredText : okText) + " — " + r.warning, "err");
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
        "Uninstall deferred — files kept on purpose; reboot and try again");
      return refreshStatus(true);
    }).catch(function (e) { toast("Uninstall failed: " + errText(e), "err"); });
  }

  function doAppDts(on) {
    toast(on ? "Turning on…" : "Turning off…", "busy");
    callService("setAppDts", { enabled: on }).then(function (res) {
      toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
      return refreshStatus();
    }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
  }

  function doDtsx(on) {
    toast(on ? "Turning on…" : "Turning off…", "busy");
    callService("setDtsx", { enabled: on }).then(function (res) {
      toast(res.summary || (on ? "Saved" : "Turned off"), res.returnValue ? "ok" : "err");
      return refreshStatus();
    }).catch(function (e) { toast("Could not change it: " + errText(e), "err"); });
  }

  /* ---------------------------------------------------------------------- */
  /* Tested on this model + Sound to your receiver                          */
  /* ---------------------------------------------------------------------- */

  function el(tag, cls, text) {
    var e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  }

  // rows: [label, value, cls] from js/view.js.
  function renderRows(id, rows) {
    var dl = $(id);
    dl.textContent = "";
    rows.forEach(function (r) {
      dl.appendChild(el("dt", "", r[0]));
      dl.appendChild(el("dd", r[2] ? "val--" + r[2] : "", r[1]));
    });
  }

  function renderTested(s) {
    var rows = V.testedRows(s);
    var list = $("testedList");
    $("testedBlock").hidden = !rows.length;
    list.textContent = "";
    rows.forEach(function (r) {
      var li = el("li");
      var icon = el("span", "icon icon--" + r.state);
      icon.setAttribute("aria-hidden", "true");
      var text = el("span");
      text.appendChild(el("span", "tested__title", r.title));
      text.appendChild(el("span", "tested__note" + (r.state === "warn" ? " tested__note--warn" : ""), r.note));
      li.appendChild(icon);
      li.appendChild(text);
      list.appendChild(li);
    });
  }

  // A choice that loads a kernel module needs a second press; a misclick must not load it.
  var armedChoice = "";
  var kmodTryPending = false;
  var receiverBusy = false;

  function renderReceiver(s) {
    var r = V.receiver(s);
    $("cardReceiver").hidden = !r.show;
    $("toprow").className = r.show ? "toprow" : "toprow toprow--solo";
    armedChoice = "";
    kmodTryPending = false;
    if (!r.show) return;
    $("rxIntro").textContent = r.intro;
    r.tiles.forEach(function (t) {
      var b = $("rxTile-" + t.id);
      b.disabled = t.disabled || receiverBusy;
      b.setAttribute("aria-checked", t.id === r.choice ? "true" : "false");
      $("rxTitle-" + t.id).textContent = t.title;
      $("rxDesc-" + t.id).textContent = t.desc;
      var note = $("rxNote-" + t.id);
      note.textContent = t.note;
      note.hidden = !t.note;
      note.className = "tile__note" + (t.noteKind === "warn" ? " tile__note--warn" : "");
    });
    var now = $("rxNow");
    now.textContent = "Right now: " + r.now.text;
    now.className = "rx-now" + (r.now.cls ? " val--" + r.now.cls : "");
    $("rxChecks").hidden = !r.checks.length;
    r.checks.forEach(function (c, i) {
      $("rxCheckIcon" + (i + 1)).className = "icon icon--" + (c.ok === true ? "ok" : c.ok === false ? "warn" : "unknown");
      $("rxCheckLabel" + (i + 1)).textContent = c.label;
      $("rxCheckValue" + (i + 1)).textContent = c.value;
    });
    $("rxHowTo").textContent = r.howTo;
    $("rxHowTo").hidden = !r.howTo;
    $("rxMultichRow").hidden = !r.multich.show;
    if (r.multich.show) {
      $("multich").checked = r.multich.checked;
      $("multich").disabled = receiverBusy;
      setVal("sMultich", r.multich.text, r.multich.cls);
    }
    $("rxPlaysDtshdRow").hidden = !r.rxPlaysDtshd.show;
    if (r.rxPlaysDtshd.show) {
      $("rxPlaysDtshd").checked = r.rxPlaysDtshd.checked;
      $("rxPlaysDtshd").disabled = receiverBusy;
      setVal("sRxPlaysDtshd", r.rxPlaysDtshd.text, r.rxPlaysDtshd.cls);
    }
    $("rxHbrRow").hidden = !r.hbr.show;
    if (r.hbr.show) {
      $("hbr").checked = r.hbr.checked;
      $("hbr").disabled = receiverBusy;
      setVal("sHbr", r.hbr.text, r.hbr.cls);
    }
    $("rxTrueHdRow").hidden = !r.c1TrueHd.show;
    if (r.c1TrueHd.show) {
      $("c1TrueHd").checked = r.c1TrueHd.checked;
      $("c1TrueHd").disabled = receiverBusy;
      setVal("sC1TrueHd", r.c1TrueHd.text, r.c1TrueHd.cls);
    }
    $("rxNotes").textContent = r.notes.join(" ");
    $("rxNotes").hidden = !r.notes.length;
    $("btnKmodTry").hidden = !r.kmodTry;
    $("btnKmodTry").textContent = "Try DTS-HD anyway";
    $("btnRouteLog").hidden = !r.routeLog;
    renderRows("rxDetails", r.details);
  }

  // Calls run in order; the first refusal stops the rest and its reason is shown.
  function runPlan(steps, busyText) {
    receiverBusy = true;
    renderReceiver(lastStatus);
    toast(busyText, "busy");
    var p = Promise.resolve(null);
    steps.forEach(function (st) {
      p = p.then(function () { return callService(st.method, st.params); });
    });
    return p.then(function (res) {
      toast((res && res.summary) || "Done", "ok");
    }, function (e) {
      toast("Could not change it: " + errText(e), "err");
    }).then(function () {
      receiverBusy = false;
      return refreshStatus(true);
    });
  }

  function pickChoice(to) {
    if (receiverBusy) return;
    var plan = V.planChoice(lastStatus, to);
    if (!plan.steps.length) return;
    if (plan.arm && armedChoice !== to) {
      armedChoice = to;
      var note = $("rxNote-" + to);
      note.textContent = plan.arm;
      note.hidden = false;
      note.className = "tile__note tile__note--arm";
      return;
    }
    armedChoice = "";
    runPlan(plan.steps, to === "off" ? "Turning it off…" : "Switching to " + $("rxTitle-" + to).textContent + "…");
  }

  function doKmodTry() {
    var plan = V.planKmodTry();
    if (!kmodTryPending) {
      kmodTryPending = true;
      $("btnKmodTry").textContent = plan.arm;
      return;
    }
    kmodTryPending = false;
    runPlan(plan.steps, "Loading the DTS-HD kernel module…");
  }

  /* ---------------------------------------------------------------------- */
  /* Test and report screens                                                */
  /* ---------------------------------------------------------------------- */

  var screen = "";            // "", "test" or "report"
  var screenOpener = null;    // focus goes back here
  var testRun = null;         // {step, codec, display, skip}
  var lastAnswers = {};       // the last finished test of each codec, for the report
  var jumpTimer = null;

  function showScreen(name) {
    if (name && !screen) screenOpener = document.querySelector("[data-nav].is-focused");
    screen = name;
    $("home").hidden = !!name;
    $("screenTest").hidden = name !== "test";
    $("screenReport").hidden = name !== "report";
    if (name !== "test") stopTestVideo();
    if (!name) setFocus(screenOpener || $("btnRefresh"));
  }

  function titleIn(list, id) {
    for (var i = 0; i < list.length; i++) if (list[i].id === id) return list[i].title;
    return "";
  }

  function stopTestVideo() {
    if (jumpTimer) { clearTimeout(jumpTimer); jumpTimer = null; }
    var v = $("tVideo");
    v.pause();
    v.removeAttribute("src");
    v.load();
  }

  function openTest() {
    testRun = { step: 1, codec: "", display: "", skip: "" };
    $("tTesting").textContent = "Testing: " + V.choiceLabel(lastStatus, V.choiceOf(lastStatus));
    var both = V.codecsFor(lastStatus).length > 1;
    $("btnTPlayThd").hidden = !both;
    $("tPlayText").textContent = (both ? "A 4-second DTS-HD 5.1 or Dolby TrueHD 5.1 clip that repeats. Test one, then the other."
      : "A 4-second DTS-HD 5.1 clip that repeats.") + " Turn the receiver on first, and keep the volume low.";
    showScreen("test");
    renderTest();
    setFocus($("btnTPlay"));
  }

  function renderTest() {
    var step = testRun.step;
    for (var i = 1; i <= 4; i++) {
      $("tStep" + i).hidden = i !== step;
      $("tStepItem" + i).className = i < step ? "is-done" : i === step ? "is-current" : "";
    }
    $("tVideo").hidden = step === 4;
    $("tAnsDisplay").textContent = titleIn(V.DISPLAY, testRun.display) || "Not answered yet";
    $("tAnsSkip").textContent = titleIn(V.SKIP, testRun.skip) || (step === 4 ? "Not tested" : "Not answered yet");
    if (step === 4) {
      var r = V.testVerdict(lastStatus, testRun.display, testRun.skip, testRun.codec);
      $("tResultTitle").textContent = r.title;
      $("tResultTitle").className = "question " + (r.ok ? "val--ok" : "val--warn");
      $("tResultText").textContent = r.text;
      $("btnTReport").className = "btn focusable" + (r.ok ? "" : " btn--primary");
      $("btnTHome").className = "btn focusable" + (r.ok ? " btn--primary" : "");
      setFocus(r.ok ? $("btnTHome") : $("btnTReport"));
    }
  }

  // codec: "dts" or "truehd". The answers list only what that clip can show.
  function testPlay(codec) {
    testRun.codec = codec;
    V.DISPLAY.forEach(function (d) {
      $("tDisp-" + d.id).hidden = codec === "truehd" ? d.id === "dtshd" || d.id === "dts" : d.id === "truehd";
    });
    var v = $("tVideo");
    v.src = codec === "truehd" ? TEST_FILES.truehd : TEST_FILES.mp4;
    var p = v.play();
    if (p && typeof p.catch === "function") {
      p.catch(function () {
        toast("The in-app player couldn't play the sample. Try a file from USB in the Media Player.", "err");
      });
    }
    testRun.step = 2;
    renderTest();
    setFocus($(codec === "truehd" ? "tDisp-truehd" : "tDisp-dtshd"));
  }

  function finishTest() {
    testRun.step = 4;
    lastAnswers[testRun.codec] = { display: testRun.display, skip: testRun.skip, at: new Date().toLocaleString(),
      ok: V.testVerdict(lastStatus, testRun.display, testRun.skip, testRun.codec).ok };
    stopTestVideo();
    renderTest();
  }

  function testAnswerDisplay(id) {
    testRun.display = id;
    // Skipping says nothing when there is no sound to lose, and noise should stop at once.
    if (id === "silent" || id === "noise") { finishTest(); return; }
    testRun.step = 3;
    renderTest();
    var n = 0;
    $("tSkipAnswers").hidden = true;
    $("tJump").textContent = "Listen. The video jumps back to the start 3 times.";
    setFocus($("btnTestBack"));
    function jump() {
      n++;
      if (n > 3) {
        jumpTimer = null;
        $("tJump").textContent = "That was the last jump.";
        $("tSkipAnswers").hidden = false;
        setFocus(document.querySelector("[data-skip]"));
        return;
      }
      $("tVideo").currentTime = 0;
      $("tJump").textContent = "Jump " + n + " of 3";
      jumpTimer = setTimeout(jump, 3000);
    }
    jumpTimer = setTimeout(jump, 1500);
  }

  function testAnswerSkip(id) {
    testRun.skip = id;
    finishTest();
  }

  var lastReport = null;      // the rows on the Report screen, for the top of the full report
  function renderReport(kernel, appVersion, log) {
    var rep = lastReport = V.reportRows(lastStatus, { kernel: kernel, appVersion: appVersion, log: log, tests: lastAnswers });
    renderRows("repTv", rep.tv);
    renderRows("repWhat", rep.what);
    $("repLog").textContent = rep.log;
  }

  function openReport() {
    showScreen("report");
    renderReport("", "", "Reading…");
    $("repQr").hidden = true;
    $("repUrl").hidden = true;
    $("btnRepShare").textContent = "Make the full report";
    setFocus($("btnRepShare"));
    callService("report", { profile: lastStatus.profile }).then(function (r) {
      renderReport(r.kernel, r.appVersion, r.log);
    }, function (e) {
      renderReport("", "", "Could not read the log: " + errText(e));
    });
  }

  // The TV runs the report script and serves the result on the local network; the phone fetches it.
  function doShare() {
    toast("Making the full report. This takes a few seconds…", "busy");
    callService("shareReport", { header: V.reportText(lastReport) }).then(function (r) {
      var qr = qrcode(0, "M");
      qr.addData(r.url);
      qr.make();
      $("repQr").src = qr.createDataURL(8, 16);
      $("repQr").hidden = false;
      $("repUrl").textContent = r.url;
      $("repUrl").hidden = false;
      $("repShareText").textContent = "Scan it with your phone on the same Wi-Fi as the TV. The link works for " +
        r.minutes + " minutes.";
      $("btnRepShare").textContent = "Make it again";
      toast("The full report is ready", "ok");
    }, function (e) {
      toast("Couldn't make the full report: " + errText(e), "err");
    });
  }

  function doTest() {
    toast("Running self-test (decoding samples)…", "busy");
    ["tRmp4", "tRts", "tRm2ts", "tRtruehd"].forEach(function (id) { setVal(id, "testing…"); });
    callService("test", {}).then(function (res) {
      renderTestResults(res);
      toast(res.summary || "Self-test done", res.pass ? "ok" : "err");
    }).catch(function (e) {
      ["tRmp4", "tRts", "tRm2ts", "tRtruehd"].forEach(function (id) { setVal(id, "Not run yet"); });
      toast("Self-test failed: " + errText(e), "err");
    });
  }

  // Play a bundled sample in-app (relative path resolves under the app root).
  var TEST_FILES = {
    mp4:  "payload/testfiles/DTS-in-mp4.mp4",
    ts:   "payload/testfiles/DTS-HD-MA-5.1.ts",
    m2ts: "payload/testfiles/DTS-HD-MA-5.1.m2ts",
    truehd: "payload/testfiles/TrueHD-5.1.mkv"
  };
  function doPlay(key) {
    var v = $("testVideo");
    var src = TEST_FILES[key];
    if (!src) return;
    v.hidden = false;
    v.src = src;
    v.setAttribute("data-nav", "");   // make it focusable/scrollable
    toast("Playing " + key + " sample… (listen for audio)", "busy");
    var p = v.play();
    if (p && typeof p.catch === "function") {
      p.catch(function () {
        toast("In-app player couldn't play the " + key + " sample; try it from USB in Media Player.", "err");
      });
    }
    v.scrollIntoView({ block: "nearest" });
  }

  /* ---------------------------------------------------------------------- */
  /* Per-codec make-up gain                                                  */
  /* ---------------------------------------------------------------------- */

  // Stepper state. The service clamps authoritatively; these bounds just keep
  // the on-screen value sane while stepping. Mirrors the config contract.
  var GAIN_MIN = -20, GAIN_MAX = 20, GAIN_STEP_DECIMALS = 1;
  var gainVal   = { dts: 0, truehd: 0 };   // what's on screen
  var gainSaved = { dts: 0, truehd: 0 };   // what's on disk (for the dirty marker)

  var GAIN_EL = { dts: "gainDts", truehd: "gainTruehd" };

  function renderGain(which) {
    var el = $(GAIN_EL[which]);
    if (!el) return;
    var v = gainVal[which];
    el.textContent = (v > 0 ? "+" : "") + v.toFixed(GAIN_STEP_DECIMALS) + " dB";
    // Highlight while the on-screen value differs from what's saved on disk.
    if (v === gainSaved[which]) el.classList.remove("is-dirty");
    else el.classList.add("is-dirty");
  }

  function stepGain(which, delta) {
    var v = gainVal[which] + delta;
    if (v < GAIN_MIN) v = GAIN_MIN;
    if (v > GAIN_MAX) v = GAIN_MAX;
    // Avoid float drift accumulating over many 0.5 steps.
    gainVal[which] = Math.round(v * 10) / 10;
    renderGain(which);
  }

  /* ---------------------------------------------------------------------- */
  /* Per-codec DRC preset (Off/Light/Medium/Night)                          */
  /* ---------------------------------------------------------------------- */

  // Mirrors the EPIC "Preset mapping" table; the service does the actual
  // drc/drc_boost/drc_cut mapping and clamping, this is display-only.
  var PRESET_ORDER = ["off", "light", "medium", "night"];
  var PRESET_LABEL = { off: "Off", light: "Light", medium: "Medium", night: "Night" };
  var presetVal   = { dts: "off", truehd: "off" };  // what's on screen
  var presetSaved = { dts: "off", truehd: "off" };  // what's on disk

  var PRESET_EL = { dts: "presetDts", truehd: "presetTruehd" };

  function renderPreset(which) {
    var el = $(PRESET_EL[which]);
    if (!el) return;
    var v = presetVal[which];
    el.textContent = PRESET_LABEL[v] || "Off";
    if (v === presetSaved[which]) el.classList.remove("is-dirty");
    else el.classList.add("is-dirty");
  }

  function stepPreset(which, dir) {
    var idx = PRESET_ORDER.indexOf(presetVal[which]);
    if (idx < 0) idx = 0;
    idx = (idx + dir + PRESET_ORDER.length) % PRESET_ORDER.length;
    presetVal[which] = PRESET_ORDER[idx];
    renderPreset(which);
  }

  /* ---------------------------------------------------------------------- */
  /* Per-codec dialogue (center-channel) boost                              */
  /* ---------------------------------------------------------------------- */

  var CENTER_MIN = -10, CENTER_MAX = 10, CENTER_STEP_DECIMALS = 1;
  var centerVal   = { dts: 0, truehd: 0 };   // what's on screen
  var centerSaved = { dts: 0, truehd: 0 };   // what's on disk

  var CENTER_EL = { dts: "centerDts", truehd: "centerTruehd" };

  function renderCenter(which) {
    var el = $(CENTER_EL[which]);
    if (!el) return;
    var v = centerVal[which];
    el.textContent = (v > 0 ? "+" : "") + v.toFixed(CENTER_STEP_DECIMALS) + " dB";
    if (v === centerSaved[which]) el.classList.remove("is-dirty");
    else el.classList.add("is-dirty");
  }

  function stepCenter(which, delta) {
    var v = centerVal[which] + delta;
    if (v < CENTER_MIN) v = CENTER_MIN;
    if (v > CENTER_MAX) v = CENTER_MAX;
    centerVal[which] = Math.round(v * 10) / 10;
    renderCenter(which);
  }

  // Read the current on-device values back, if the service exposes them
  // (nice-to-have; on failure the controls just keep their Off/0.0 defaults).
  // The live read takes seconds, so launch shows the values last read or saved here.
  var GAIN_KEY = "dtsenabler.lastGain";

  function applyGain(res) {
    if (!res) return;
    if (typeof res.dts === "number") gainVal.dts = gainSaved.dts = res.dts;
    if (typeof res.truehd === "number") gainVal.truehd = gainSaved.truehd = res.truehd;
    if (PRESET_LABEL.hasOwnProperty(res.presetDts)) presetVal.dts = presetSaved.dts = res.presetDts;
    if (PRESET_LABEL.hasOwnProperty(res.presetThd)) presetVal.truehd = presetSaved.truehd = res.presetThd;
    if (typeof res.centerDts === "number") centerVal.dts = centerSaved.dts = res.centerDts;
    if (typeof res.centerThd === "number") centerVal.truehd = centerSaved.truehd = res.centerThd;
  }

  function keepGain(res) {
    try { window.localStorage.setItem(GAIN_KEY, JSON.stringify(res)); } catch (e) {}
  }

  function renderAllGain() {
    renderGain("dts"); renderGain("truehd");
    renderPreset("dts"); renderPreset("truehd");
    renderCenter("dts"); renderCenter("truehd");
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

  function doSaveGain() {
    toast("Saving audio settings…", "busy");
    callService("setMakeupGain", {
      dts: gainVal.dts, truehd: gainVal.truehd,
      presetDts: presetVal.dts, presetThd: presetVal.truehd,
      centerDts: centerVal.dts, centerThd: centerVal.truehd
    }).then(function (r) {
      // Reflect the server-clamped/validated values back into the controls.
      if (typeof r.dts === "number") gainVal.dts = r.dts;
      if (typeof r.truehd === "number") gainVal.truehd = r.truehd;
      if (PRESET_LABEL.hasOwnProperty(r.presetDts)) presetVal.dts = r.presetDts;
      if (PRESET_LABEL.hasOwnProperty(r.presetThd)) presetVal.truehd = r.presetThd;
      if (typeof r.centerDts === "number") centerVal.dts = r.centerDts;
      if (typeof r.centerThd === "number") centerVal.truehd = r.centerThd;

      gainSaved.dts = gainVal.dts; gainSaved.truehd = gainVal.truehd;
      presetSaved.dts = presetVal.dts; presetSaved.truehd = presetVal.truehd;
      centerSaved.dts = centerVal.dts; centerSaved.truehd = centerVal.truehd;
      keepGain(r);
      renderAllGain();

      toast("Saved: DTS " + gainVal.dts + " dB / " + PRESET_LABEL[presetVal.dts] + " / centre " +
            centerVal.dts + " dB, TrueHD " + gainVal.truehd + " dB / " + PRESET_LABEL[presetVal.truehd] +
            " / centre " + centerVal.truehd + " dB (applies next playback)", "ok");
    }).catch(function (e) { toast("Save failed: " + errText(e), "err"); });
  }

  /* ---------------------------------------------------------------------- */
  /* A/B compare (bundled DTS clip: DRC off vs the saved settings)          */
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
    if (!v) return "—";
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
    setVal("abDelta", "—"); setVal("abConf", "—");
    toast("Rendering A/B on the TV (a few seconds)…", "busy");

    callService("abPreview", {}).then(function (res) {
      abState.a = res.a || null;
      abState.b = res.b || null;
      setVal("abA", abVariantText(res.a), res.a && res.a.rendered ? "ok" : "warn");
      setVal("abB", abVariantText(res.b), res.b && res.b.rendered ? "ok" : "warn");

      if (res.measured && typeof res.deltaMeanDb === "number") {
        setVal("abDelta", abDb(res.deltaMeanDb) + " mean, " + abDb(res.deltaPeakDb) + " peak",
               res.deltaMeanDb === 0 ? "warn" : "ok");
      } else {
        setVal("abDelta", "not measured — " + (res.measureNote || "no numbers available"), "warn");
      }

      setVal("abConf", res.configUnchanged ? "unchanged (" + res.configProof + ")"
                                           : "CHECK: " + (res.configProof || "could not verify"),
             res.configUnchanged ? "ok" : "warn");

      abSetPlayEnabled();
      if (abState.a || abState.b) {
        toast("A/B ready — play A, then B, and listen to the same clip twice.", "ok");
      } else {
        toast("A/B render produced nothing playable; see the numbers above.", "err");
      }
    }).catch(function (e) {
      setVal("abA", "—"); setVal("abB", "—");
      setVal("abDelta", "—"); setVal("abConf", "—");
      abSetPlayEnabled();
      toast("A/B failed: " + errText(e), "err");
    }).then(function () {
      $("btnAb").disabled = false;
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

  /* ---------------------------------------------------------------------- */
  /* Spatial (D-pad) navigation                                             */
  /* ---------------------------------------------------------------------- */

  var KEY = { LEFT: 37, UP: 38, RIGHT: 39, DOWN: 40, ENTER: 13, BACK: 461 };

  // A hidden element has no client rects; its rect would sit at 0,0 and pull
  // the D-pad there.
  function focusables() {
    return Array.prototype.slice.call(document.querySelectorAll("[data-nav]"))
      .filter(function (el) { return !el.disabled && el.getClientRects().length > 0; });
  }

  function currentFocusIndex(list) {
    for (var i = 0; i < list.length; i++) {
      if (list[i].classList.contains("is-focused")) return i;
    }
    return -1;
  }

  function setFocus(el) {
    Array.prototype.slice.call(document.querySelectorAll("[data-nav]"))
      .forEach(function (n) { n.classList.remove("is-focused"); });
    if (!el) return;
    el.classList.add("is-focused");
    if (typeof el.focus === "function") { try { el.focus(); } catch (e) {} }
    // Show the card's text and status with its buttons, not just the button.
    var card = el.closest ? el.closest(".card") : null;
    if (card) card.scrollIntoView({ block: "nearest" });
    el.scrollIntoView({ block: "nearest", inline: "nearest" });
  }

  // Nothing focusable that way (e.g. the status card at the top has no
  // buttons): scroll instead, so the D-pad alone reaches the whole page.
  function scrollPage(dir) {
    var grid = document.querySelector(".grid");
    if (grid) grid.scrollTop += (dir === KEY.UP ? -1 : 1) * Math.round(grid.clientHeight * 0.6);
  }

  /* Geometry-based nearest-neighbour navigation. */
  function move(dir) {
    var list = focusables();
    if (!list.length) return;
    var idx = currentFocusIndex(list);
    if (idx < 0) { setFocus(list[0]); return; }

    var cur = list[idx].getBoundingClientRect();
    var cx = cur.left + cur.width / 2;
    var cy = cur.top + cur.height / 2;
    // A target in the same card wins over a closer one in the next card, so Down
    // from the last stepper reaches that card's Save before the card below.
    var curCard = list[idx].closest(".card");

    var best = null, bestScore = Infinity, bestSame = false;
    list.forEach(function (el, i) {
      if (i === idx) return;
      var r = el.getBoundingClientRect();
      var ex = r.left + r.width / 2;
      var ey = r.top + r.height / 2;
      var dx = ex - cx, dy = ey - cy;
      var ok =
        (dir === KEY.LEFT && dx < -4) ||
        (dir === KEY.RIGHT && dx > 4) ||
        (dir === KEY.UP && dy < -4) ||
        (dir === KEY.DOWN && dy > 4);
      if (!ok) return;
      // Gaps between the boxes, not their centres: a wide button right above a small
      // one is closer than a far one whose centre lines up. Centres only break ties.
      var gapX = Math.max(0, r.left - cur.right, cur.left - r.right);
      var gapY = Math.max(0, r.top - cur.bottom, cur.top - r.bottom);
      var across = dir === KEY.LEFT || dir === KEY.RIGHT;
      var score = (across ? gapX : gapY) + (across ? gapY : gapX) * 2 + Math.abs(across ? dy : dx) / 100;
      var same = !!curCard && curCard.contains(el);
      if (bestSame && !same) return;
      if ((same && !bestSame) || score < bestScore) { bestScore = score; best = el; bestSame = same; }
    });
    if (best) setFocus(best);
    else if (dir === KEY.UP || dir === KEY.DOWN) scrollPage(dir);
  }

  function activate(el) { if (el) el.click(); }

  function onKey(e) {
    var list = focusables();
    var idx = currentFocusIndex(list);
    var cur = idx >= 0 ? list[idx] : null;
    switch (e.keyCode) {
      case KEY.LEFT:  move(KEY.LEFT);  e.preventDefault(); break;
      case KEY.RIGHT: move(KEY.RIGHT); e.preventDefault(); break;
      case KEY.UP:    move(KEY.UP);    e.preventDefault(); break;
      case KEY.DOWN:  move(KEY.DOWN);  e.preventDefault(); break;
      case KEY.ENTER: activate(cur);   e.preventDefault(); break;
      case KEY.BACK:
        // On the test or report screen BACK goes home; on home the platform closes the app.
        if (screen) { showScreen(""); e.preventDefault(); }
        break;
      default: break;
    }
  }

  function wirePointerFocus() {
    Array.prototype.slice.call(document.querySelectorAll("[data-nav]"))
      .forEach(function (el) {
        el.addEventListener("mouseenter", function () { if (!el.disabled) setFocus(el); });
        // This runs after the button's own handler: one that opened a screen has
        // already moved focus there, and this button is hidden now.
        el.addEventListener("click", function () {
          if (!el.disabled && el.getClientRects().length > 0) setFocus(el);
        });
      });
  }

  /* ---------------------------------------------------------------------- */
  /* Wire up                                                                 */
  /* ---------------------------------------------------------------------- */

  function init() {
    $("btnEnable").addEventListener("click", doEnable);
    $("btnDisable").addEventListener("click", doDisable);
    $("btnUninstall").addEventListener("click", doUninstall);
    $("btnRefresh").addEventListener("click", function () { refreshStatus(); });
    $("btnUpdate").addEventListener("click", doUpdate);
    $("btnDetails").addEventListener("click", function () {
      var show = this.getAttribute("aria-expanded") !== "true";
      Array.prototype.slice.call(document.querySelectorAll(".details"))
        .forEach(function (el) { el.hidden = !show; });
      this.setAttribute("aria-expanded", show ? "true" : "false");
      this.textContent = show ? "Hide details" : "Show details";
    });
    $("btnForce").addEventListener("click", doForceEnable);
    // Navigation away from the armed button (without a re-detect) also
    // disarms it -- a misclick elsewhere must never leave it primed.
    $("btnForce").addEventListener("blur", forceButtonReset);
    $("btnTest").addEventListener("click", doTest);
    $("btnPlayMp4").addEventListener("click", function () { doPlay("mp4"); });
    $("btnPlayTs").addEventListener("click", function () { doPlay("ts"); });
    $("btnPlayM2ts").addEventListener("click", function () { doPlay("m2ts"); });
    $("btnPlayTrueHd").addEventListener("click", function () { doPlay("truehd"); });
    $("btnAppDtsOn").addEventListener("click", function () { doAppDts(true); });
    $("btnAppDtsOff").addEventListener("click", function () { doAppDts(false); });
    $("btnDtsxOn").addEventListener("click", function () { doDtsx(true); });
    $("btnDtsxOff").addEventListener("click", function () { doDtsx(false); });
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
    ["off", "dts", "dtshd"].forEach(function (id) {
      var b = $("rxTile-" + id);
      b.addEventListener("click", function () { pickChoice(id); });
      // Moving away disarms a pending second press.
      b.addEventListener("blur", function () { if (armedChoice === id) renderReceiver(lastStatus); });
    });
    $("multich").addEventListener("change", function () {
      runPlan([{ method: "setMultich", params: { enabled: this.checked } }],
        this.checked ? "Turning on 5.1 PCM…" : "Turning off 5.1 PCM…");
    });
    $("rxPlaysDtshd").addEventListener("change", function () {
      runPlan([{ method: "setRxPlaysDtshd", params: { enabled: this.checked } }],
        this.checked ? "Sending DTS-HD to the receiver…" : "Letting the TV decode DTS again…");
    });
    $("hbr").addEventListener("change", function () {
      runPlan([{ method: "setHd44Hbr", params: { enabled: this.checked } }],
        this.checked ? "Turning on full-rate DTS-HD…" : "Turning off full-rate DTS-HD…");
    });
    $("c1TrueHd").addEventListener("change", function () {
      runPlan([{ method: "setC1TrueHd", params: { enabled: this.checked } }],
        this.checked ? "Turning on TrueHD decoding…" : "Turning off TrueHD decoding…");
    });
    $("btnKmodTry").addEventListener("click", doKmodTry);
    $("btnKmodTry").addEventListener("blur", function () {
      kmodTryPending = false;
      $("btnKmodTry").textContent = "Try DTS-HD anyway";
    });
    $("btnRxTest").addEventListener("click", openTest);
    $("btnRxReport").addEventListener("click", openReport);
    $("btnTestBack").addEventListener("click", function () { showScreen(""); });
    $("btnReportBack").addEventListener("click", function () { showScreen(""); });
    $("btnRepShare").addEventListener("click", doShare);
    $("btnTPlay").addEventListener("click", function () { testPlay("dts"); });
    $("btnTPlayThd").addEventListener("click", function () { testPlay("truehd"); });
    $("btnTAgain").addEventListener("click", openTest);
    $("btnTHome").addEventListener("click", function () { showScreen(""); });
    $("btnTReport").addEventListener("click", openReport);
    $("tVideo").addEventListener("error", function () {
      if (screen === "test" && testRun.step < 4) {
        toast("The in-app player couldn't play the sample. Try a file from USB in the Media Player.", "err");
      }
    });
    Array.prototype.slice.call(document.querySelectorAll("[data-display]")).forEach(function (b) {
      b.addEventListener("click", function () { testAnswerDisplay(b.getAttribute("data-display")); });
    });
    Array.prototype.slice.call(document.querySelectorAll("[data-skip]")).forEach(function (b) {
      b.addEventListener("click", function () { testAnswerSkip(b.getAttribute("data-skip")); });
    });
    $("btnSaveGain").addEventListener("click", doSaveGain);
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

    wirePointerFocus();
    document.addEventListener("keydown", onKey);
    document.addEventListener("click", holdUntilLive, true);

    // Start on the receiver choice: it is what most people open the app for.
    function startFocus() {
      return $("cardReceiver").hidden ? $("btnRefresh") : $("rxTile-" + V.choiceOf(lastStatus));
    }
    var cached = cachedStatus();
    if (cached) renderStatus(cached);
    var start = startFocus();
    setFocus(start);
    refreshStatus().then(function () {
      if (start.classList.contains("is-focused")) setFocus(startFocus());
      return checkUpdate();
    });
    loadGain();
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", init);
  } else {
    init();
  }
})();
