/* DTS Enabler - screen navigation, the test and report screens, self-test, play-by-ear.
 * Part of the frontend controller (see core.js); plain script, shares globals with its siblings. */

"use strict";

/* ---------------------------------------------------------------------- */
/* Test and report screens                                                */
/* ---------------------------------------------------------------------- */

var currentScreen = "";     // "" (home), "sound", "test", "volume", "settings", "report", "news" or "testVersions"
var trail = [];             // where Back goes: [{screen, opener}], opener gets the focus back
var currentFocus = null;
var testRun = null;         // {step, codec, display, skip, where}
var lastAnswers = {};       // the last finished test of each codec, for the report
var jumpTimer = null;
var playAsk = 0;            // counts Play presses, and leaving the screen: only the last one may play
var SCREENS = { sound: "screenSound", test: "screenTest", volume: "screenVolume", settings: "screenSettings", report: "screenReport", news: "screenNews",
  testVersions: "screenTestVersions" };

function showScreen(name) {
  currentScreen = name;
  $("home").hidden = !!name;
  Object.keys(SCREENS).forEach(function (n) { $(SCREENS[n]).hidden = n !== name; });
  hideClipNote();
  if (name !== "test") stopTestVideo();
}

// Opening a screen remembers the button that did it, so Back can put the focus there again.
function openScreen(name, opener) {
  if (currentScreen !== name) trail.push({ screen: currentScreen, opener: opener || currentFocus });
  showScreen(name);
}

function goBack() {
  var t = trail.pop();
  if (!t) return;
  showScreen(t.screen);
  setFocus(t.opener || homeStart());
}

function goHome() {
  var first = trail[0];
  trail = [];
  showScreen("");
  setFocus(first && first.opener || homeStart());
}

// The first button the home card offers: what most people open the app for.
function homeStart() {
  var ids = ["btnCheck", "btnEnable", "btnForce", "btnVerdict", "tileSound", "tileVolume", "tileMore"];
  for (var i = 0; i < ids.length; i++) {
    var b = $(ids[i]);
    if (!b.hidden && !b.disabled) return b;
  }
  return $("tileMore");
}

function titleIn(list, id) {
  for (var i = 0; i < list.length; i++) if (list[i].id === id) return list[i].title;
  return "";
}

function stopTestVideo() {
  playAsk++;
  if (jumpTimer) { clearTimeout(jumpTimer); jumpTimer = null; }
  var v = $("tVideo");
  v.pause();
  v.removeAttribute("src");
  v.load();
}

// The guided test needs a way to send sound to a receiver. Every TV with a patch gets the self-test.
// It asks about the receiver or the TV speakers, whichever Where do you listen picks.
function openTest(opener) {
  var k = V.kind(lastStatus);
  var guided = k === "w25" || k === "c1";
  var where = guided ? listenPick || V.receiver(lastStatus).listen : "";
  var tv = where === "tv";
  testRun = { step: 1, codec: "", display: "", skip: "", where: where };
  var canTest = k === "w25" || k === "c2";
  var entering = currentScreen !== "test";
  $("tTesting").hidden = !guided;
  $("tTesting").textContent = V.testingLabel(lastStatus, where);
  var both = V.codecsFor(lastStatus).length > 1;
  $("btnTPlayThd").hidden = !both;
  $("tPlayText").textContent = (both ? "A 4-second DTS-HD 5.1 or Dolby TrueHD 5.1 clip that repeats. Test one, then the other." +
      " The TrueHD clip is a steady chord over a black picture."
    : "A 4-second DTS-HD 5.1 clip that repeats.") + (tv ? " Keep the volume low." : " Turn the receiver on first, and keep the volume low.");
  $("tStepText2").textContent = tv ? "Listen" : "Look at the receiver";
  $("tAsk").textContent = tv ? "What do you hear?" : "What does your receiver show?";
  $("tAskLead").textContent = tv ? "Listen to the TV speakers." : "Look at the receiver or soundbar, not the TV.";
  $("tDispTitle-tv").textContent = tv ? "Clear sound" : "TV speakers";
  $("tDispDesc-tv").textContent = tv ? "From the TV speakers" : "I hear it from the TV";
  $("tDisp-tv").style.order = tv ? "-1" : "";
  $("tAnsDisplayLabel").textContent = tv ? "You heard" : "Receiver showed";
  $("tGuided").hidden = !guided;
  $("tSteps").hidden = !guided;
  $("tAnswers").hidden = !guided;
  $("tNoReceiver").hidden = guided || k === "cx";
  $("tThdOnly").hidden = k !== "cx";
  $("tAuto").hidden = !canTest;
  openScreen("test", opener);
  if (!canTest) { clipsOpen(true); }
  renderTest();
  setFocus(guided ? $("btnTPlay") : $("btnClips"));
  // Checked automatically: the self-test runs when the screen opens, not again on Test again.
  if (entering && canTest) runSelfTest(true);
}

