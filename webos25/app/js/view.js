/* DTS Enabler - what the screens show for a status from the service.
 *
 * Pure functions, no DOM and no service calls: js/app.js renders what they return,
 * and service/test/view.test.js checks them against a status from each kind of TV.
 * ES5 only: the oldest TVs this app runs on have old browsers.
 */
(function (root) {
  "use strict";

  var W25 = "webos25-armel-gst124";
  var C1 = "webos6-armel-gst116";
  var C2 = "webos22-o22-gst118";
  var CX = "cx-armv7-gst114";

  var EARC_PT = "external_arc passThrough";

  var TURN_ON_FIRST = "Turn on DTS first.";
  var TRY_RISK = " Press twice to try it at your own risk.";
  var TRYING = "Trying it: not tested on this TV.";
  var TURNED_DOWN = "Press again once the receiver is turned down";

  var NOISE_26 = "DTS is noise or silence at the receiver on webOS 26. Pick ";
  var NEEDS_EARC = "Your receiver is on ARC, and this needs eARC. If the receiver has eARC, turn it on in its menu " +
    "and in the TV's sound settings.";
  var ON_ARC = "Needs eARC. The receiver is on ARC.";
  var NO_HD = "This TV can't send DTS-HD or TrueHD to a receiver. ";

  var HOW_TO = "On the remote: Settings > Sound > Advanced Settings > Digital Sound Output > " +
    "Pass Through. It is only listed while the receiver is the sound output.";

  /** Which set of screens a status gets: w25, c1, c2, cx, native or none. */
  function kind(s) {
    s = s || {};
    // An app-owned C2 install reports through the C2 branch whatever the profile says.
    // One the app refuses gets no Sound screen and no list of what works.
    if (s.profile === C2 && s.verdict === "refused") return "none";
    if (s.profile === C2 || typeof s.c2Native === "boolean") return "c2";
    if (s.profile === W25) return "w25";
    if (s.profile === C1) return "c1";
    if (s.profile === CX) return "cx";
    if (s.verdict === "native") return "native";
    return "none";
  }

  function isWebos26(s) { return /^11\./.test((s && s.webosVersion) || ""); }

  /** webOS 6 TVs with the LM21U chip. DTS packed as PCM was noise at the receiver on a B1 (#130) and a QNED91,
   * so their decoder sends it LG's own way, or as Dolby Digital 5.1. */
  function isLm21u(s) { return /_W21U_/.test((s && s.otaId) || ""); }

  /** Plain DTS is loud noise at the receiver on webOS 26, so dtsdec decodes it there until the
   * second press on DTS. Right after an app update, until Apply, the old decoder still sends it. */
  function plainDtsHeld(s) {
    return isWebos26(s) && !s.plainDtsForced && (s.payloadStaleFiles || []).indexOf("libgstdtsdec.so") < 0;
  }

  /** With DTS-HD and TrueHD picked, a receiver that lists DTS but no DTS-HD gets plain DTS, except on
   * webOS 26 and with 5.1 when the TV decodes on (dtsdec's gst_dtsdec_core_for_receiver). */
  function plainDtsPossible(s) {
    return !!s.decodeDtsRequested && !s.rxNoDts && !isWebos26(s) && splitOutput(outputOf(s)).mode === "passThrough" &&
      (s.payloadStaleFiles || []).indexOf("libgstdtsdec.so") < 0;
  }
  function plainDtsInstead(s) { return plainDtsPossible(s) && !s.multichRequested; }

  /** What the receiver gets now: off, dts, dtshd, or dd: DTS turned into Dolby Digital. */
  function choiceOf(s) {
    s = s || {};
    var k = kind(s);
    if (k === "w25") {
      if (s.passthroughRequested && s.passthroughHdRequested) return "dtshd";
      return s.passthroughRequested && !plainDtsHeld(s) ? "dts" : "off";
    }
    if (k === "c1") {
      if (s.hd44Requested) return "dtshd";
      return !s.passthroughRequested ? "off" : isLm21u(s) && s.passthroughDdRequested ? "dd" : "dts";
    }
    if (k === "c2" && s.c2Own) return s.passthroughRequested && s.passthroughDdRequested ? "dd" : "off";
    if (k === "cx") return s.hd44Requested ? "dtshd" : s.passthroughAvailable && s.passthroughRequested ? "dts" : "off";
    return "off";
  }

  /** "external_arc passThrough": where the sound goes, and the Digital Sound Output mode. */
  function outputOf(s) {
    s = s || {};
    if ((kind(s) === "c1" || kind(s) === "cx") && s.hd44Requested) return s.hd44Output || "";
    return s.passthroughOutput || (kind(s) === "c2" && s.soundOutputNow) || "";
  }

  function splitOutput(out) {
    var m = /^(\S+) (\S+)$/.exec(out || "");
    if (!m) return { where: "", mode: "" };
    var where = m[1] === "external_arc" ? "arc" : m[1] === "external_optical" ? "optical" : "other";
    return { where: where, mode: m[2] };
  }

  /** The sound output also while nothing is being sent to it. */
  function liveOutput(s) { return outputOf(s) || (s && s.soundOutputNow) || ""; }

  /** ARC or eARC is read twice, so that a receiver that is just starting isn't called ARC.
   * memory is what the last call returned, link is s.arcLink, now is in ms. */
  function arcSeen(memory, link, now) {
    if (link !== "arc") return { since: 0, last: 0, plain: false };
    var since = memory && memory.since && now - memory.last <= 20000 ? memory.since : now;
    return { since: since, last: now, plain: now - since >= 4500 };
  }

  /** The receiver is on plain ARC, confirmed by the page (arcSeen). */
  function onPlainArc(s) { return !!s.arcPlain && splitOutput(liveOutput(s)).where === "arc"; }

  /** DTS-HD can be picked on this TV, at once or with a second press. */
  function hdCanWork(s) {
    var k = kind(s);
    if (k === "w25") return !(s.kmodRefusal && !s.kmodCanTry);
    return (k === "c1" && !isLm21u(s) || k === "cx") && !!s.hd44Available;
  }

  /** No DTS-HD kernel module will ever load here: the kernel wants LG's signature, or it is a Realtek
   * TV's. An LG kernel the app doesn't know yet can still be added. */
  function hdNever(s) {
    return kind(s) === "w25" && !!s.kmodRefusal && !s.kmodCanTry &&
      (s.kmodCode === "signed" || (s.kmodCode === "kernel" && !!s.realtekSink));
  }

  function modeName(mode) {
    return mode === "passThrough" ? "Pass Through" : mode === "auto" ? "Auto" : mode === "pcm" ? "PCM" : mode;
  }

  function outputLabel(out) {
    var o = splitOutput(out);
    if (!o.where) return "Not known yet";
    var where = /^tv_speaker_external_/.test(out) ? "TV speakers and soundbar together" : o.where === "arc" ? "HDMI ARC or eARC" : o.where === "optical" ? "Optical" : "TV speakers or another output";
    return where + ", " + modeName(o.mode);
  }

  /* ------------------------------------------------------------------ */
  /* Tested on this model                                                */
  /* ------------------------------------------------------------------ */

  function row(title, state, note) { return { title: title, state: state, note: note }; }

  /** One line per feature: state is ok, warn or no. */
  function testedRows(s) {
    s = s || {};
    var k = kind(s);
    var w26 = isWebos26(s);
    if (k === "w25") {
      var hd = s.kmodRefusal && !s.kmodCanTry ? "no" : s.kmodCanTry ? "warn" : "ok";
      return [
        row("DTS and TrueHD on the TV", s.verified ? "ok" : "warn",
          s.verified ? "Works on this firmware" : "Not tested on this firmware yet"),
        row("DTS to a receiver", w26 ? "warn" : "ok",
          !w26 ? "Works on webOS 25" : hd === "no" ? "Loud noise on webOS 26"
            : "Loud noise on webOS 26. Use DTS-HD and TrueHD on eARC"),
        row("DTS-HD and TrueHD to a receiver", hd,
          hd === "no" ? "Not possible on this TV"
            : s.kmodCanTry ? "Not tested on this TV yet. You can try it on the Sound screen"
            : w26 ? "Works on a C2, C3, C4, G3, G4 and G5"
            : "Works on a C2, C3, CS, G2, G3 and G5"),
        row("5.1 PCM to a receiver", "ok", "Works on a G5 with a Sonos")
      ];
    }
    if (k === "c1") {
      return [
        row("DTS on the TV", s.verified ? "ok" : "warn",
          s.verified ? "Works on this firmware" : "Not tested on this TV yet"),
        isLm21u(s) ? row("DTS to a receiver", "ok", "Works as Dolby Digital 5.1 on a B1 and a QNED91")
          : row("DTS to a receiver", "ok", "Works on a C1"),
        isLm21u(s) ? row("DTS-HD to a receiver", "no", "Not available on this TV yet")
          : row("DTS-HD to a receiver", s.hd44Available ? "ok" : "warn",
          s.hd44Available ? "Works on a C1 with a Denon and a Pioneer receiver" : "Tested on firmware 03.53.45 only")
      ];
    }
    if (k === "cx") {
      return [
        row("DTS on the TV", s.verified ? "ok" : "warn",
          s.verified ? "Works on this firmware" : "Not tested on this TV yet"),
        s.passthroughAvailable ? row("DTS to a receiver", s.verified ? "ok" : "warn", s.verified ? "Works on a NANO91 with an Onkyo and a BX with a Sonos Arc"
          : "Experimental, over ARC or eARC. Works on a NANO91 and a BX")
          : row("DTS to a receiver", "no", "Not available on this TV yet"),
        row("DTS-HD to a receiver", !s.hd44Available ? "no" : s.hd44Match ? "ok" : "warn",
          !s.hd44Available ? "Not available on this TV yet"
            : s.hd44Match ? "Works on a CX with a Denon receiver"
            : "Tested on firmware 04.64.00 only. You can try it on the Sound screen")
      ];
    }
    if (k === "c2" && s.c2Own) {
      return [
        row("DTS on the TV", "warn", "Experimental. Plays in stereo, quieter than Dolby. Works on a UR73"),
        row("DTS to a receiver", "warn", "Experimental. As Dolby Digital 5.1 only. Not tested with a receiver yet"),
        row("TrueHD on the TV", "warn", "Not tested on a TV yet"),
        row("5.1 PCM to a receiver", "no", "Not possible on this TV")
      ];
    }
    if (k === "c2") {
      return [
        row("DTS on the TV", "warn", "Experimental. Works on a CS and a C2. No G2 owner has reported yet"),
        s.dtsSendAvailable ? row("DTS to a receiver", "warn", "Experimental. Works on a CS with a Samsung soundbar. See More settings")
          : row("DTS to a receiver", "no", "Not available on this TV yet"),
        row("TrueHD on the TV", "warn", "Not tested on a TV yet"),
        row("5.1 PCM to a receiver", "warn", "Not tested on a TV yet")
      ];
    }
    if (k === "native") return [row("DTS on the TV", "ok", "Built into this TV. Nothing to turn on")];
    return [];
  }

  /* ------------------------------------------------------------------ */
  /* Sound to your receiver                                              */
  /* ------------------------------------------------------------------ */

  /** The mode name when webOS 25 names another one than Pass Through for an eARC receiver, else "".
   * LG keeps the mode per input (audioInput) and answers for the last one used, which can be HDMI
   * and not the films (#76), so this asks for a second press and doesn't lock DTS-HD. */
  function otherMode(s) {
    var o = splitOutput(outputOf(s) || s.soundOutputNow);
    return o.where !== "arc" || o.mode === "passThrough" ? "" : modeName(o.mode);
  }

  function tile(id, title, desc) {
    return { id: id, title: title, desc: desc, disabled: false, note: "", noteKind: "muted", badge: "" };
  }

  function w25Tiles(s, out) {
    // While the watcher isn't running the service reads the output once, so the reasons still apply.
    var o = splitOutput(out || s.soundOutputNow);
    var ch = choiceOf(s);
    var off = tile("off", "Let the TV decode it", "The TV decodes DTS and TrueHD. A receiver gets PCM.");
    var dts = tile("dts", "DTS", "DTS 5.1 to the receiver over optical, ARC or eARC.");
    if (isWebos26(s)) {
      dts.note = ch === "dts" ? "Loud noise on webOS 26. If you hear it, pick Let the TV decode it."
        : "Loud noise on webOS 26. To try it, turn the receiver down and press twice.";
      dts.noteKind = "warn";
    }
    // Nothing of ours plays DTS while it is off, so a choice would only be saved.
    if (!s.active && ch !== "dts") {
      dts.disabled = true; dts.note = TURN_ON_FIRST; dts.noteKind = "warn";
    }
    var hd = tile("dtshd", "DTS-HD and TrueHD", isWebos26(s) ? "DTS, DTS-HD and TrueHD tracks over eARC."
      : "Whole DTS-HD and TrueHD tracks over eARC.");
    var arc = onPlainArc(s) && !s.soundStuck;
    if (hdNever(s)) {
      hd.disabled = ch !== "dtshd";
      hd.note = NO_HD + (isWebos26(s) ? "Pick Let the TV decode it." : "For DTS 5.1, pick DTS.");
      hd.noteKind = "warn";
    } else if (ch === "dtshd" && arc && hdCanWork(s)) {
      hd.note = ON_ARC; hd.noteKind = "warn";
    } else if (ch === "dtshd") {
      // Only a receiver that lists DTS-HD gets it whole, and the TV only knows that once it is sending.
      if (s.passthroughHdReady && s.passthroughToReceiver && !s.decodeDtsRequested) hd.badge = "Best for your receiver";
      if (!s.passthroughHdReady && s.passthroughHdReason) {
        hd.note = s.passthroughHdReason;
        hd.noteKind = "warn";
      } else if (s.passthroughSinkForced) {
        hd.note = TRYING; hd.noteKind = "warn";
      }
    } else if (s.kmodRefusal && !s.kmodCanTry) {
      hd.disabled = true; hd.noteKind = "warn";
      hd.note = s.kmodRefusal + (s.kmodCode === "kernel" ? " Send a report and it can be added." : "");
    } else if (!s.active) {
      hd.disabled = true; hd.note = TURN_ON_FIRST; hd.noteKind = "warn";
    } else if (o.where === "optical") {
      hd.disabled = true; hd.note = "Needs eARC. Optical carries only the DTS core."; hd.noteKind = "warn";
    } else if (o.where === "other") {
      hd.disabled = true; hd.note = "Needs an eARC receiver as the sound output."; hd.noteKind = "warn";
    } else if (arc) {
      hd.note = NEEDS_EARC; hd.noteKind = "warn";
    } else {
      // The settings above come first: these are blockers the user may accept.
      var untested = s.passthroughSinkOk === false ? (s.kmodCanTry ? "This TV's kernel and LG audio sink build are not on the tested list."
        : "This TV's LG audio sink build is not on the tested list.") + TRY_RISK
        : s.kmodCanTry ? "Not tested on this TV yet." + TRY_RISK : "";
      var mode = otherMode(s);
      hd.note = (mode ? "The TV says Digital Sound Output is on " + mode + ". " : "")
        + (untested || (mode ? "LG saves it for each input, so set Pass Through while a film plays. Or press twice." : ""));
      if (hd.note) hd.noteKind = "warn";
    }
    return [off, dts, hd];
  }

  function c1Tiles(s) {
    var off = tile("off", "Let the TV decode it", "The TV decodes DTS. A receiver gets stereo.");
    var dts = tile("dts", "DTS", "DTS 5.1 to the receiver over optical, ARC or eARC.");
    var hd = tile("dtshd", "DTS-HD", "DTS-HD MA over eARC. The receiver shows DTS-HD HI RES.");
    var enabled = !!s.hookInstalled && !!s.payloadStaged;
    var ch = choiceOf(s);
    if (isLm21u(s)) {
      var dd = tile("dd", "Dolby Digital 5.1", "The TV turns DTS into Dolby Digital 5.1 for the receiver.");
      dts.note = "A QNED91 is silent with it, and a B1 sends PCM. " + (ch === "dts" ? "Pick Dolby Digital 5.1." : "To try it, turn the receiver down and press twice.");
      dd.note = "Works on a B1 and a QNED91, also with receivers that don't play DTS.";
      dts.noteKind = "warn";
      if (!enabled && ch !== "dd") { dd.disabled = true; dd.note = TURN_ON_FIRST; dd.noteKind = "warn"; }
    }
    if (!enabled && ch !== "dts") {
      dts.disabled = true; dts.note = TURN_ON_FIRST; dts.noteKind = "warn";
    }
    if (dd) return [off, dts, dd];
    if (!s.hd44Available) {
      hd.disabled = true;
      hd.note = "Not tested on firmware " + (s.firmwareVersion || "unknown") + " yet.";
      hd.noteKind = "warn";
    } else if (!enabled && ch !== "dtshd") {
      hd.disabled = true; hd.note = TURN_ON_FIRST; hd.noteKind = "warn";
    } else if (onPlainArc(s)) {
      hd.note = ch === "dtshd" ? ON_ARC : NEEDS_EARC; hd.noteKind = "warn";
    } else if (s.hd44Match === false && ch !== "dtshd") {
      hd.note = "This TV's LG audio libraries are not on the tested list." + TRY_RISK;
      hd.noteKind = "warn";
    } else if (ch === "dtshd" && s.hd44Forced) {
      hd.note = TRYING; hd.noteKind = "warn";
    } else {
      hd.note = "Most 96/24 tracks go out as DTS. Loads a kernel module that stays until the TV restarts.";
    }
    return [off, dts, hd];
  }

  /** A UR73: the B1's Dolby Digital 5.1 in its place. DTS itself never goes out. */
  function ur73Tiles(s) {
    var tiles = unavailableTiles(s);
    var dd = tile("dd", "Dolby Digital 5.1", "The TV turns DTS into Dolby Digital 5.1 for the receiver.");
    dd.note = "Experimental. Not tested with a receiver yet. Keep it turned down at first.";
    dd.noteKind = "warn";
    if (!s.active && choiceOf(s) !== "dd") { dd.disabled = true; dd.note = TURN_ON_FIRST; }
    tiles[2] = dd;
    return tiles;
  }

  /** A CX: DTS-HD over LG's E-AC-3 passthrough as on a C1. Only Full-rate loads the kernel module.
   * A Realtek webOS 5 TV: plain DTS over ARC or eARC instead. */
  function cxTiles(s) {
    var tiles = unavailableTiles(s);
    var ch = choiceOf(s);
    if (s.passthroughAvailable) {
      var dts = tile("dts", "DTS", "DTS 5.1 to the receiver over ARC or eARC.");
      if (!dtsOn(s) && ch !== "dts") {
        dts.disabled = true; dts.note = TURN_ON_FIRST;
      } else {
        dts.note = "Experimental. Keep the receiver turned down at first. Each film can start with up to two seconds of noise or silence.";
      }
      dts.noteKind = "warn";
      tiles[1] = dts;
    }
    if (!s.hd44Available) return tiles;
    var hd = tile("dtshd", "DTS-HD", "DTS-HD MA over eARC.");
    if (!dtsOn(s) && ch !== "dtshd") {
      hd.disabled = true; hd.note = TURN_ON_FIRST; hd.noteKind = "warn";
    } else if (onPlainArc(s)) {
      hd.note = ch === "dtshd" ? ON_ARC : NEEDS_EARC; hd.noteKind = "warn";
    } else if (ch === "dtshd" && s.hd44Forced) {
      hd.note = TRYING; hd.noteKind = "warn";
    } else if (ch !== "dtshd" && s.hd44Match === false) {
      hd.note = "This TV's LG audio libraries are not on the tested list." + TRY_RISK; hd.noteKind = "warn";
    }
    tiles[2] = hd;
    return tiles;
  }

  function unavailableTiles(s) {
    var dts = tile("dts", "DTS", "DTS 5.1 to the receiver.");
    var hd = tile("dtshd", "DTS-HD", "DTS-HD MA over eARC.");
    dts.disabled = hd.disabled = true;
    dts.note = hd.note = s && s.dtsSendAvailable ? "Use Send DTS to the receiver under More settings." : "Not available on this TV yet.";
    return [tile("off", "Let the TV decode it", "The TV decodes DTS. A receiver gets " +
      (eac3InUse(s) ? "Dolby Digital Plus 5.1." : "stereo.")), dts, hd];
  }

  /** The two TV settings a choice needs. ok is true, false, or null when not known yet. */
  function readiness(s, ch, out) {
    // Only what was read says eARC is there: LG's answer, or DTS-HD ready to go out.
    var earc = s.arcLink === "earc" || (kind(s) === "w25" && !!s.passthroughHdReady);
    var k = kind(s);
    var o = splitOutput(out);
    var cxDts = k === "cx" && ch === "dts";
    var needArc = ch === "dtshd" || cxDts;
    // Only the webOS 25 dtsdec passes the DTS core through on Auto.
    var autoOk = k === "w25" && ch === "dts";
    var where = !o.where ? { value: "Not known yet. Turn the receiver on and play a video.", ok: null }
      : o.where === "arc" && ch === "dtshd" && onPlainArc(s) && hdCanWork(s) ? { value: "HDMI ARC. This needs eARC", ok: false }
      : o.where === "arc" && ch === "dtshd" ? (earc ? { value: "Receiver on HDMI eARC", ok: true } : { value: "Receiver on HDMI ARC or eARC", ok: null })
      : o.where === "arc" ? { value: "Receiver on HDMI ARC or eARC", ok: true }
      : o.where === "optical" ? (needArc ? { value: "Optical. This needs HDMI " + (cxDts ? "ARC or eARC" : "eARC"), ok: false } : { value: "Receiver on optical", ok: true })
      : { value: "TV speakers or another output. Pick your receiver", ok: false };
    var mode = !o.mode ? { value: "Not known yet", ok: null }
      : o.mode === "passThrough" ? { value: "Pass Through", ok: true }
      : o.mode === "auto" ? (autoOk ? { value: "Auto", ok: true } : { value: "Auto. Set it to Pass Through", ok: false })
      : { value: (o.mode === "pcm" ? "PCM" : o.mode) + ". Set it to Pass Through", ok: false };
    return [
      { label: "Sound output", value: where.value, ok: where.ok },
      { label: "Digital Sound Output", value: mode.value, ok: mode.ok }
    ];
  }

  /** The receiver's own DTS-HD support, only where the watcher has seen it: webOS 25, DTS-HD going out. */
  function receiverCheck(s, ch) {
    if (kind(s) !== "w25" || ch !== "dtshd" || !s.passthroughToReceiver || onPlainArc(s)) return null;
    if (s.rxPlaysDtshd) return { label: "Your receiver", value: "Told to expect DTS-HD", ok: true };
    if (s.decodeDtsRequested) return { label: "Your receiver", value: "Doesn't list DTS-HD", ok: false };
    return { label: "Your receiver", value: "Takes DTS-HD and TrueHD", ok: true };
  }

  /** One sentence on what reaches the receiver right now. cls is ok, warn or null. */
  function ddNow(s) {
    return s.passthroughToReceiver ? { text: "DTS goes to the receiver as Dolby Digital 5.1.", cls: "ok" }
      : { text: "Waiting for an ARC or optical receiver on Pass Through.", cls: "warn" };
  }

  /** Whether our DTS decoder is on, which a receiver test needs. The C1 counts Enable as on. */
  function dtsOn(s) {
    return kind(s) === "c1" ? !!s.hookInstalled && !!s.payloadStaged : !!s.active;
  }

  /** The receiver gets stereo because the TV decodes, and what would give it more, if anything. */
  function decodedLine(s, where) {
    var k = kind(s);
    var pick = "";
    if (where === "arc" && s.arcLink !== "arc" && hdCanWork(s)) {
      pick = " For the original sound, pick " + (k === "w25" ? "DTS-HD and TrueHD." : "DTS-HD.");
    } else if (k === "c1") {
      pick = isLm21u(s) ? " For 5.1, pick Dolby Digital 5.1." : " For 5.1, pick DTS.";
    } else if (k === "w25" ? !isWebos26(s) && !s.rxNoDts : where === "arc" && !!s.passthroughAvailable) {
      pick = " For 5.1, pick DTS.";
    }
    return { text: "The TV decodes " + (k === "w25" ? "DTS and TrueHD" : "DTS") + ", so your receiver gets stereo." + pick, cls: null };
  }

  /** first: this line is the thing to fix, so the Pass Through instructions would only mislead. */
  function nowLine(s, ch) {
    var k = kind(s);
    if (!dtsOn(s)) return { text: k === "w25" ? "DTS and TrueHD sound is off." : "DTS sound is off.", cls: "warn" };
    if (s.soundStuck) return { text: "The TV's sound has stopped responding. Unplug the TV for a minute.", cls: "warn", first: true };
    var where = splitOutput(liveOutput(s)).where;
    if (k === "w25" && /^tv_speaker_external_/.test(liveOutput(s))) {
      return { text: "Sound goes to the TV speakers and the soundbar together, so the app can't send DTS. Set Sound Out to the soundbar only.", cls: "warn", first: true };
    }
    if (k === "w25" && ch === "dts" && isWebos26(s) && where !== "other") {
      return { text: NOISE_26 + (s.arcLink === "earc" && hdCanWork(s) ? "DTS-HD and TrueHD." : "Let the TV decode it."), cls: "warn", first: true };
    }
    if (ch === "dtshd" && onPlainArc(s) && hdCanWork(s)) return { text: NEEDS_EARC, cls: "warn", first: true };
    // Decoded 5.1 PCM keeps the line below.
    if (ch === "off" && (k === "w25" || k === "c1" || k === "cx") && (where === "arc" || where === "optical") && !s.multichToReceiver && !eac3InUse(s)) {
      return decodedLine(s, where);
    }
    if (k === "w25") {
      if (ch === "off") return { text: "The TV decodes DTS and TrueHD.", cls: null };
      if (s.passthroughToReceiver && s.passthroughHdRequested && s.decodeDtsRequested) {
        return { text: plainDtsInstead(s) ? "TrueHD and plain DTS go to the receiver, because it doesn't take DTS-HD."
          : "TrueHD goes to the receiver. The TV decodes DTS, because the receiver doesn't take DTS-HD.", cls: "ok" };
      }
      if (s.passthroughToReceiver && ch === "dtshd" && !s.passthroughHdReady && plainDtsHeld(s)) {
        return { text: "DTS-HD isn't ready, so the TV decodes DTS and TrueHD.", cls: "warn" };
      }
      if (s.passthroughToReceiver && ch === "dts" && s.rxNoDts) {
        return { text: "Your receiver says it doesn't play DTS, so the TV decodes it.", cls: "warn" };
      }
      if (s.passthroughToReceiver) {
        return { text: ch === "dtshd" && s.passthroughHdReady ? "DTS-HD and TrueHD go to the receiver." : "DTS goes to the receiver.", cls: "ok" };
      }
      var o = splitOutput(outputOf(s));
      if (o.where === "other") return { text: "Sound goes to the TV speakers or another output.", cls: "warn" };
      if (o.where) return { text: "Digital Sound Output is " + (o.mode === "pcm" ? "PCM" : o.mode) + ". Set it to Pass Through.", cls: "warn" };
      return { text: "Waiting for an ARC, eARC or optical receiver.", cls: "warn" };
    }
    if ((k === "c1" || k === "cx") && ch === "dtshd") {
      if (s.hd44Output !== EARC_PT) return { text: "Waiting for an eARC receiver on Pass Through.", cls: "warn" };
      return { text: "DTS-HD goes to the " + (s.arcLink === "earc" ? "eARC " : "") + "receiver.", cls: s.arcLink === "arc" ? null : "ok" };
    }
    if (k === "c1") {
      if (ch === "dts") {
        return s.passthroughToReceiver ? { text: "DTS goes to the receiver.", cls: "ok" }
          : { text: "Waiting for an ARC or optical receiver on Pass Through.", cls: "warn" };
      }
      if (ch === "dd") return ddNow(s);
      return { text: "The TV decodes DTS.", cls: null };
    }
    if (k === "c2" && ch === "dd") return ddNow(s);
    if (k === "c2" && s.dtsSendRequested) {
      return s.dtsSendRunning && outputOf(s) === EARC_PT ? { text: "DTS goes to an eARC receiver that takes it.", cls: "ok" }
        : { text: "The TV decodes DTS. Sending it needs eARC and Pass Through.", cls: "warn" };
    }
    if (k === "cx" && ch === "dts") {
      return s.passthroughToReceiver ? { text: "DTS goes to the receiver.", cls: "ok" }
        : { text: "Waiting for an ARC or eARC receiver on Pass Through.", cls: "warn" };
    }
    if (eac3InUse(s)) return { text: "The TV turns DTS into Dolby Digital Plus 5.1.", cls: "ok" };
    return { text: "The TV decodes DTS.", cls: null };
  }

  /** A switch that is off can't be turned on while a prerequisite is missing; one already on can always be turned off. */
  function lock(v, reason) {
    v.disabled = !v.checked && !!reason;
    v.note = v.disabled ? reason : "";
    return v;
  }

  function multichView(s) {
    var c2 = kind(s) === "c2";
    if (c2 ? !s.multichAvailable : kind(s) !== "w25") return { show: false };
    return lock({
      show: true,
      checked: s.multichRequested === true,
      desc: "Needs eARC. 7.1 is mixed down to 5.1." + (c2 ? " Not tested on a TV yet."
        : choiceOf(s) === "dtshd" && plainDtsPossible(s) ? " While this is off, your receiver gets DTS tracks as plain DTS."
        : /^tv_speaker_external_arc/.test(outputOf(s)) ? " With the TV speakers and a soundbar together, the soundbar gets Dolby. Not tested on a TV yet." : ""),
      text: !s.multichRequested ? "Off"
        : c2 && !s.multichReady ? "On, not registered yet. Use Restart TV in More settings."
        : s.multichToReceiver ? "On"
        : "On, waiting for an eARC receiver with Digital Sound Output on Auto or Pass Through",
      cls: s.multichRequested ? (s.multichToReceiver ? "ok" : "warn") : null
    }, !s.active ? TURN_ON_FIRST : c2 && s.dtsSendRequested ? "Turn off Send DTS to the receiver first." : "");
  }

  /** DTS itself to an eARC receiver on a C2, G2 or CS with webOS 23. eARC can't be read, so the
   * sound output and its mode are what the state goes by. */
  function dtsSendView(s) {
    if (kind(s) !== "c2" || !s.dtsSendAvailable) return { show: false };
    var on = s.dtsSendRequested === true;
    var set = outputOf(s) === EARC_PT;
    return lock({
      show: true,
      checked: on,
      text: !on ? "Off"
        : !s.dtsSendRunning ? "On, not running. Use Restart TV in More settings."
        : set ? "On"
        : "On, waiting for an eARC receiver with Digital Sound Output on Pass Through",
      cls: on ? (s.dtsSendRunning && set ? "ok" : "warn") : null
    }, !s.active ? TURN_ON_FIRST : s.multichRequested ? "Turn off 5.1 when the TV decodes first." : "");
  }

  /** Shown where the boot watcher can hold DTS-HD back from a receiver that doesn't list it. */
  function rxPlaysDtshdView(s) {
    var on = s.rxPlaysDtshd === true;
    return lock({
      show: kind(s) === "w25" && !!s.passthroughRequested && !!s.passthroughHdRequested,
      checked: on,
      text: on ? "On. DTS-HD goes to the receiver"
        : isWebos26(s) ? "Off. The TV decodes DTS when the receiver lists no DTS-HD"
        : "Off. A receiver that lists no DTS-HD gets plain DTS",
      cls: on ? "ok" : null
    }, s.active ? "" : TURN_ON_FIRST);
  }

  var HDMI_NEEDS_APPDTS = "On, but the TV stays silent. Turn on Show DTS tracks in apps too";

  /** Receiver extras: basic DTS from HDMI devices, for optical and normal ARC. Hidden on TVs that
   * list DTS on their HDMI inputs from the factory. arm is the label for a second press.
   * LG's HDMI service only plays DTS while edidType has it, which is Show DTS tracks in apps. */
  function hdmiDtsView(s) {
    var on = s.hdmiDtsRequested === true;
    return lock({
      show: kind(s) === "w25" && (s.hdmiDtsAvailable === true || on),
      checked: on,
      desc: "Lets players and consoles on the TV's HDMI inputs send basic DTS to a receiver on optical or ARC. Also turns on Show DTS tracks in apps, and Kodi 22 can't play DTS with that on.",
      text: !on ? "Off"
        : s.hdmiDtsListed ? (s.appDtsActive ? "On. HDMI devices can send DTS" : HDMI_NEEDS_APPDTS)
        : !s.kmodLoaded ? "On, but the kernel module isn't loaded"
        : !s.appDtsActive ? HDMI_NEEDS_APPDTS
        : "On, waiting for a receiver on ARC, or on optical without the TV speakers, on Pass Through",
      cls: on ? (s.hdmiDtsListed && s.appDtsActive ? "ok" : "warn") : null,
      arm: on ? "" : s.kmodCanTry ? "Press again to load it on a TV nobody has tested"
        : s.kmodCrashed ? "The TV restarted when it was loading. Press again to retry" : ""
    }, !s.passthroughRequested ? "Pick DTS or DTS-HD on the Sound screen first."
      // Right after an app update the TV still has the old HDMI hook and kernel module.
      : (s.payloadStaleFiles || []).indexOf("libedidaudio.so") >= 0 ? "Press Apply on the home screen first."
      : s.kmodRefusal && !s.kmodCanTry && !s.kmodCrashed ? s.kmodRefusal : "");
  }

  /** The same switch on a C1 or G1: DTS, DTS-HD and DTS:X from one HDMI input to an eARC receiver.
   * input is the one in use, or 0. hdmiDtsList is what the hook in LG's HDMI service could list there. */
  function hdmiDtsC1View(s) {
    var on = s.hdmiDtsRequested === true;
    var name = "HDMI " + s.hdmiDtsInput;
    var list = s.hdmiDtsList || "";
    var set = s.hd44Output === EARC_PT;
    return lock({
      show: !isLm21u(s),
      checked: on,
      desc: "Lets a player on one HDMI input send DTS, DTS-HD and DTS:X to an eARC receiver that plays them. Works on one C1 with a soundbar. Start with a low volume.",
      input: s.hdmiDtsInput || 0,
      text: !on ? "Off"
        : !s.hdmiDtsReady ? "On, not in use yet. It starts about a minute after the TV. If it stays like this, use Restart TV in More settings."
        : !set ? "On, waiting for an eARC receiver with Digital Sound Output on Pass Through"
        : !list ? "On, waiting for the receiver's list of formats"
        : /no room/.test(list) ? "On, but the list of " + name + " has no room for DTS. Try another input."
        : /DTS-HD/.test(list) ? "On. " + name + " can send DTS and DTS-HD"
        : "On. " + name + " can send DTS, but its list has no room for DTS-HD",
      cls: on ? (s.hdmiDtsReady && set && /: DTS/.test(list) ? "ok" : "warn") : null,
      arm: ""
    }, s.hdmiDtsRefusal || "");
  }

  /** More settings: full-frame Dolby Vision. Shown where the Dolby Vision parser is in use,
   * and while it is on so it can be turned off again. Right after an app update, until Apply,
   * the staged parser is still the old one, which ignores the flag. */
  function dvL5FullView(s) {
    var on = s.dvL5FullRequested === true;
    var live = s.p7DolbyVision === true;
    var staged = (s.payloadStaleFiles || []).indexOf("libgstvideoparsersbad.so") < 0;
    return {
      show: kind(s) === "w25" && (live || on),
      checked: on,
      text: !on ? "Off"
        : !live ? "On, but the Dolby Vision parser isn't in use on this TV right now"
        : staged ? "On" : "On. It starts after Apply",
      cls: on ? (live && staged ? "ok" : "warn") : null
    };
  }

  /** More settings: Dolby Vision MKVs as HDR10. Shown where our MKV reader is bound, and
   * while it is on so it can be turned off again. Right after an app update, until Apply,
   * the staged reader is still the old one, which ignores the flag. */
  function dvHdr10View(s) {
    var on = s.dvHdr10Requested === true;
    var live = s.matroskaBound === true;
    var staged = (s.payloadStaleFiles || []).indexOf("libgstmatroska.so") < 0;
    return {
      show: kind(s) === "w25" && (live || on),
      checked: on,
      text: !on ? "Off"
        : !live ? "On, but the app's MKV reader isn't in use on this TV right now"
        : staged ? "On" : "On. It starts after Apply",
      cls: on ? (live && staged ? "ok" : "warn") : null
    };
  }

  /** More settings: Full Dolby Vision (FEL). Offered where the service found every prerequisite,
   * and while it is on so it can be turned off. Play Dolby Vision MKVs as HDR10 rules it out.
   * A C1 with DTS on also sees why it isn't offered there. */
  function dvFelView(s) {
    var c1 = kind(s) === "c1";
    var on = s.dvFelRequested === true;
    var ready = s.dvFelReady === true;
    // A plugin that was never staged is "missing", which payloadStaleFiles does not list.
    var apply = (s.payloadStaleFiles || []).indexOf("libgstdovifel.so") >= 0 ||
      (!ready && !!(s.payloadStale || s.hookStale));
    var conflict = s.dvHdr10Requested ? "Play Dolby Vision MKVs as HDR10" : "";
    return lock({
      show: c1 ? !!s.hookInstalled || on : kind(s) === "w25" && (s.dvFelAvailable === true || on),
      checked: on,
      desc: "For profile 7 films. Adds the detail and brightness of the second layer. " +
        (c1 ? "Two C1s have played part of a film, no whole film yet." : /^OLED\d+C5/.test(s.model || "") ? "Works on a C5."
          : /^OLED\d+(C[24]|G[34])/.test(s.model || "") ? "Works on a C2, C4, G3 and G4." : "Not tested on this TV yet."),
      text: !on ? "Off"
        : apply ? "On. It starts after Apply"
        : c1 && s.dvFelRefusal ? "On, not used. " + s.dvFelRefusal
        : !ready ? "On, not registered yet. Use Restart TV in More settings."
        : conflict ? "On, not used while " + conflict + " is on" : "On",
      cls: on ? (ready && !apply && !conflict ? "ok" : "warn") : null
    }, conflict ? "Turn off " + conflict + " first." : (c1 && s.dvFelRefusal) || "");
  }

  /** More settings: smoother films over HTTPS. A C1 or CX with DTS on sees it, also with the reason
   * it can't be used there. */
  function httpsFastView(s) {
    var on = s.httpsFastRequested === true;
    var ready = s.httpsFastReady === true;
    return lock({
      show: (kind(s) === "c1" || kind(s) === "cx") && (!!s.hookInstalled || on),
      desc: "For large films that stutter from a secure (https) address in apps that use LG's player, like Moonfin or Jellyfin. Kodi doesn't use it. Works on one C1 and one CX so far.",
      checked: on,
      text: !on ? "Off"
        : s.httpsFastRefusal ? "On, not used. " + s.httpsFastRefusal
        : !ready ? "On, not in use yet. Use Restart TV in More settings." : "On",
      cls: on ? (ready ? "ok" : "warn") : null
    }, s.httpsFastRefusal || "");
  }

  /** More settings: TrueHD on LG's own route (native ES). Shown while DTS-HD and TrueHD is on,
   * and while it is on so it can be turned off again. Right after an app update, until Apply,
   * the staged decoder is still the old one, which ignores the flag. */
  function truehdNativeView(s) {
    var on = s.truehdNativeRequested === true;
    var hd = !!s.passthroughRequested && !!s.passthroughHdRequested;
    var staged = (s.payloadStaleFiles || []).indexOf("libgstdtsdec.so") < 0;
    return lock({
      show: kind(s) === "w25" && (hd || on),
      checked: on,
      text: !on ? "Off"
        : !hd ? "On, but DTS-HD and TrueHD is off"
        : staged ? "On" : "On. It starts after Apply",
      cls: on ? (hd && staged ? "ok" : "warn") : null
    }, s.active ? "" : TURN_ON_FIRST);
  }

  /** More settings: Dolby Atmos in TrueHD without passthrough. Shown where adecswitch knows LG's
   * Dolby decoder, and while it is on so it can be turned off again. */
  function truehdAtmosView(s) {
    var on = s.truehdAtmosRequested === true;
    var known = s.truehdAtmosAvailable === true;
    var staged = (s.payloadStaleFiles || []).indexOf("libgstadecswitch.so") < 0;
    return lock({
      show: kind(s) === "w25" && (known || on),
      checked: on,
      desc: "LG's Dolby decoder plays TrueHD films, with their Atmos sound, on the TV's own speakers. " +
        "It also runs for a soundbar or receiver on Auto (Digital Sound Output). " +
        "The TrueHD settings on the Volume screen don't change it. From the next video. " +
        (/^OLED\d+C5/.test(s.model || "") && !isWebos26(s) ? "Works on a C5's speakers."
          : /^OLED\d+C6/.test(s.model || "") ? "One C6 shows Dolby Atmos with it."
          : /^OLED\d+G6/.test(s.model || "") ? "One G6 shows Dolby Atmos with it."
          : /^OLED\d+G5/.test(s.model || "") && isWebos26(s) ? "One G5 shows Dolby Atmos with it."
          : "Not tested on this TV yet. If TrueHD is silent, turn this off."),
      text: !on ? "Off"
        : !known ? "On, but not used: the app doesn't know this TV's Dolby decoder yet"
        : !staged ? "On. It starts after Apply"
        : s.truehdAtmosOutputOk ? "On" : "On, used only on the TV speakers, or a receiver with Digital Sound Output on Auto",
      cls: on ? (known && staged && s.truehdAtmosOutputOk ? "ok" : "warn") : null
    }, s.active ? "" : TURN_ON_FIRST);
  }

  /** Full-rate DTS-HD, shown while DTS-HD is picked. A CX loads its kernel module only once this is on. */
  function hbrView(s, ch, k) {
    if (ch !== "dtshd") return { show: false };
    return lock({
      show: true,
      checked: s.hd44HbrRequested === true,
      desc: "Keeps 96/24 tracks in DTS-HD and sends TrueHD to the receiver. " +
        (k === "cx" ? "On a CX, the receiver switches modes a few times at the start." : "Works on a C1."),
      text: !s.hd44HbrRequested ? "Off" : s.hd44HbrReady ? "On" : "On, waiting for the kernel module. Use Restart TV in More settings.",
      cls: s.hd44HbrRequested ? (s.hd44HbrReady ? "ok" : "warn") : null
    }, !s.kmodLoaded && k === "c1" ? "Needs the kernel module, which loads when DTS-HD is on."
      : s.hd44Ddp === false ? "This TV's LG decoder build is not on the tested list, so the receiver gets plain DTS."
      : "");
  }

  /** The TrueHD decoder switch of a C1, CX or C2/G2/CS, with DTS enabled. */
  function c1TrueHdView(s) {
    if (!s.c1TrueHdAvailable || !s.hookInstalled) return { show: false };
    return {
      show: true,
      checked: s.c1TrueHdRequested === true,
      desc: "Plays TrueHD as stereo. " + (kind(s) === "cx" ? "Works on a CX." : kind(s) === "c2" ? "Not tested on a TV yet." : "Not tested yet."),
      text: !s.c1TrueHdRequested ? "Off" : s.c1TrueHdReady ? "On" : "On, not registered yet. Use Restart TV in More settings.",
      cls: s.c1TrueHdRequested ? (s.c1TrueHdReady ? "ok" : "warn") : null
    };
  }

  /** webOS 5: LG's player finds the DTS to Dolby Digital Plus converter. */
  function eac3InUse(s) {
    return !!s && kind(s) === "cx" && s.dtsEac3Requested === true && s.dtsEac3Ready === true && choiceOf(s) === "off";
  }

  /** DTS as Dolby Digital Plus 5.1 on a Realtek webOS 5 TV, with DTS enabled. DTS or DTS-HD to the receiver takes its place. */
  function dtsEac3View(s) {
    if (kind(s) !== "cx" || !s.dtsEac3Available || !s.hookInstalled) return { show: false };
    var on = s.dtsEac3Requested === true;
    var ch = choiceOf(s);
    return lock({
      show: true,
      checked: on,
      text: !on ? "Off"
        : ch !== "off" ? "On, not used while " + (ch === "dts" ? "DTS" : "DTS-HD") + " goes to the receiver"
        : !s.dtsEac3Ready ? "On, not registered yet. Use Restart TV in More settings." : "On",
      cls: on ? (eac3InUse(s) ? "ok" : "warn") : null
    }, ch !== "off" ? "Pick Let the TV decode it first." : "");
  }

  /** Details rows for Show details: [label, value, cls]. */
  function detailRows(s) {
    var k = kind(s);
    var rows = [["Sound output", s.passthroughOutput || s.hd44Output || "Not known", null]];
    if (k === "w25") {
      var kmodWanted = s.passthroughHdRequested || s.hdmiDtsRequested;
      rows.push(["DTS-HD", !s.passthroughHdRequested ? "off"
        : s.passthroughHdReady ? "ready for eARC" : (s.passthroughHdReason || "not ready"),
        s.passthroughHdRequested ? (s.passthroughHdReady ? "ok" : "warn") : null]);
      rows.push(["Kernel module", s.kmodRefusal ? s.kmodRefusal
        : s.kmodLoaded ? "loaded (" + s.kmodKernel + ")"
        : kmodWanted ? "not loaded" + (s.kmodLoader ? ": " + s.kmodLoader : "")
        : "loads when DTS-HD is on (" + (s.kmodKernel || "unknown kernel") + ")",
        s.kmodRefusal || (kmodWanted && !s.kmodLoaded) ? "warn" : s.kmodLoaded ? "ok" : null]);
    }
    if (k === "c1") {
      rows.push(["Kernel module", s.kmodLoaded ? "loaded until restart" : "not loaded",
        s.hd44Requested && !s.kmodLoaded ? "warn" : s.kmodLoaded ? "ok" : null]);
      rows.push(["Last DTS-HD change", s.hd44Last || "None", null]);
    }
    if (k === "cx" && s.hd44Available) rows.push(["Last DTS-HD change", s.hd44Last || "None", null]);
    return rows;
  }

  /** Where the sound goes: rx (a receiver) or tv (the TV's speakers). It only guides, the app cannot move it.
   * The TV's own sound output says where it is known; with no reading, a send to a receiver implies one. */
  function listening(s) {
    // With the TV speakers and a soundbar together there is still a soundbar to set up.
    if (/^tv_speaker_external_/.test(liveOutput(s))) return "rx";
    var where = splitOutput(liveOutput(s)).where;
    if (where === "arc" || where === "optical") return "rx";
    if (where === "other") return "tv";
    return choiceOf(s) === "off" && !eac3InUse(s) ? "tv" : "rx";
  }

  /** The one-line summary on the Sound tile of the home screen. */
  function soundSummary(s) {
    var r = receiver(s);
    return r.show ? r.now.text : "";
  }

  /** The one-line summary on the Volume tile. g: {dts, truehd} gain in dB. */
  function volumeSummary(g) {
    g = g || {};
    function db(v) { return (v > 0 ? "+" : "") + (Math.round(v * 10) / 10) + " dB"; }
    var d = g.dts || 0, t = g.truehd || 0;
    if (!d && !t) return "DTS and TrueHD play at their normal level.";
    if (d === t) return "DTS and TrueHD play " + db(d) + ".";
    return "DTS " + db(d) + ", TrueHD " + db(t) + ".";
  }

  /** Not on the tested list, but the service says our files can run here. */
  function canTry(s) {
    return !!s && (s.verdict || (s.supported ? "verified" : "unverified")) === "unverified" && !!s.canForce && !s.cleaningUp;
  }

  /** The big card on the home screen. state: on, off, try, refresh, unsupported, cleaning or native.
   * canForce and the stale notes are shown by the card itself. */
  function hero(s, finishing) {
    s = s || {};
    var supported = !!s.supported;
    var verdict = s.verdict || (supported ? "verified" : "unverified");
    // Reinstalled right after a removal: the TV can't be recognised until the clean-up is done.
    if (s.cleaningUp) {
      return { state: "cleaning", title: "One moment, the TV is cleaning up",
        text: "DTS Enabler was just removed, so the TV is putting LG's own files back. It takes up to half a minute. After that you can turn DTS on here." };
    }
    if (finishing) {
      return { state: "cleaning", title: "Finishing the update",
        text: "The TV is switching to the new version. It takes up to half a minute." };
    }
    if (verdict === "native") {
      return { state: "native", title: "This TV plays DTS by itself", text: s.mkvFixShow
        ? "There is nothing to turn on for DTS. Do MKV films stutter? See More settings."
        : "There is nothing to turn on." };
    }
    // Turn on is refused unless the TV is on the tested list or the user already opted in.
    var refused = verdict !== "verified" && verdict !== "forced" && !s.active;
    // Nobody has to send a report first: a TV only gets on the list after DTS has played on it.
    if (canTry(s) && refused) {
      return { state: "try", title: "You can try DTS on this TV",
        text: (kind(s) === "c2" ? "It's still experimental on this TV." : "Nobody has tried it on this model and firmware yet.") +
          " Turn it on, play a film with DTS sound at a low volume, then send a report, also when it works. We don't need one before that." +
          (kind(s) === "c2" ? " TrueHD has its own switch in More settings." : "") };
    }
    if (!supported || refused) {
      var title = verdict === "unverified" ? "This TV hasn't been tested yet"
        : verdict === "drift" ? "DTS is paused" : verdict === "gated" ? "DTS isn't available on this TV"
        : "This TV isn't supported";
      return { state: "unsupported", title: title,
        text: verdict === "unverified" && s.canForce
          ? "Nobody has tried it on this model yet. Press Try anyway twice, play a DTS film with the volume low, then send a report either way."
          : "To keep the TV safe, DTS stays off. Send a report and your model can be added." };
    }
    if (s.soundStuck) {
      return { state: s.hookStale || s.payloadStale ? "refresh" : s.active ? "on" : "off",
        title: "The TV's sound has stopped responding",
        text: "Unplug the TV for a minute, then turn it on again. The remote's power button may not be enough." };
    }
    if (s.hookStale || s.payloadStale) {
      return { state: "refresh", title: "One more step to finish the update",
        text: "The app was updated. Press Apply so the TV uses the new version too." };
    }
    // On a UR73 only DTS plays, until Decode TrueHD is on.
    if (s.c2Own) {
      return s.active ? { state: "on", title: "DTS sound is on",
        text: (choiceOf(s) === "dd" ? "Videos with DTS sound now play: in Dolby Digital 5.1 on an optical or ARC receiver, in stereo otherwise. "
          : "Videos with DTS sound now play in stereo. DTS is quieter than Dolby. ") + "It stays on after a restart." }
        : { state: "off", title: "DTS sound is off",
          text: "Turn it on to hear videos with DTS sound, in stereo. It stays on after a restart." };
    }
    if (s.active) {
      if (verdict === "forced") {
        return { state: "on", title: "DTS and TrueHD sound is on",
          text: (kind(s) === "c2" ? "It's still experimental on this TV." : "This model and firmware aren't on our tested list yet.") +
            " Play a film with DTS sound, then press Send a report, also when it works. It stays on after a restart." };
      }
      return { state: "on", title: "DTS and TrueHD sound is on",
        text: "Videos with DTS or Dolby TrueHD sound now play with sound. It stays on after a restart." };
    }
    return { state: "off", title: "DTS and TrueHD sound is off",
      text: "Turn it on to hear videos with DTS or Dolby TrueHD sound. It stays on after a restart." };
  }

  /** The Volume settings and A/B Render: they need our decoder, A/B the staged one. */
  function volumeView(s) {
    s = s || {};
    var w25 = kind(s) === "w25";
    return {
      disabled: !w25 || !s.active,
      note: w25 && !s.active ? TURN_ON_FIRST : "",
      abDisabled: !w25 || !s.dtsPayloadStaged,
      abNote: w25 && !s.dtsPayloadStaged ? TURN_ON_FIRST : ""
    };
  }

  /** The DTS:X switch: not while another arccontroller.env is in place. dtsxText says why.
   * It shows on any TV, DTS on or not, so one that isn't on the tested list asks for a second press. */
  function dtsxView(s) {
    var tested = s.supported && (s.verdict || "verified") === "verified";
    return { disabled: !s.dtsxAvailable || !!s.dtsxForeign,
      arm: tested || s.dtsxRequested ? "" : "Press again to try it. This TV isn't on the tested list" };
  }

  /** Dolby Atmos for HDMI devices: the DTS:X hook sets the bit, so it needs that switch on.
   * Shown with the DTS:X card; while on it can always be turned off. */
  function earcMatView(s) {
    var on = s.earcMatRequested === true;
    var hooked = s.dtsxRequested === true && s.dtsxActive === true;
    var state = s.earcMatState || "";
    return {
      show: s.dtsxAvailable === true,
      checked: on,
      disabled: !on && !hooked,
      text: !on ? (hooked ? "Off" : "Off. Needs DTS:X to the receiver on")
        : !hooked ? "On, but it needs DTS:X to the receiver on"
        : state.indexOf("mat ") === 0 ? "On. HDMI devices see Dolby Atmos now"
        : state.indexOf("mat:") === 0 ? "On, but the receiver lists no TrueHD"
        : "On. Waiting for an eARC receiver",
      cls: !on ? null : hooked && state.indexOf("mat:") !== 0 ? "ok" : "warn"
    };
  }

  /** Show DTS tracks in apps. Only the factory forms w25_appdts_target in init_dts25.sh knows get a DTS form. */
  function appDtsView(s) {
    s = s || {};
    var on = s.appDtsActive === true;
    if (on && s.appDtsFactory) return { disabled: true, note: "LG already has this on for your TV, so there's nothing to change." };
    var reason = !s.active ? TURN_ON_FIRST
      : s.edidType !== "TrueHD" && s.edidType !== "ac3"
        ? "This TV reports '" + (s.edidType || "nothing") + "', which has no DTS form the app can add."
      : "";
    return { disabled: !on && !!reason, note: !on ? reason : "" };
  }

  /** Smoother MKV films: only a TV that keeps LG's own reader has it (service/lib/mkv-fix.js).
   * report: offer a report, so this TV's reader can be added. */
  function mkvFixView(s) {
    s = s || {};
    var on = s.mkvFixRequested === true;
    var reason = s.mkvFixForeign ? "Something else on this TV has already replaced the MKV reader."
      : !s.mkvFixSupported ? "This TV's MKV reader isn't one the app knows yet. Send a report and it can be added."
      : "";
    return {
      show: s.mkvFixShow === true,
      checked: on,
      disabled: !on && !!reason,
      text: !on ? "Off" : s.mkvFixActive ? "On" : "Not applied. Press the switch to turn it off",
      cls: !on ? null : s.mkvFixActive ? "ok" : "warn",
      note: !on ? reason : "",
      report: !s.mkvFixActive && !s.mkvFixSupported && !s.mkvFixForeign
    };
  }

  function whenText(at) {
    var m = /^\d+-(\d\d)-(\d\d) (\d\d:\d\d)$/.exec(at);
    return m ? +m[2] + " " + "Jan Feb Mar Apr May Jun Jul Aug Sep Oct Nov Dec".split(" ")[m[1] - 1] + ", " + m[3] : at;
  }

  /** Fix slow Wi-Fi (service/lib/wifi-check.js): shown on Wi-Fi, or while on. */
  function wifiCheckView(s) {
    s = s || {};
    var on = s.wifiCheckRequested === true, last = s.wifiCheckLast, fixed = s.wifiCheckFixed;
    var bad = !!last && (last.state === "slow" || last.state === "lost");
    var text = !on ? "Off"
      : !last ? "On. No result yet"
      : last.state === "fine" ? "On. Fine at the last check, " + whenText(last.at)
      : last.state === "slow" ? "On. Still slow after a reconnect: " + (last.after === null ? last.before : last.after) + " KB/s"
      : last.state === "lost" ? "On. The last reconnect didn't work"
      : last.state === "none" ? "On. The last check got no answer from GitHub"
      : "On";
    if (on && fixed) text += ". Reconnected " + whenText(fixed.at) + ", when it was at " + fixed.before + " KB/s";
    return { show: on || s.wifiCheckAvailable === true, checked: on, text: text, cls: !on ? null : bad ? "warn" : "ok" };
  }

  /** The Sound screen is about the TV's own player. HDMI devices have their switches elsewhere. */
  function filmsNote(s) {
    return "This is for films the TV plays itself." + (hdmiDtsView(s).show || s.dtsxAvailable === true
      ? " For players and consoles on HDMI, see Receiver extras in More settings." : "");
  }

  /** Everything the Sound screen shows. show:false hides the card. */
  function receiver(s) {
    s = s || {};
    var k = kind(s);
    if (k !== "w25" && k !== "c1" && k !== "c2" && k !== "cx") return { show: false };
    var ch = choiceOf(s);
    var out = outputOf(s);
    var cxHd = k === "cx" && !!s.hd44Available;
    var cxPt = cxHd || (k === "cx" && !!s.passthroughAvailable);
    var own = k === "c2" && !!s.c2Own;
    var available = k === "w25" || k === "c1" || cxPt || own;
    var checks = ch === "off" ? [] : readiness(s, ch, out);
    var now = nowLine(s, ch);
    var howTo = !now.first && checks.some(function (c) { return c.ok === false; }) ? HOW_TO : "";
    var rc = receiverCheck(s, ch);
    if (rc) checks.push(rc);
    var o = splitOutput(out);
    return {
      show: true,
      kind: k,
      choice: ch,
      intro: available ? "Pick one. When it works, your receiver shows the format on its display."
        : s.dtsSendAvailable ? "This TV decodes DTS itself. To send DTS to an eARC receiver, use Send DTS to the receiver under More settings."
        : "This TV decodes DTS itself. Sending DTS to a receiver isn't available on it yet.",
      tiles: k === "w25" ? w25Tiles(s, out) : k === "c1" ? c1Tiles(s) : cxPt ? cxTiles(s) : own ? ur73Tiles(s) : unavailableTiles(s),
      checks: checks,
      howTo: howTo,
      listen: listening(s),
      now: { text: now.text, cls: now.cls },
      notes: available ? ["Videos only. An audio-only DTS file can come out as loud noise.", filmsNote(s)] : [],
      multich: multichView(s),
      dtsSend: dtsSendView(s),
      rxPlaysDtshd: rxPlaysDtshdView(s),
      hdmiDts: k === "c1" ? hdmiDtsC1View(s) : hdmiDtsView(s),
      hbr: k === "c1" || cxHd ? hbrView(s, ch, k) : { show: false },
      c1TrueHd: c1TrueHdView(s),
      dtsEac3: dtsEac3View(s),
      routeLog: k === "w25",
      details: detailRows(s),
      // The test plays DTS and TrueHD clips, which nothing of ours decodes or sends while it is off.
      test: { disabled: !dtsOn(s) },
      outputKnown: !!o.where
    };
  }

  /** The service calls that move the receiver from its current choice to `to`, in order.
   * arm is the label for a second press, for steps that load a kernel module. */
  function planChoice(s, to) {
    s = s || {};
    var k = kind(s);
    var ch = choiceOf(s);
    if (to === ch) return { steps: [], arm: "" };
    if (k === "w25") {
      if (to === "off") return { steps: [{ method: "setPassthrough", params: { enabled: false, hd: false } }], arm: "" };
      if (to === "dts") {
        var w26 = isWebos26(s);
        return { steps: [{ method: "setPassthrough", params: w26 ? { enabled: true, hd: false, tryPlainDts: true } : { enabled: true, hd: false } }],
          arm: w26 ? TURNED_DOWN : "" };
      }
      if (to === "dtshd") {
        var hdOn = { method: "setPassthrough", params: { enabled: true, hd: true } };
        if (s.kmodCanTry) hdOn.params.tryUnverified = true;
        if (s.passthroughSinkOk === false) hdOn.params.tryUntestedSink = true;
        // The DTS-HD call reads the sound output, which only the passthrough watcher writes.
        return { steps: s.passthroughRequested ? [hdOn] : [{ method: "setPassthrough", params: { enabled: true } }, hdOn],
          arm: s.kmodCanTry ? "Press again to load it on a TV nobody has tested"
            : s.passthroughSinkOk === false ? "Press again to try it on a TV nobody has tested"
            : otherMode(s) ? "Press again if it's on Pass Through. Start with the volume low" : "" };
      }
    }
    if (k === "cx") {
      var tryCx = s.hd44Match === false;
      if (to === "dtshd" && s.hd44Available) {
        return { steps: [{ method: "setHd44Passthrough", params: tryCx ? { enabled: true, tryUntested: true } : { enabled: true } }],
          arm: tryCx ? "Press again to try it on a TV nobody has tested" : "" };
      }
      if ((to === "dts" && s.passthroughAvailable) || (to === "off" && ch === "dts")) {
        return { steps: [{ method: "setPassthrough", params: { enabled: to === "dts" } }], arm: "" };
      }
      return { steps: to === "off" && s.hd44Requested ? [{ method: "setHd44Passthrough", params: { enabled: false } }] : [], arm: "" };
    }
    if (k === "c1") {
      var steps = [];
      if (to === "dtshd") {
        var untested = s.hd44Match === false;
        return { steps: [{ method: "setHd44Passthrough", params: untested ? { enabled: true, tryUntested: true } : { enabled: true } }],
          arm: untested ? "Press again to try it. The kernel module stays until restart"
            : "Press again: the kernel module stays until restart" };
      }
      if (s.hd44Requested) steps.push({ method: "setHd44Passthrough", params: { enabled: false } });
      if (to === "dts" && (!s.passthroughRequested || ch === "dd")) steps.push({ method: "setPassthrough", params: { enabled: true } });
      if (to === "dd" && isLm21u(s)) steps.push({ method: "setPassthrough", params: { enabled: true, dolbyDigital: true } });
      if (to === "off" && s.passthroughRequested) steps.push({ method: "setPassthrough", params: { enabled: false } });
      return { steps: steps, arm: to === "dts" && isLm21u(s) ? TURNED_DOWN : "" };
    }
    if (k === "c2" && s.c2Own && (to === "dd" || to === "off")) {
      return { steps: [{ method: "setPassthrough", params: to === "dd" ? { enabled: true, dolbyDigital: true } : { enabled: false } }], arm: "" };
    }
    return { steps: [], arm: "" };
  }

  /* ------------------------------------------------------------------ */
  /* Guided test                                                         */
  /* ------------------------------------------------------------------ */

  var DISPLAY = [
    { id: "dtshd", title: "DTS-HD", desc: "MA, HI RES or Master Audio" },
    { id: "dts", title: "DTS", desc: "Just DTS" },
    { id: "dd", title: "Dolby Digital", desc: "Dolby Audio, Dolby D or DD" },
    { id: "truehd", title: "Dolby TrueHD", desc: "TrueHD or Atmos" },
    { id: "pcm", title: "PCM or Multi Ch", desc: "The TV decoded it" },
    { id: "blank", title: "Blank display", desc: "Sound plays, nothing shown" },
    { id: "silent", title: "No sound", desc: "" },
    { id: "noise", title: "Noise or crackling", desc: "" },
    { id: "tv", title: "TV speakers", desc: "I hear it from the TV" }
  ];
  var SKIP = [
    { id: "yes", title: "Yes, every time", after: "came back every time" },
    { id: "silent", title: "No, it stayed silent", after: "stayed silent after a jump" },
    { id: "late", title: "It came back late", after: "came back late after a jump" }
  ];
  /** The test clips. TrueHD goes to a receiver only on webOS 25. */
  var CODECS = [
    { id: "dts", name: "DTS", clip: "DTS-HD 5.1" },
    { id: "truehd", name: "TrueHD", clip: "Dolby TrueHD 5.1" }
  ];
  /** The DTS:X switch's "Right now" line and its colour: [text, cls]. */
  function dtsxText(s) {
    if (s.dtsxForeign) return ["Off. This TV's arccontroller.env isn't the app's, so it's left alone", "warn"];
    if (s.dtsxRequested && !s.dtsxActive) return ["Not applied. Press Turn on again", "warn"];
    if (!s.dtsxRequested && s.dtsxActive) return ["Still on. Press Turn off again", "warn"];
    if (!s.dtsxRequested) return ["Off", null];
    var state = s.dtsxState || "";
    if (state.indexOf("dtsx") === 0) return ["On. The receiver lists DTS:X now", "ok"];
    if (state.indexOf("off:") === 0) {
      return s.rxPlaysDtshd ? ["On, but the receiver lists no DTS-HD, so there is no DTS:X bit to set. DTS-HD still goes to it", "warn"]
        : ["On, but the receiver lists no DTS-HD, so this adds no DTS:X bit", "warn"];
    }
    return ["On. Waiting for an eARC receiver", "ok"];
  }

  function codecsFor(s) { return kind(s) === "w25" ? CODECS : CODECS.slice(0, 1); }
  /** A C1 or CX with Decode TrueHD registered: the TrueHD sample is the only clip it plays. */
  function thdSampleOnly(s) { return (kind(s) === "c1" || kind(s) === "cx") && s.c1TrueHdReady === true; }
  /** Can this TV play the TrueHD sample: webOS 25, or a set with Decode TrueHD registered. */
  function canPlayThd(s) { return s.profile === W25 || s.c1TrueHdReady === true; }
  function codecOf(id) { return id === "truehd" ? CODECS[1] : CODECS[0]; }

  function choiceLabel(s, ch) {
    var k = kind(s);
    var base = ch === "dtshd" ? (k === "w25" ? "DTS-HD and TrueHD to the receiver" : "DTS-HD to the receiver")
      : ch === "dts" ? "DTS to the receiver" : ch === "dd" ? "DTS to the receiver as Dolby Digital 5.1"
      : eac3InUse(s) ? "DTS to the receiver as Dolby Digital Plus 5.1" : "Nothing. The TV decodes it";
    return s.multichRequested ? base + ", decoded sound as 5.1 PCM" : base;
  }

  /** What the guided test checks, for the pill at the top of its screen. where: rx or tv, as in listening(). */
  function testingLabel(s, where) {
    if (where === "tv") return "Testing: " + (kind(s) === "w25" ? "DTS and TrueHD" : "DTS") + " on the TV speakers";
    var ch = choiceOf(s);
    if (kind(s) === "c2" && s.dtsSendRequested) return "Testing: DTS to the receiver";
    if (ch === "off" && !eac3InUse(s)) return "Testing: the TV decodes it, so the receiver should show PCM";
    return "Testing: " + choiceLabel(s, ch);
  }

  /** What the receiver should show for the test clip (codec dts or truehd) with the current choice.
   * On the TV speakers nothing is sent, so the TV plays it whatever the choice. */
  function testExpected(s, codec, where) {
    if (where === "tv") return "tv";
    var ch = choiceOf(s);
    if (codec === "dts" && kind(s) === "c2" && s.dtsSendRequested) return "dts";
    if (codec === "truehd") return kind(s) === "w25" && ch === "dtshd" ? "truehd" : "pcm";
    if (eac3InUse(s)) return "dd";
    if (ch === "dtshd") return kind(s) !== "w25" || !s.decodeDtsRequested ? "dtshd" : plainDtsInstead(s) ? "dts" : "pcm";
    return ch === "dts" || ch === "dd" ? ch : "pcm";
  }

  function titleOf(list, id) {
    for (var i = 0; i < list.length; i++) if (list[i].id === id) return list[i].title;
    return "";
  }

  /** The result screen for the two answers. ok:true means nothing to report. */
  function testVerdict(s, display, skip, codec, where) {
    var want = testExpected(s, codec, where);
    var speakers = where === "tv";
    var name = codecOf(codec).name;
    var match = display === want || (want === "pcm" && display === "tv");
    // Some soundbars show only Atmos and DTS-MA, so a blank display can't tell what arrived.
    var blank = display === "blank";
    if (match && skip === "yes") {
      return { ok: true, title: "It works",
        text: (display === "tv" ? "The TV plays " + name : "Your receiver gets " + titleOf(DISPLAY, display)) +
          ", and the sound comes back after skipping. Nothing else to do.",
        hint: "Still no DTS in an app? Plex, Jellyfin and Emby have to play the film directly, without converting it. " +
          "Kodi converts DTS-HD and TrueHD itself." };
    }
    if (blank && skip === "yes") {
      return { ok: false, title: "The display didn't say what arrived",
        text: "Play a " + (codec === "truehd" ? "TrueHD Atmos" : "DTS-HD MA or DTS:X") +
          " file from USB in the Media Player and check the display there." };
    }
    if (match || blank) {
      return { ok: false, title: "It plays, but skipping breaks the sound",
        text: skip === "late" ? "The sound came back late after skipping. A report helps us fix it."
          : "The sound stopped after skipping and stayed off. A report helps us fix it." };
    }
    if (display === "noise" && speakers) {
      return { ok: false, title: "The TV played noise", text: "Turn the volume down. A report helps us fix it." };
    }
    if (display === "noise") {
      return { ok: false, title: "The receiver got sound it couldn't read",
        text: "Turn the receiver down and pick Let the TV decode it. A report helps us fix it." };
    }
    if (display === "silent" && speakers) {
      return { ok: false, title: "No sound",
        text: "Check that the TV isn't muted and plays through its own speakers, then test again. If it stays silent, a report helps us fix it." };
    }
    if (display === "silent") {
      return { ok: false, title: "No sound",
        text: "Check that the receiver is on and is the TV's sound output, then test again. If it stays silent, a report helps us fix it." };
    }
    if (display === "tv") {
      return { ok: false, title: "The sound came from the TV",
        text: "Set the TV's sound output to your receiver, then test again." };
    }
    if (display === "pcm") {
      return { ok: false, title: "The TV decoded it instead",
        text: name + " didn't reach the receiver. Check the two settings on the Sound screen, then test again." };
    }
    if (want === "dtshd" && display === "dts") {
      if (onPlainArc(s)) return { ok: false, title: "The receiver got plain DTS", text: NEEDS_EARC };
      return { ok: false, title: "It may be DTS-HD",
        text: "Your receiver shows DTS. Many soundbars show that for DTS-HD too. Play a DTS:X film: if it shows DTS:X, DTS-HD arrives." };
    }
    return { ok: false, title: "Not what we expected",
      text: "The receiver should show " + titleOf(DISPLAY, want) + ". A report helps us fix it." };
  }

  /* ------------------------------------------------------------------ */
  /* Report                                                              */
  /* ------------------------------------------------------------------ */

  /** One test's answers in a report row: what the receiver showed and what skipping did. */
  function testRow(s, c, t) {
    if (!t || !t.display) return [c.name + " test", "Not tested", null];
    var shown = titleOf(DISPLAY, t.display);
    for (var i = 0; i < SKIP.length; i++) if (SKIP[i].id === t.skip) shown += ", " + SKIP[i].after;
    return [c.name + " test", shown, t.ok ? "ok" : "warn"];
  }

  /** The rows of the Report screen. extra: {kernel, appVersion, log, tests: {dts, truehd}},
   *  each test {display, skip, at, ok}. */
  function reportRows(s, extra) {
    s = s || {};
    extra = extra || {};
    var tests = extra.tests || {};
    var rows = [
      ["Sending", choiceLabel(s, choiceOf(s)), null],
      ["Sound output", outputLabel(outputOf(s)), null]
    ];
    // Testers' reports must say when DTS-HD runs past a tested list.
    if (s.passthroughSinkForced) rows.push(["Tried anyway", "DTS-HD on an untested LG audio sink build", "warn"]);
    if (s.plainDtsForced) rows.push(["Tried anyway", "Plain DTS on webOS 26", "warn"]);
    if (s.hd44Forced) rows.push(["Tried anyway", "DTS-HD on untested LG audio libraries", "warn"]);
    var at = "";
    codecsFor(s).forEach(function (c) {
      rows.push(testRow(s, c, tests[c.id]));
      if (tests[c.id] && tests[c.id].at) at = tests[c.id].at;
    });
    rows.push(["Tested", at || "Not tested", null]);
    return {
      tv: [
        ["Model", s.model || "unknown", null],
        ["Firmware", s.firmwareVersion || "unknown", null],
        ["webOS", s.webosVersion || "unknown", null],
        ["Kernel", extra.kernel || "unknown", null],
        ["App", extra.appVersion || "unknown", null],
        s.verdict === "native" ? ["DTS patch", "Not needed, this TV plays DTS by itself", "ok"]
          : ["DTS patch", s.active ? "On" : "Off", s.active ? "ok" : "off"]
      ],
      what: rows,
      log: extra.log || "No log lines yet."
    };
  }

  /** The Report screen as plain text, for the top of the full report. */
  function reportText(rep) {
    var out = [];
    rep.tv.concat(rep.what).forEach(function (r) { out.push(r[0] + ": " + r[1]); });
    out.push("", "Last log lines:", rep.log);
    return out.join("\n");
  }

  var api = {
    kind: kind,
    choiceOf: choiceOf,
    outputLabel: outputLabel,
    testedRows: testedRows,
    receiver: receiver,
    hero: hero,
    listening: listening,
    soundSummary: soundSummary,
    volumeSummary: volumeSummary,
    planChoice: planChoice,
    choiceLabel: choiceLabel,
    testingLabel: testingLabel,
    testExpected: testExpected,
    testVerdict: testVerdict,
    reportRows: reportRows,
    reportText: reportText,
    codecsFor: codecsFor,
    thdSampleOnly: thdSampleOnly,
    canPlayThd: canPlayThd,
    dtsxText: dtsxText,
    dtsxView: dtsxView,
    earcMatView: earcMatView,
    appDtsView: appDtsView,
    volumeView: volumeView,
    dvL5FullView: dvL5FullView,
    dvHdr10View: dvHdr10View,
    dvFelView: dvFelView,
    httpsFastView: httpsFastView,
    mkvFixView: mkvFixView,
    wifiCheckView: wifiCheckView,
    canTry: canTry,
    truehdNativeView: truehdNativeView,
    truehdAtmosView: truehdAtmosView,
    arcSeen: arcSeen,
    isWebos26: isWebos26,
    DISPLAY: DISPLAY,
    SKIP: SKIP
  };
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.DtsView = api;
})(this);
