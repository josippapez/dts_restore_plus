/* DTS Enabler - the "tested on this model" rows and the Sound-to-your-receiver card.
 * Part of the frontend controller (see core.js); plain script, shares globals with its siblings. */

"use strict";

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
var receiverBusy = false;

var listenPick = "";   // the user's own pick of where they listen; it only guides

function renderReceiver(s) {
  var r = V.receiver(s);
  armedChoice = "";
  $("cardReceiver").hidden = $("rxPanel").hidden = true;
  if (!r.show) {
    ["rxMultichRow", "rxDtsSendRow", "rxHdmiDtsRow", "rxPlaysDtshdRow", "rxHbrRow", "rxEac3Row", "rxTrueHdRow"].forEach(function (id) { $(id).hidden = true; });
    renderExtras();
    return;
  }
  var where = listenPick || r.listen;
  $("listenTv").setAttribute("aria-checked", where === "tv" ? "true" : "false");
  $("listenRx").setAttribute("aria-checked", where === "rx" ? "true" : "false");
  // On the TV's speakers there is nothing to send: only the explanation and Report a problem.
  $("listenTvText").hidden = $("listenTvActions").hidden = where !== "tv";
  $("cardReceiver").hidden = $("rxPanel").hidden = where === "tv";
  $("rxIntro").textContent = r.intro;
  // Dolby Digital takes DTS-HD's place on a TV with the LM21U chip.
  ["dd", "dtshd"].forEach(function (id) {
    $("rxTile-" + id).hidden = !r.tiles.some(function (t) { return t.id === id; });
  });
  r.tiles.forEach(function (t) {
    var b = $("rxTile-" + t.id);
    b.disabled = t.disabled || receiverBusy;
    b.setAttribute("aria-checked", t.id === r.choice ? "true" : "false");
    $("rxTitle-" + t.id).textContent = t.title;
    $("rxDesc-" + t.id).textContent = t.desc;
    var badge = $("rxBadge-" + t.id);
    if (badge) badge.hidden = !t.badge;
    var note = $("rxNote-" + t.id);
    note.textContent = t.note;
    note.hidden = !t.note;
    note.className = "tile__note" + (t.noteKind === "warn" ? " tile__note--warn" : "");
  });
  var now = $("rxNow");
  now.textContent = "Right now: " + r.now.text;
  now.className = "rx-now" + (r.now.cls ? " val--" + r.now.cls : "");
  // The line above says why: DTS is off.
  $("btnRxTest").disabled = r.test.disabled;
  $("rxChecks").hidden = !r.checks.length;
  for (var i = 1; i <= 3; i++) {
    var c = r.checks[i - 1];
    $("rxCheckRow" + i).hidden = !c;
    if (!c) continue;
    $("rxCheckIcon" + i).className = "icon icon--" + (c.ok === true ? "ok" : c.ok === false ? "warn" : "unknown");
    $("rxCheckLabel" + i).textContent = c.label;
    $("rxCheckValue" + i).textContent = c.value;
  }
  $("rxHowTo").textContent = r.howTo;
  $("rxHowTo").hidden = !r.howTo;
  $("rxMultichRow").hidden = !r.multich.show;
  if (r.multich.show) {
    setSwitch("multich", r.multich.checked, r.multich.disabled || receiverBusy);
    $("sMultichDesc").textContent = r.multich.desc;
    setSwitchState("sMultich", r.multich.text, r.multich.cls, r.multich.note);
  }
  $("rxDtsSendRow").hidden = !r.dtsSend.show;
  if (r.dtsSend.show) {
    setSwitch("dtsSend", r.dtsSend.checked, r.dtsSend.disabled || receiverBusy);
    setSwitchState("sDtsSend", r.dtsSend.text, r.dtsSend.cls, r.dtsSend.note);
  }
  $("rxHdmiDtsRow").hidden = !r.hdmiDts.show;
  if (r.hdmiDts.show) {
    setSwitch("hdmiDts", r.hdmiDts.checked, r.hdmiDts.disabled || receiverBusy);
    $("sHdmiDtsDesc").textContent = r.hdmiDts.desc;
    renderHdmiDtsInputs(r.hdmiDts);
    setSwitchState("sHdmiDts", r.hdmiDts.text, r.hdmiDts.cls, r.hdmiDts.note);
  }
  $("rxHdmiHoldRow").hidden = !r.hdmiHold.show;
  if (r.hdmiHold.show) {
    setSwitch("hdmiHold", r.hdmiHold.checked, r.hdmiHold.disabled || receiverBusy);
    setSwitchState("sHdmiHold", r.hdmiHold.text, r.hdmiHold.cls, r.hdmiHold.note);
  }
  $("rxPlaysDtshdRow").hidden = !r.rxPlaysDtshd.show;
  if (r.rxPlaysDtshd.show) {
    setSwitch("rxPlaysDtshd", r.rxPlaysDtshd.checked, r.rxPlaysDtshd.disabled || receiverBusy);
    setSwitchState("sRxPlaysDtshd", r.rxPlaysDtshd.text, r.rxPlaysDtshd.cls, r.rxPlaysDtshd.note);
  }
  $("rxHbrRow").hidden = !r.hbr.show;
  if (r.hbr.show) {
    setSwitch("hbr", r.hbr.checked, r.hbr.disabled || receiverBusy);
    $("sHbrDesc").textContent = r.hbr.desc;
    setSwitchState("sHbr", r.hbr.text, r.hbr.cls, r.hbr.note);
  }
  $("rxEac3Row").hidden = !r.dtsEac3.show;
  if (r.dtsEac3.show) {
    setSwitch("dtsEac3", r.dtsEac3.checked, r.dtsEac3.disabled || receiverBusy);
    setSwitchState("sDtsEac3", r.dtsEac3.text, r.dtsEac3.cls, r.dtsEac3.note);
  }
  $("rxTrueHdRow").hidden = !r.c1TrueHd.show;
  if (r.c1TrueHd.show) {
    setSwitch("c1TrueHd", r.c1TrueHd.checked, receiverBusy);
    $("sC1TrueHdDesc").textContent = r.c1TrueHd.desc;
    setSwitchState("sC1TrueHd", r.c1TrueHd.text, r.c1TrueHd.cls);
  }
  renderExtras();
  $("rxNotes").textContent = r.notes.join(" ");
  $("rxNotes").hidden = !r.notes.length;
  $("btnRouteLog").hidden = !r.routeLog;
  renderRows("rxDetails", r.details);
}