function clipsOpen(on) {
  $("clipsBody").hidden = !on;
  $("btnClips").setAttribute("aria-expanded", on ? "true" : "false");
}

function renderTest() {
  var step = testRun.step;
  for (var i = 1; i <= 4; i++) {
    $("tStep" + i).hidden = i !== step;
    $("tStepItem" + i).className = i < step ? "is-done" : i === step ? "is-current" : "";
  }
  $("tVideo").hidden = step === 4 || step === 1;
  $("tAnsDisplay").textContent = titleIn(V.DISPLAY, testRun.display) || "Not answered yet";
  $("tAnsSkip").textContent = titleIn(V.SKIP, testRun.skip) || (step === 4 ? "Not tested" : "Not answered yet");
  if (step === 4) {
    var r = V.testVerdict(lastStatus, testRun.display, testRun.skip, testRun.codec, testRun.where);
    $("tResultTitle").textContent = r.title;
    $("tResultTitle").className = "question " + (r.ok ? "val--ok" : "val--warn");
    $("tResultText").textContent = r.text;
    $("tResultHint").textContent = r.hint || "";
    $("tResultHint").hidden = !r.hint;
    // Nothing to report when it works, except on a TV that isn't on the tested list yet.
    $("btnTReport").hidden = r.ok && lastStatus.verdict !== "forced";
    $("btnTAgain").className = "btn focusable" + (r.ok ? "" : " btn--primary");
    $("btnTHome").className = "btn focusable" + (r.ok ? " btn--primary" : "");
    setFocus(r.ok ? $("btnTHome") : $("btnTAgain"));
  }
}

// codec: "dts" or "truehd". The answers list only what that clip can show, and on the TV speakers only what you hear.
function testPlay(codec) {
  playClip(codec === "truehd" ? "truehd" : "mp4", function (src) { showTestClip(codec, src); });
}

function showTestClip(codec, src) {
  testRun.codec = codec;
  var tv = testRun.where === "tv";
  var dd = V.testExpected(lastStatus, codec, testRun.where) === "dd";
  V.DISPLAY.forEach(function (d) {
    $("tDisp-" + d.id).hidden = tv ? !/^(tv|silent|noise)$/.test(d.id)
      : d.id === "dd" ? !dd : codec === "truehd" ? d.id === "dtshd" || d.id === "dts" : d.id === "truehd";
  });
  $("tAskLead").textContent = (tv ? "Listen to the TV speakers." : "Look at the receiver or soundbar, not the TV.") +
    (codec === "truehd" ? " This clip is a steady tone over a black picture." : "");
  var v = $("tVideo");
  v.src = src;
  var p = v.play();
  if (p && typeof p.catch === "function") {
    p.catch(function () {
      toast("The in-app player couldn't play the sample. Try a file from USB in the Media Player.", "err");
    });
  }
  testRun.step = 2;
  renderTest();
  setFocus($(tv ? "tDisp-tv" : codec === "truehd" ? "tDisp-truehd" : dd ? "tDisp-dd" : "tDisp-dtshd"));
}

function finishTest() {
  testRun.step = 4;
  lastAnswers[testRun.codec] = { display: testRun.display, skip: testRun.skip, at: new Date().toLocaleString(),
    ok: V.testVerdict(lastStatus, testRun.display, testRun.skip, testRun.codec, testRun.where).ok };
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

/* What's new. The home screen offers it after an update until it is opened; More settings
 * always has it. This TV's storage keeps the version it was last opened on. */
var NEWS_KEY = "dtsenabler.newsSeen";
var appVersion = "";        // from appinfo.json, "" until it is read

function newsSeen(set) {
  try {
    if (set) window.localStorage.setItem(NEWS_KEY, set);
    return window.localStorage.getItem(NEWS_KEY) || "";
  } catch (e) { return set || ""; }
}

// Without a saved version, a status saved earlier or DTS being on tells an update from a first
// install, where nothing is new.
var usedBefore = false;
function renderNewsButton() {
  if (!appVersion || !statusLive) return;
  var seen = newsSeen();
  if (!seen && !usedBefore && !/^(on|refresh)$/.test(V.hero(lastStatus).state)) seen = newsSeen(appVersion);
  // Always there to read again, in colour while it has something the user hasn't opened.
  $("btnNews").hidden = !window.DtsNews.forTv(V.kind(lastStatus), appVersion).length;
  $("btnNews").classList.toggle("pill--new", window.DtsNews.hasNew(V.kind(lastStatus), appVersion, seen));
}

function openNews(opener) {
  openScreen("news", opener);
  newsSeen(appVersion);
  $("btnNews").classList.remove("pill--new");
  var list = $("newsList");
  list.textContent = "";
  window.DtsNews.forTv(V.kind(lastStatus), appVersion).forEach(function (n) {
    var card = document.createElement("section");
    // The remote goes from version to version, and the screen follows it.
    card.className = "card focusable";
    card.tabIndex = -1;
    card.setAttribute("data-nav", "");
    card.setAttribute("aria-label", "Version " + n.version);
    wirePointerFocus(card);
    var h = document.createElement("h2");
    h.className = "h-card";
    h.textContent = "Version " + n.version;
    card.appendChild(h);
    window.DtsNews.groups(n.items).forEach(function (g) {
      var title = document.createElement("h3");
      title.className = "news__type";
      title.textContent = g.title;
      var ul = document.createElement("ul");
      ul.className = "news";
      g.items.forEach(function (i) {
        var li = document.createElement("li");
        li.textContent = i.text;
        ul.appendChild(li);
      });
      card.appendChild(title);
      card.appendChild(ul);
    });
    list.appendChild(card);
  });
  setFocus(list.children[0] || $("btnNewsBack"));
}

/* Test versions: builds somebody has to try before their change goes into a release. The service
 * reads them from GitHub, and installs the picked one the way it installs an update. */
function openTestVersions(opener) {
  openScreen("testVersions", opener);
  setFocus($("btnTestVersionsBack"));
  if (updatePoll) return;   // one is installing: keep its progress
  $("testVersionsList").textContent = "";
  $("testVersionsLine").textContent = "Looking for test versions…";
  callService("testVersions", {}).then(function (r) {
    var kind = V.kind(lastStatus);
    renderTestVersions((r.items || []).filter(function (t) { return t.tvs.indexOf(kind) >= 0; }));
  }, function (e) {
    $("testVersionsLine").textContent = "Couldn't get the list. Check that the TV is online, then open this screen again. (" + errText(e) + ")";
  });
}

function renderTestVersions(items) {
  var list = $("testVersionsList");
  list.textContent = "";
  $("testVersionsLine").textContent = items.length ? "" : "There's no test version for this TV right now.";
  var buttons = items.map(function (t) {
    var card = document.createElement("section");
    card.className = "card";
    var h = document.createElement("h2");
    h.className = "h-card";
    h.textContent = t.title;
    var p = document.createElement("p");
    p.className = "lead";
    p.textContent = t.text;
    var row = document.createElement("div");
    row.className = "row";
    var b = document.createElement("button");
    b.className = "btn btn--sm focusable";
    b.setAttribute("data-nav", "");
    b.textContent = t.installed ? t.version + " is installed" : "Install " + t.version;
    b.setAttribute("aria-label", b.textContent + ": " + t.title);
    wirePointerFocus(b);
    if (!t.installed) b.addEventListener("click", function () {
      buttons.forEach(function (x) { x.disabled = true; });
      setFocus($("btnTestVersionsBack"));
      startUpdate("installTestVersion", t, $("testVersionsLine"), function () {
        buttons.forEach(function (x) { x.disabled = false; });
      });
    });
    row.appendChild(b);
    [h, p, row].forEach(function (el) { card.appendChild(el); });
    list.appendChild(card);
    return b;
  });
  if (currentScreen === "testVersions" && buttons.length) setFocus(buttons[0]);
}

var lastReport = null;      // the rows on the Report screen, for the top of the full report
function renderReport(kernel, appVersion, log) {
  var rep = lastReport = V.reportRows(lastStatus, { kernel: kernel, appVersion: appVersion, log: log, tests: lastAnswers });
  renderRows("repTv", rep.tv);
  renderRows("repWhat", rep.what);
  $("repLog").textContent = rep.log;
}

function openReport(opener) {
  openScreen("report", opener);
  renderReport("", "", "Reading…");
  hideLink("rep");
  hideLink("live");
  $("btnRepShare").textContent = "Make the full report";
  $("btnLive").textContent = "Start the live view";
  setFocus($("btnRepShare"));
  callService("report", { profile: lastStatus.profile }).then(function (r) {
    renderReport(r.kernel, r.appVersion, r.log);
  }, function (e) {
    renderReport("", "", "Could not read the log: " + errText(e));
  });
}

var LINK_TEXT = {
  rep: "Everything we need to help, gathered on this TV. Your phone has to be on the same Wi-Fi.",
  live: "See on your phone what the TV does with the sound and the picture while a film plays."
};
function hideLink(id) {
  $(id + "Qr").hidden = true;
  $(id + "Url").hidden = true;
  $(id + "Text").textContent = LINK_TEXT[id];
}
// The link as a QR code and as text. Only one code is on the screen at a time, so a phone can't take the wrong one.
function showLink(id, url, text) {
  var qr = qrcode(0, "M");
  qr.addData(url);
  qr.make();
  $(id + "Qr").src = qr.createDataURL(8, 16);
  $(id + "Qr").hidden = false;
  $(id + "Url").textContent = url;
  $(id + "Url").hidden = false;
  $(id + "Text").textContent = text;
  hideLink(id === "rep" ? "live" : "rep");
  // The code pushed the button down: scroll to it again, unless the focus moved on.
  var button = $(id === "rep" ? "btnRepShare" : "btnLive");
  if (currentFocus === button) setFocus(button);
}

// The TV runs the report script and serves the result on the local network; the phone fetches it.
function doShare() {
  toast("Making the full report. This takes a few seconds…", "busy");
  callService("shareReport", { header: V.reportText(lastReport) }).then(function (r) {
    showLink("rep", r.url, "Scan it with your phone on the same Wi-Fi as the TV. The link works for " + r.minutes + " minutes.");
    $("btnRepShare").textContent = "Make it again";
    toast("The full report is ready", "ok");
  }, function (e) {
    toast("Couldn't make the full report: " + errText(e), "err");
  });
}

// The TV serves a page that shows what plays. It goes on without this app, which has to close for the film.
function doLive() {
  toast("Starting the live view…", "busy");
  callService("shareLive", {}).then(function (r) {
    showLink("live", r.url, "Open it on your phone on the same Wi-Fi as the TV, then play your film.");
    $("btnLive").textContent = "Start it again";
    toast("The live view is ready", "ok");
  }, function (e) {
    toast("Couldn't start the live view: " + errText(e), "err");
  });
}

// auto: the screen opened it, so the answer goes on the "Checked automatically" line, not in a toast.
// It only gets the two small clips. The button gets every clip this TV can play.
var selfTestBusy = false, selfTestAsk = 0;
function runSelfTest(auto) {
  if (selfTestBusy) return;
  var ask = ++selfTestAsk;
  // False once the screen was left or a later press took over.
  function wanted() { return ask === selfTestAsk && currentScreen === "test"; }
  var what = V.kind(lastStatus) === "w25" ? "DTS and TrueHD play" : "DTS plays";
  var checking = "Checking that " + what + " on this TV. This takes a few seconds.";
  $("tAuto").textContent = checking;
  var keys = ["mp4"].concat(V.canPlayThd(lastStatus) ? ["truehd"] : [],
    auto || $("btnPlayTs").disabled ? [] : ["ts", "m2ts"]);
  needClips(keys, function (text) {
    if (!wanted()) return;
    if (auto) $("tAuto").textContent = text; else sayClip(text);
  }).then(function () {
    if (!wanted()) return;
    $("tAuto").textContent = checking;
    selfTest(auto, what);
  }, function (e) {
    if (!wanted()) return;
    $("tAuto").textContent = "The automatic check didn't run. " + errText(e);
    if (!auto) toast(errText(e), "err");
  });
}

function selfTest(auto, what) {
  selfTestBusy = true;
  if (!auto) toast("Running self-test (decoding samples)…", "busy");
  ["tRmp4", "tRts", "tRm2ts", "tRtruehd"].forEach(function (id) { setVal(id, "testing…"); });
  callService("test", {}).then(function (res) {
    renderTestResults(res);
    $("tAuto").textContent = res.pass ? "Checked automatically: " + what + " on this TV."
      : "The automatic check found a problem. " + (res.summary || "") + " Open More test clips for the details.";
    if (!res.pass) clipsOpen(true);
    if (!auto) toast(res.summary || "Self-test done", res.pass ? "ok" : "err");
  }).catch(function (e) {
    ["tRmp4", "tRts", "tRm2ts", "tRtruehd"].forEach(function (id) { setVal(id, "Not run yet"); });
    $("tAuto").textContent = "The automatic check could not run: " + errText(e);
    toast("Self-test failed: " + errText(e), "err");
  }).then(function () { selfTestBusy = false; });
}

// The test clips, played in-app (the relative path resolves under the app root), and their bytes.
// They aren't in the package: the service gets each one the first time (lib/clips.js, same names and sizes).
var TEST_FILES = {
  mp4:    { src: "payload/testfiles/DTS-in-mp4.mp4",     size: 2687264 },
  ts:     { src: "payload/testfiles/DTS-HD-MA-5.1.ts",   size: 10240000 },
  m2ts:   { src: "payload/testfiles/DTS-HD-MA-5.1.m2ts", size: 10457856 },
  truehd: { src: "payload/testfiles/TrueHD-5.1.mkv",     size: 585933 }
};
var clipsHere = {};         // the clips the service said are on the TV
var clipNote = "";          // the toast about a download, while it is up

function sayClip(text) { clipNote = text; toast(text, "busy"); }
function hideClipNote() {
  if (clipNote && $("toast").textContent === clipNote) $("toast").hidden = true;
  clipNote = "";
}

/* Gets the clips that aren't on the TV yet. Only the service knows which, and it answers at once
 * for one that is, so say(text) waits half a second before it talks about a download. */
function needClips(keys, say) {
  var missing = keys.filter(function (k) { return !clipsHere[k]; });
  if (!missing.length) return Promise.resolve();
  var name = missing.length > 1 ? "the test clips" : "the test clip";
  var bytes = missing.reduce(function (n, k) { return n + TEST_FILES[k].size; }, 0);
  var wait = setTimeout(function () { say("Getting " + name + ", " + Math.max(1, Math.round(bytes / 1e6)) + " MB…"); }, 500);
  function done() { clearTimeout(wait); hideClipNote(); }
  return missing.reduce(function (before, k) {
    return before.then(function () { return callService("getClip", { clip: k }); })
      .then(function () { clipsHere[k] = true; });
  }, Promise.resolve()).then(done, function (e) {
    done();
    throw { errorText: "Couldn't get " + name + ". " + errText(e) + " It needs the internet once for this." };
  });
}

// Calls play(src) once the clip is on the TV, unless the screen was left or another Play pressed meanwhile.
function playClip(key, play) {
  var ask = ++playAsk;
  needClips([key], function (text) { if (ask === playAsk) sayClip(text); }).then(function () {
    if (ask === playAsk) play(TEST_FILES[key].src);
  }, function (e) {
    if (ask === playAsk) toast(errText(e), "err");
  });
}

function doPlay(key) {
  playClip(key, function (src) { showSample(key, src); });
}

function showSample(key, src) {
  var v = $("testVideo");
  v.hidden = false;
  v.src = src;
  v.setAttribute("data-nav", "");   // make it focusable/scrollable
  toast("Playing " + key + " sample… (listen for audio)");
  var p = v.play();
  if (p && typeof p.catch === "function") {
    p.catch(function () {
      toast("In-app player couldn't play the " + key + " sample; try it from USB in Media Player.", "err");
    });
  }
  v.scrollIntoView({ block: "nearest" });
}