// Receiver extras only has a card while one of its switches does.
// No empty half on More settings: one card left takes the whole width.
function layoutSettings() {
  var body = document.querySelector(".screen__body--settings");
  if (!body) return;
  var shown = 0;
  for (var i = 0; i < body.children.length; i++) if (!body.children[i].hidden) shown++;
  body.className = body.className.replace(/ ?screen__body--one/, "") + (shown < 2 ? " screen__body--one" : "");
}

function renderExtras() {
  var any = ["rxMultichRow", "rxDtsSendRow", "rxHdmiDtsRow", "cardDtsx", "rxHbrRow", "rxEac3Row", "rxTrueHdRow"].some(function (id) { return !$(id).hidden; });
  $("cardExtras").hidden = !any;
  layoutSettings();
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

// A C1 plays DTS from one HDMI input. While the switch is off this is only the pick for the next press.
var hdmiDtsPick = 1;

function renderHdmiDtsInputs(v) {
  $("hdmiDtsInputs").hidden = v.input === undefined || v.disabled;
  if (v.checked && v.input) hdmiDtsPick = v.input;
  for (var i = 1; i <= 4; i++) {
    $("hdmiDtsIn" + i).setAttribute("aria-checked", i === hdmiDtsPick ? "true" : "false");
    $("hdmiDtsIn" + i).disabled = receiverBusy;
  }
}

function pickHdmiDtsInput(input) {
  var v = V.receiver(lastStatus).hdmiDts;
  if (receiverBusy || (v.checked && input === v.input)) return;
  hdmiDtsPick = input;
  if (v.checked) doHdmiDts(true);
  else renderHdmiDtsInputs(v);
}

function doHdmiDts(on) {
  if (V.kind(lastStatus) === "c1") {
    runPlan([{ method: "setHdmiDts", params: on ? { enabled: true, input: hdmiDtsPick } : { enabled: false } }],
      on ? "Offering DTS on HDMI " + hdmiDtsPick + "…" : "Turning off DTS from HDMI devices…");
    return;
  }
  var arm = on ? V.receiver(lastStatus).hdmiDts.arm : "";
  if (arm && armedChoice !== "hdmiDts") {
    armedChoice = "hdmiDts";
    setSwitchState("sHdmiDts", arm, "warn");
    return;
  }
  armedChoice = "";
  var params = { enabled: on };
  if (arm && lastStatus.kmodCanTry) params.tryUnverified = true;
  var steps = [{ method: "setHdmiDts", params: params }];
  // LG's HDMI service refuses DTS without it. Off leaves it on, the user may want it for apps.
  if (on && !lastStatus.appDtsActive) steps.unshift({ method: "setAppDts", params: { enabled: true } });
  runPlan(steps,
    on ? "Offering DTS to HDMI devices…" : "Turning off DTS from HDMI devices…");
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
  finishUpdate().then(function (ok) {
    if (ok) runPlan(plan.steps, to === "off" ? "Turning it off…" : "Switching to " + $("rxTitle-" + to).textContent + "…");
  });
}
