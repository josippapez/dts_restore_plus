"use strict";
/* What the app shows for a given status: js/view.js and js/app.js run against a stub DOM
 * and a service bridge that answers status with that status and records every call. */
var test = require("node:test");
var assert = require("node:assert");
var fs = require("node:fs");
var path = require("node:path");
var vm = require("node:vm");

var APPDIR = path.join(__dirname, "..", "..");
var HTML = fs.readFileSync(path.join(APPDIR, "index.html"), "utf8");
// The scripts index.html loads, in its order: vendor + view model first, then the controller's files.
var APP_FILES = (HTML.match(/<script src="js\/[^"]+"/g) || []).map(function (s) { return s.slice(16, -1); });

function fx(name) {
  return JSON.parse(fs.readFileSync(path.join(__dirname, "fixtures", name + ".json"), "utf8"));
}

function classList() {
  var set = {};
  return { add: function (c) { set[c] = true; }, remove: function (c) { delete set[c]; },
    toggle: function (c, on) { if (on === undefined ? !set[c] : on) set[c] = true; else delete set[c]; },
    contains: function (c) { return !!set[c]; } };
}

function element(id) {
  var listeners = {}, attrs = {}, children = [];
  return new Proxy({ id: id, hidden: true, style: {}, dataset: {}, children: children, listeners: listeners, attrs: attrs,
    addEventListener: function (type, fn) { (listeners[type] = listeners[type] || []).push(fn); },
    setAttribute: function (k, v) { attrs[k] = String(v); },
    getAttribute: function (k) { return k in attrs ? attrs[k] : null; },
    appendChild: function (c) { children.push(c); return c; },
    classList: classList()
  }, {
    get: function (t, k) { return k in t ? t[k] : function () { return null; }; },
    set: function (t, k, v) { if (k === "textContent" && v === "") children.length = 0; t[k] = v; return true; }
  });
}

// homeNav: D-pad buttons on the home screen, which have no box while home is hidden.
// opts.store: the app's local storage. opts.hold: the status and volume reads wait for it.
// opts.version: the app version in appinfo.json. opts.gain: what the volume read answers. opts.answers: what other methods answer.
async function render(status, homeNav, opts) {
  opts = opts || {};
  var els = {};
  var calls = [];
  var navEls = [];
  var docClick = [];
  var docKey = [], docVisible = [], winFocus = [];
  var settingsBody = null;
  var document = {
    readyState: "complete", activeElement: null, body: element("body"),
    getElementById: function (id) { return els[id] || (els[id] = element(id)); },
    querySelectorAll: function (sel) {
      if (sel === "[data-nav]") return navEls;
      // Buttons picked by their attributes, from the page itself: the test answers, the steppers.
      var names = (sel.match(/\[[a-z-]+\]/g) || []).map(function (n) { return n.slice(1, -1); });
      if (!names.length || names.map(function (n) { return "[" + n + "]"; }).join("") !== sel) return [];
      var found = [], re = /<button\b[^>]*>/g, m;
      while ((m = re.exec(HTML))) {
        var id = /\sid="([^"]+)"/.exec(m[0]);
        var vals = names.map(function (n) { var v = new RegExp("\\s" + n + '="([^"]*)"').exec(m[0]); return v && v[1]; });
        if (!id || vals.some(function (v) { return v === null; })) continue;
        var b = document.getElementById(id[1]);
        names.forEach(function (n, i) { b.setAttribute(n, vals[i]); });
        found.push(b);
      }
      return found;
    },
    querySelector: function (sel) {
      if (sel !== ".screen__body--settings" || !opts.settingsLayout) return null;
      return settingsBody;
    },
    createElement: element,
    addEventListener: function (type, fn, capture) {
      if (type === "click" && capture) docClick.push(fn);
      if (type === "keydown") docKey.push(fn);
      if (type === "visibilitychange") docVisible.push(fn);
    }
  };
  var sandbox = { document: document, console: console, setTimeout: setTimeout, clearTimeout: clearTimeout,
    setInterval: function () { return 0; }, clearInterval: function () {},
    addEventListener: function (type, fn) { if (type === "focus") winFocus.push(fn); } };
  // The page's "look again in 5 s", or another wait (laterMs), for the test to run by hand.
  if (opts.later) sandbox.setTimeout = function (fn, ms) { return ms === (opts.laterMs || 5000) ? opts.later.push(fn) : setTimeout(fn, ms); };
  sandbox.window = sandbox;
  if (opts.screen) {
    // The screen that shows, with its scroll place and size. resized() is the browser saying it changed.
    document.querySelector = function (sel) { return sel === ".screen:not([hidden])" ? opts.screen : null; };
    var other = document.querySelectorAll;
    document.querySelectorAll = function (sel) { return sel === ".screen" ? [opts.screen] : other(sel); };
    sandbox.ResizeObserver = function (fn) { opts.screen.resized = fn; this.observe = function () {}; };
  }
  if (opts.version) {
    sandbox.XMLHttpRequest = function () {
      this.open = function () {};
      this.send = function () { this.responseText = JSON.stringify({ version: opts.version }); this.onload(); };
    };
  }
  if (opts.store) {
    sandbox.localStorage = {
      getItem: function (k) { return k in opts.store ? opts.store[k] : null; },
      setItem: function (k, v) { opts.store[k] = String(v); }
    };
  }
  sandbox.webOS = require("./mock-webos")(status, opts, calls);
  if (opts.settingsLayout) {
    // More settings' cards, in page order, hidden or not as the page starts them.
    settingsBody = opts.settingsLayout.body = { className: "screen__body screen__body--settings",
      children: ["cardAppDts", "cardExtras", "cardThisTv"].map(function (id) {
        var el = document.getElementById(id);
        el.hidden = new RegExp('id="' + id + '"[^>]*\\shidden>').test(HTML);
        return el;
      }) };
  }
  (homeNav || []).forEach(function (id) {
    var el = document.getElementById(id);
    el.disabled = false;
    el.getClientRects = function () { return document.getElementById("home").hidden ? [] : [{}]; };
    navEls.push(el);
  });
  vm.createContext(sandbox);
  APP_FILES.forEach(function (f) {
    vm.runInContext(fs.readFileSync(path.join(APPDIR, "js", f), "utf8"), sandbox);
  });
  await settle();
  return { els: els, calls: calls, docClick: docClick, docKey: docKey, window: sandbox,
    visible: function (on) { document.hidden = !on; docVisible.forEach(function (fn) { fn(); }); return settle(); },
    focus: function () { winFocus.forEach(function (fn) { fn(); }); return settle(); } };
}
function settle() { return new Promise(function (r) { setTimeout(r, 50); }); }
async function click(page, id) {
  page.els[id].listeners.click.forEach(function (fn) { fn.call(page.els[id]); });
  await settle();
}
// A press as the page gets it: the document's capture listeners first, then the button's.
async function press(page, id) {
  var el = page.els[id];
  el.closest = function () { return el; };
  var e = { target: el, stopped: false, preventDefault: function () {}, stopPropagation: function () { this.stopped = true; } };
  page.docClick.forEach(function (fn) { fn(e); });
  if (!e.stopped) (el.listeners.click || []).forEach(function (fn) { fn.call(el, e); });
  await settle();
}
function serviceCalls(page) { return page.calls.filter(function (c) { return !/^(status|getMakeupGain|checkUpdate) /.test(c); }); }

test("the page loads the view model first and the controller's bootstrap last", function () {
  assert.deepStrictEqual(APP_FILES.slice(0, 2), ["vendor/qrcode.js", "view.js"]);
  assert.strictEqual(APP_FILES[APP_FILES.length - 1], "app.js");
});

// The controller's files share one global scope, so a top-level name must not be one the
// browser already defines on window: `var screen` would replace window.screen.
test("no controller global shadows a window property", function () {
  var WINDOW = ["screen", "status", "name", "length", "top", "parent", "self", "frames", "opener", "closed",
    "origin", "event", "external", "history", "location", "navigator", "document", "window", "close", "stop",
    "focus", "blur", "open", "alert", "confirm", "prompt", "print", "find", "scroll", "scrollTo", "scrollBy",
    "moveTo", "moveBy", "resizeTo", "resizeBy", "postMessage", "getSelection", "performance", "crypto",
    "localStorage", "sessionStorage", "indexedDB", "menubar", "toolbar", "statusbar", "scrollbars",
    "personalbar", "locationbar", "devicePixelRatio", "innerWidth", "innerHeight", "outerWidth",
    "outerHeight", "screenX", "screenY", "screenLeft", "screenTop", "pageXOffset", "pageYOffset",
    "scrollX", "scrollY", "defaultStatus", "frameElement", "customElements", "visualViewport",
    "PalmSystem", "PalmServiceBridge", "webOS", "webOSSystem"];
  var clash = [];
  APP_FILES.slice(2).forEach(function (f) {
    var src = fs.readFileSync(path.join(APPDIR, "js", f), "utf8"), re = /^(?:var|function) ([A-Za-z_$][\w$]*)/gm, m;
    while ((m = re.exec(src))) if (WINDOW.indexOf(m[1]) !== -1) clash.push(f + ": " + m[1]);
  });
  assert.deepStrictEqual(clash, []);
});

test("every id the app looks up is in the page", function () {
  var src = APP_FILES.slice(2).map(function (f) { return fs.readFileSync(path.join(APPDIR, "js", f), "utf8"); }).join("\n");
  var re = /\$\("([A-Za-z0-9_-]+)"\)/g, m, missing = [];
  while ((m = re.exec(src))) if (HTML.indexOf('id="' + m[1] + '"') === -1) missing.push(m[1]);
  ["off", "dts", "dtshd"].forEach(function (t) {
    ["rxTile-", "rxTitle-", "rxDesc-", "rxNote-"].forEach(function (p) {
      if (HTML.indexOf('id="' + p + t + '"') === -1) missing.push(p + t);
    });
  });
  assert.deepStrictEqual(missing, []);
  assert.match(HTML, /id="cardReceiver"[^>]* hidden>/);
  assert.ok(HTML.indexOf('src="js/view.js"') < HTML.indexOf('src="js/app.js"'), "view.js loads first");
});

test("Turn on and Turn off are on the home card, Remove from TV is under More settings", function () {
  var at = function (id) { return HTML.indexOf('id="' + id + '"'); };
  ["btnEnable", "btnDisable", "btnCheck", "btnForce"].forEach(function (id) {
    assert.ok(at("hero") < at(id) && at(id) < at("homeTiles"), id);
  });
  assert.ok(at("screenSettings") < at("btnUninstall") && at("btnUninstall") < at("screenReport"));
});

test("Volume shows only the volume card, and More settings has no volume card", function () {
  var at = function (id) { return HTML.indexOf('id="' + id + '"'); };
  assert.ok(at("screenVolume") < at("cardGain") && at("cardGain") < at("screenSettings"));
  ["cardAppDts", "cardExtras", "cardThisTv"].forEach(function (id) {
    assert.ok(at("screenSettings") < at(id) && at(id) < at("screenReport"), id);
  });
});

test("opening the test screen leaves focus on its Play button", async function () {
  var page = await render(fx("c1-03.21.05"), ["btnRxTest"]);
  await click(page, "btnRxTest");
  assert.strictEqual(page.els.screenTest.hidden, false);
  assert.strictEqual(page.els.btnTPlay.classList.contains("is-focused"), true);
  assert.strictEqual(page.els.btnRxTest.classList.contains("is-focused"), false);
});

test("the report screen shows the full report's link as a QR code, with the screen's rows on top", async function () {
  var url = "http://192.168.1.44:8799/0123456789abcdef0123456789abcdef";
  var page = await render(fx("w25-c5"), [], { answers: { shareReport: { returnValue: true, url: url, minutes: 10 } } });
  await click(page, "btnRxReport");
  assert.strictEqual(page.els.btnRepShare.classList.contains("is-focused"), true);
  assert.strictEqual(page.els.repQr.hidden, true);
  await click(page, "btnRepShare");
  var call = serviceCalls(page).filter(function (c) { return c.indexOf("shareReport ") === 0; });
  assert.strictEqual(call.length, 1);
  assert.match(JSON.parse(call[0].slice(12)).header, new RegExp("^Model: " + fx("w25-c5").model + "\n[\\s\\S]*\nDTS test: Not tested\n"));
  assert.strictEqual(page.els.repQr.hidden, false);
  assert.match(page.els.repQr.src, /^data:image\/gif;base64,/);
  assert.strictEqual(page.els.repUrl.textContent, url);
  assert.match(page.els.repShareText.textContent, /works for 10 minutes/);
});

test("What's new stays on the home screen, in colour until it is opened", async function () {
  var store = { "dtsenabler.newsSeen": "2.114.0" };
  var page = await render(fx("w25-c5"), ["btnNews", "btnCheck"], { version: "2.114.1", store: store });
  assert.strictEqual(page.els.btnNews.hidden, false);
  assert.strictEqual(page.els.btnNews.classList.contains("pill--new"), true);
  await click(page, "btnNews");
  assert.strictEqual(page.els.screenNews.hidden, false);
  var cards = page.els.newsList.children;
  assert.strictEqual(cards[0].classList.contains("is-focused"), true);
  assert.ok(cards.every(function (c) { return c.getAttribute("data-nav") === ""; }), "the remote stops at every version");
  assert.strictEqual(cards[0].children[0].textContent, "Version 2.114.1");
  assert.strictEqual(cards[0].children[1].textContent, "Fixed");
  assert.match(cards[0].children[2].children[0].textContent, /static when a film resumed/);
  assert.strictEqual(store["dtsenabler.newsSeen"], "2.114.1");
  await click(page, "btnNewsBack");
  assert.strictEqual(page.els.home.hidden, false);
  assert.strictEqual(page.els.btnNews.hidden, false);
  assert.strictEqual(page.els.btnNews.classList.contains("pill--new"), false);
  assert.strictEqual(page.els.btnNews.classList.contains("is-focused"), true);
  var again = await render(fx("w25-c5"), ["btnNews"], { version: "2.114.1", store: store });
  assert.strictEqual(again.els.btnNews.hidden, false);
  assert.strictEqual(again.els.btnNews.classList.contains("pill--new"), false);
  await click(again, "btnNews");
  assert.strictEqual(again.els.newsList.children.length, cards.length);
});

test("What's new isn't in colour on a first install, but is after the update that brings it", async function () {
  var off = Object.assign({}, fx("w25-c5"), { active: false, hookInstalled: false });
  var store = {};
  var first = await render(off, [], { version: "2.114.1", store: store });
  assert.strictEqual(first.els.heroTitle.textContent, "DTS and TrueHD sound is off");
  assert.strictEqual(first.els.btnNews.classList.contains("pill--new"), false);
  assert.strictEqual(store["dtsenabler.newsSeen"], "2.114.1");
  // Older versions saved no version: their saved status, or DTS being on, says it's an update.
  var known = await render(off, [], { version: "2.114.1", store: { "dtsenabler.lastStatus": JSON.stringify(off) } });
  assert.strictEqual(known.els.btnNews.classList.contains("pill--new"), true);
  var on = await render(fx("w25-c5"), [], { version: "2.114.1", store: {} });
  assert.strictEqual(on.els.btnNews.classList.contains("pill--new"), true);
});

test("What's new isn't in colour when an update has nothing for this TV", async function () {
  var page = await render(fx("c1-03.53.45-hd44"), [], { version: "2.114.1", store: { "dtsenabler.newsSeen": "2.114.0" } });
  assert.strictEqual(page.els.btnNews.classList.contains("pill--new"), false);
});

test("webOS 25 tests TrueHD too: its own clip, its own answers, its own report row", async function () {
  var page = await render(fx("w25-g5-webos26"), ["btnRxTest"]);
  await click(page, "btnRxTest");
  assert.strictEqual(page.els.btnTPlayThd.hidden, false);
  await click(page, "btnTPlayThd");
  assert.strictEqual(page.els.tVideo.src, "payload/testfiles/TrueHD-5.1.mkv");
  assert.match(page.els.tAskLead.textContent, /steady tone over a black picture/);
  assert.deepStrictEqual(["dtshd", "dts", "truehd", "pcm"].map(function (d) { return page.els["tDisp-" + d].hidden; }),
    [true, true, false, false]);
  assert.strictEqual(page.els["tDisp-truehd"].classList.contains("is-focused"), true);
  await click(page, "tDisp-truehd");
  await click(page, "tSkip-yes");
  assert.strictEqual(page.els.tResultTitle.textContent, "It works");
  assert.match(page.els.tResultText.textContent, /^Your receiver gets Dolby TrueHD/);

  // The DTS clip afterwards: its answers come back, and both land in the report.
  await click(page, "btnTAgain");
  await click(page, "btnTPlay");
  assert.strictEqual(page.els.tVideo.src, "payload/testfiles/DTS-in-mp4.mp4");
  assert.deepStrictEqual(["dtshd", "dts", "truehd"].map(function (d) { return page.els["tDisp-" + d].hidden; }),
    [false, false, true]);
  await click(page, "tDisp-noise");
  await click(page, "btnTReport");
  var rows = page.els.repWhat.children.map(function (c) { return c.textContent; });
  assert.deepStrictEqual(rows.slice(4, 8), ["DTS test", "Noise or crackling", "TrueHD test", "Dolby TrueHD, came back every time"]);
});

test("Check it works asks about the TV speakers when that is where you listen", async function () {
  var answers = { answers: { test: { returnValue: true, pass: true, summary: "ok", results: {} } } };
  var ids = ["dtshd", "dts", "truehd", "pcm", "tv", "silent", "noise", "blank"];
  // The sound output says receiver, but TV speakers picked on the Sound screen wins.
  var page = await render(Object.assign({}, fx("w25-c5"), { passthroughRequested: true, passthroughOutput: "external_arc passThrough" }), [], answers);
  await click(page, "tileSound");
  await click(page, "listenTv");
  await click(page, "btnSoundBack");
  await click(page, "btnCheck");
  assert.strictEqual(page.els.tTesting.textContent, "Testing: DTS and TrueHD on the TV speakers");
  assert.doesNotMatch(page.els.tPlayText.textContent, /receiver/);
  assert.deepStrictEqual([page.els.tAsk.textContent, page.els.tStepText2.textContent, page.els.tAnsDisplayLabel.textContent],
    ["What do you hear?", "Listen", "You heard"]);
  await click(page, "btnTPlay");
  assert.deepStrictEqual(ids.map(function (d) { return page.els["tDisp-" + d].hidden; }), [true, true, true, true, false, false, false, true]);
  assert.strictEqual(page.els["tDisp-tv"].classList.contains("is-focused"), true);
  await click(page, "tDisp-tv");
  await click(page, "tSkip-yes");
  assert.strictEqual(page.els.tResultTitle.textContent, "It works");
  assert.match(page.els.tResultText.textContent, /^The TV plays DTS/);

  // With no pick, the guess from the sound output decides: TV speakers here, a receiver on eARC.
  var speakers = await render(Object.assign({}, fx("w25-c5"), { passthroughOutput: "tv_speaker pcm" }), [], answers);
  await click(speakers, "btnCheck");
  assert.strictEqual(speakers.els.tAsk.textContent, "What do you hear?");
  var rx = await render(fx("w25-g5-webos26"), [], answers);
  await click(rx, "btnCheck");
  assert.strictEqual(rx.els.tAsk.textContent, "What does your receiver show?");
  assert.match(rx.els.tPlayText.textContent, /Turn the receiver on first/);
  await click(rx, "btnTPlay");
  assert.deepStrictEqual(ids.map(function (d) { return rx.els["tDisp-" + d].hidden; }), [false, false, true, false, false, false, false, false]);
});

test("the receiver test offers sound with a blank display, and reports it", async function () {
  var page = await render(fx("w25-g5-webos26"), ["btnRxTest"]);
  await click(page, "btnRxTest");
  await click(page, "btnTPlay");
  assert.strictEqual(page.els["tDisp-blank"].hidden, false);
  await click(page, "tDisp-blank");
  await click(page, "tSkip-yes");
  assert.strictEqual(page.els.tResultTitle.textContent, "The display didn't say what arrived");
  await click(page, "btnTReport");
  var rows = page.els.repWhat.children.map(function (c) { return c.textContent; });
  assert.deepStrictEqual(rows.slice(4, 6), ["DTS test", "Blank display, came back every time"]);
});

test("other TVs test DTS only", async function () {
  var page = await render(fx("c1-03.21.05"), ["btnRxTest"]);
  await click(page, "btnRxTest");
  assert.strictEqual(page.els.btnTPlayThd.hidden, true);
});

test("a TV that can be tried reads as untested, not unsupported", async function () {
  var base = Object.assign({}, fx("w25-c5"), { supported: false, verified: false, active: false, verdict: "unverified" });
  var untested = await render(Object.assign({}, base, { canForce: true }));
  assert.strictEqual(untested.els.stActive.textContent, "Off, untested TV");
  assert.strictEqual(untested.els.btnForce.hidden, false);
  var refused = await render(Object.assign({}, base, { canForce: false }));
  assert.strictEqual(refused.els.stActive.textContent, "Off, this TV isn't supported");
});

test("launch shows the last status at once, and presses wait for the live one", async function () {
  var store = {};
  await render(fx("w25-c5"), [], { store: store });
  assert.ok(store["dtsenabler.lastStatus"], "the live status is kept for the next launch");

  var release;
  var page = await render(fx("w25-c5"), ["rxTile-dts"], { store: store, hold: new Promise(function (r) { release = r; }) });
  assert.strictEqual(page.els.hdrModel.textContent, "LG OLED77C51LA · webOS 25");
  assert.strictEqual(page.els.stModel.textContent, fx("w25-c5").model);
  assert.match(page.els.hdrModel.textContent, /^LG OLED77C51LA · webOS 25$/);
  var region = (await render(Object.assign({}, fx("w25-c5"), { model: "OLED77C51LA.DEUQLJP" }))).els;
  assert.strictEqual(region.hdrModel.textContent, "LG OLED77C51LA · webOS 25");
  await press(page, "rxTile-dts");
  assert.deepStrictEqual(serviceCalls(page), []);
  assert.match(page.els.toast.textContent, /Checking this TV/);
  release();
  await settle();
  await press(page, "rxTile-dts");
  assert.deepStrictEqual(serviceCalls(page), ['setPassthrough {"enabled":true,"hd":false}']);
});

test("sections open while the TV is still being checked, except on the first launch", async function () {
  var store = {}, never = new Promise(function () {});
  var first = await render(fx("w25-c5"), ["tileMore"], { store: store, hold: never });
  await press(first, "tileMore");
  assert.match(first.els.toast.textContent, /Checking this TV/);

  await render(fx("w25-c5"), [], { store: store });
  var page = await render(fx("w25-c5"), ["tileMore", "tileSound", "btnUninstall"], { store: store, hold: never });
  await press(page, "tileMore");
  assert.strictEqual(page.els.screenSettings.hidden, false);
  await press(page, "btnUninstall");
  assert.deepStrictEqual(serviceCalls(page), [], "what changes the TV still waits");
  assert.match(page.els.toast.textContent, /Checking this TV/);
  await press(page, "tileSound");
  assert.strictEqual(page.els.screenSound.hidden, false);
});

// Lays out D-pad buttons: id -> [card, left, top, right, bottom], then presses keyCode from `from`.
function navFrom(page, place, from, keyCode) {
  Object.keys(place).forEach(function (id) {
    var el = page.els[id], p = place[id];
    el.closest = function (sel) { return sel === ".card" ? p[0] : null; };
    el.getClientRects = function () { return [{}]; };
    el.getBoundingClientRect = function () {
      return { left: p[1], top: p[2], right: p[3], bottom: p[4], width: p[3] - p[1], height: p[4] - p[2] };
    };
  });
  page.els[from].classList.add("is-focused");
  page.docKey.forEach(function (fn) { fn({ keyCode: keyCode, preventDefault: function () {} }); });
  return Object.keys(place).filter(function (id) { return page.els[id].classList.contains("is-focused"); })[0];
}
function card(page, ids) {
  return { scrollIntoView: function () {}, contains: function (el) { return ids.some(function (id) { return page.els[id] === el; }); } };
}

test("a fade shows at an edge of the screen that has more behind it", async function () {
  var screen = element("screen");
  screen.scrollTop = 0; screen.clientHeight = 1080; screen.scrollHeight = 1080;
  var page = await render(fx("w25-c5"), [], { screen: screen });
  function fades() { return ["moreUp", "moreDown"].map(function (id) { return page.els[id].classList.contains("is-on"); }); }
  screen.resized();
  assert.deepStrictEqual(fades(), [false, false], "everything fits");
  screen.scrollHeight = 2000;
  screen.resized();
  assert.deepStrictEqual(fades(), [false, true]);
  screen.scrollTop = 400;
  screen.listeners.scroll[0]();
  assert.deepStrictEqual(fades(), [true, true]);
  screen.scrollTop = 920;
  screen.listeners.scroll[0]();
  assert.deepStrictEqual(fades(), [true, false]);
});

test("the pointer moves the focus without scrolling, the remote scrolls to it", async function () {
  var page = await render(fx("w25-c5"), ["btnCheck", "tileSound"]);
  var scrolled = 0, el = page.els.tileSound;
  el.scrollIntoView = function () { scrolled++; };
  el.closest = function () { return null; };
  el.listeners.mouseenter[0]();
  assert.strictEqual(el.classList.contains("is-focused"), true);
  assert.strictEqual(scrolled, 0);
  assert.strictEqual(navFrom(page, { btnCheck: [null, 100, 100, 200, 150], tileSound: [null, 100, 900, 200, 950] }, "btnCheck", 40), "tileSound");
  assert.strictEqual(scrolled, 1);
});

test("launch shows the last volume settings at once, and keeps the live ones", async function () {
  var store = {};
  var gain = { dts: 5, truehd: -1.5, presetDts: "night", presetThd: "off", centerDts: 2, centerThd: 0 };
  await render(fx("w25-c5"), [], { store: store, gain: gain });
  var page = await render(fx("w25-c5"), [], { store: store, hold: new Promise(function () {}) });
  assert.strictEqual(page.els.gainDts.textContent, "+5 dB");
  assert.strictEqual(page.els.gainTruehd.textContent, "-1.5 dB");
  assert.strictEqual(page.els.presetDts.textContent, "Night");
  assert.strictEqual(page.els.centerDts.textContent, "+2 dB");
});

test("Down from a card's last row goes to that card's button before the next card", async function () {
  var page = await render(fx("w25-c5"), ["stepper", "save", "nextCard"]);
  var gain = card(page, ["stepper", "save"]), other = card(page, ["nextCard"]);
  assert.strictEqual(navFrom(page, {
    stepper: [gain, 960, 370, 1040, 410], save: [gain, 130, 440, 210, 480], nextCard: [other, 1010, 410, 1090, 450]
  }, "stepper", 40), "save");
});

test("Up picks the button just above over a farther one that lines up", async function () {
  var page = await render(fx("w25-c5"), ["stepper", "details", "uninstall"]);
  var gain = card(page, ["stepper"]), tv = card(page, ["details", "uninstall"]);
  assert.strictEqual(navFrom(page, {
    stepper: [gain, 358, 966, 422, 1006], details: [tv, 68, 653, 218, 698], uninstall: [tv, 288, 350, 408, 397]
  }, "stepper", 38), "details");
});

test("profile 7 reads as Dolby Vision while our parser is on, and as LG plays it otherwise", async function () {
  var src = require("./helpers").serviceSource();
  assert.ok(src.includes('base.p7DolbyVision = kv.P7DV === "1"'));
  assert.ok(src.includes('echo "P7DV=$([ -f \' + W25_P7_DV + \' ] && echo 1 || echo 0)"'));
  assert.ok(src.includes('"P7_DV=/run/dts25/p7-dv"') && src.includes('var W25_P7_DV       = "/run/dts25/p7-dv"'));
  assert.strictEqual((await render(Object.assign(fx("w25-c5"), { p7DolbyVision: true }))).els.stP7.textContent, "Dolby Vision");
  assert.strictEqual((await render(Object.assign(fx("w25-c5"), { p7DolbyVision: false }))).els.stP7.textContent, "HDR10, as LG plays it");
  assert.strictEqual((await render(fx("c1-03.21.05"))).els.stP7.textContent, "n/a");
});

test("Show DTS tracks warns that webOS 26 web apps can't see it, on webOS 26 only", async function () {
  var w26 = (await render(fx("w25-g5-webos26"))).els;
  assert.strictEqual(w26.appDtsNote.hidden, false);
  assert.strictEqual((await render(fx("w25-c5"))).els.appDtsNote.hidden, true);
});

test("the DTS tile warns about noise on webOS 26 only", async function () {
  for (var v of ["11.2.0", "11.0.1"]) {
    var on = (await render(Object.assign(fx("w25-c5"), { webosVersion: v, passthroughOutput: "external_arc passThrough" }))).els;
    assert.strictEqual(on.cardReceiver.hidden, false, v);
    assert.strictEqual(on["rxNote-dts"].hidden, false, v);
    assert.match(on["rxNote-dts"].textContent, /Loud noise on webOS 26/);
  }
  for (var w of ["10.3.1", "6.5.0", "unknown"]) {
    assert.strictEqual((await render(Object.assign(fx("w25-c5"), { webosVersion: w }))).els["rxNote-dts"].hidden, true, w);
  }
});

test("webOS 26: one press on DTS sends nothing, the second carries the opt-in", async function () {
  var page = await render(Object.assign(fx("w25-c5"), { webosVersion: "11.2.0" }));
  await click(page, "rxTile-dts");
  assert.deepStrictEqual(serviceCalls(page), []);
  assert.strictEqual(page.els["rxNote-dts"].textContent, "Press again once the receiver is turned down");
  await click(page, "rxTile-dts");
  assert.deepStrictEqual(serviceCalls(page), ['setPassthrough {"enabled":true,"hd":false,"tryPlainDts":true}']);
});

test("5.1 PCM is a switch on webOS 25, and on a C2 that can do it", async function () {
  var off = (await render(fx("w25-c5"))).els;
  assert.strictEqual(off.rxMultichRow.hidden, false);
  assert.strictEqual(off.multich.attrs["aria-checked"], "false");
  assert.strictEqual(off.sMultich.textContent, "Off");
  var on = (await render(fx("w25-g5-webos26"))).els;
  assert.strictEqual(on.multich.attrs["aria-checked"], "true");
  assert.strictEqual(on.sMultich.textContent, "On");
  assert.strictEqual((await render(fx("c1-03.21.05"))).els.rxMultichRow.hidden, true);
  assert.strictEqual((await render(fx("c2"))).els.rxMultichRow.hidden, true);
  var c2 = await render(Object.assign(fx("c2"), { active: true, hookInstalled: true, multichAvailable: true }));
  assert.strictEqual(c2.els.rxMultichRow.hidden, false);
  assert.match(c2.els.sMultichDesc.textContent, /Not tested on a TV yet\.$/);
  await click(c2, "multich");
  assert.deepStrictEqual(serviceCalls(c2), ['setMultich {"enabled":true}']);
});

test("Full-frame Dolby Vision: shown where the Dolby Vision parser runs, off by default, calls the service", async function () {
  var s = Object.assign(fx("w25-c5"), { p7DolbyVision: true });
  var page = await render(s);
  assert.strictEqual(page.els.cardDvFull.hidden, false);
  assert.strictEqual(page.els.dvFull.attrs["aria-checked"], "false");
  assert.strictEqual(page.els.sDvFull.textContent, "Off");
  await click(page, "dvFull");
  assert.deepStrictEqual(serviceCalls(page), ['setDvL5Full {"enabled":true}']);
  var on = (await render(Object.assign({}, s, { dvL5FullRequested: true }))).els;
  assert.strictEqual(on.dvFull.attrs["aria-checked"], "true");
  assert.strictEqual(on.sDvFull.textContent, "On");
  // Right after an app update, until Apply, the staged parser is the old one: it starts after Apply.
  var stale = (await render(Object.assign({}, s, { dvL5FullRequested: true, payloadStale: true,
    payloadStaleFiles: ["libgstvideoparsersbad.so"] }))).els;
  assert.strictEqual(stale.sDvFull.textContent, "On. It starts after Apply");
  assert.match(stale.sDvFull.className, /val--warn/);
  // Another stale file does not hold it back.
  assert.strictEqual((await render(Object.assign({}, s, { dvL5FullRequested: true, payloadStale: true,
    payloadStaleFiles: ["libgstmatroska.so"] }))).els.sDvFull.textContent, "On");
  // On while the parser is not in use: still shown, so it can be turned off.
  var idle = (await render(Object.assign({}, s, { dvL5FullRequested: true, p7DolbyVision: false }))).els;
  assert.strictEqual(idle.cardDvFull.hidden, false);
  assert.match(idle.sDvFull.textContent, /isn't in use/);
  assert.strictEqual((await render(Object.assign({}, s, { p7DolbyVision: false }))).els.cardDvFull.hidden, true);
  assert.strictEqual((await render(fx("c1-03.21.05"))).els.cardDvFull.hidden, true);
});

test("Dolby Vision for profile 7 films: shown where LG's RPU library isn't one we know", async function () {
  var s = Object.assign(fx("w25-c5"), { p7Kind: "base", p7Why: "not switched on", p7OwnRequested: false });
  var page = await render(s);
  assert.deepStrictEqual([page.els.cardP7Own.hidden, page.els.p7Own.attrs["aria-checked"], page.els.sP7Own.textContent], [false, "false", "Off. They play as HDR10"]);
  assert.strictEqual(page.els.stP7.textContent, "HDR10, as LG plays it: not switched on");
  await click(page, "p7Own");
  assert.deepStrictEqual(serviceCalls(page), ['setP7Own {"enabled":true}']);
  async function els(over) { return (await render(Object.assign({}, s, over))).els; }
  var on = await els({ p7OwnRequested: true, p7DolbyVision: true, p7Why: "" });
  assert.deepStrictEqual([on.p7Own.attrs["aria-checked"], on.sP7Own.textContent, on.stP7.textContent], ["true", "On", "Dolby Vision"]);
  assert.strictEqual((await els({ p7OwnRequested: true, p7Why: "the installed parser is an old one" })).sP7Own.textContent,
    "On, not in use: the installed parser is an old one");
  assert.strictEqual((await els({ p7OwnRequested: true, payloadStale: true })).sP7Own.textContent, "On. It starts after Apply");
  assert.strictEqual((await els({ p7Kind: "own", p7OwnRequested: true, p7DolbyVision: true })).cardP7Own.hidden, false);
  // Nothing to switch with LG's library, and no Dolby Vision to have on some Realtek TVs.
  assert.strictEqual((await els({ p7Kind: "lg", p7DolbyVision: true })).cardP7Own.hidden, true);
  var none = await els({ p7Kind: "none", p7Why: "this TV has no Dolby Vision" });
  assert.deepStrictEqual([none.cardP7Own.hidden, none.stP7.textContent], [true, "HDR10, as LG plays it: this TV has no Dolby Vision"]);
  assert.strictEqual((await render(fx("c1-03.21.05"))).els.cardP7Own.hidden, true);
});

test("10-bit H.264 films: shown with DTS on, off at first, locked with the reason where it doesn't fit", async function () {
  var s = Object.assign(fx("w25-c5"), { dtsActive: true, hi10Refusal: "", model: "OLED77C51LA.DEUQLJP" });
  var page = await render(s);
  assert.deepStrictEqual([page.els.cardHi10.hidden, page.els.hi10.attrs["aria-checked"], page.els.sHi10.textContent], [false, "false", "Off"]);
  assert.match(page.els.sHi10Desc.textContent, /Works on a C5\.$/);
  await click(page, "hi10");
  assert.deepStrictEqual(serviceCalls(page), ['setHi10 {"enabled":true}']);
  var why = "Doesn't work on this TV yet. It needs the video player of webOS 25.";
  var no = (await render(Object.assign({}, s, { hi10Refusal: why }))).els;
  assert.deepStrictEqual([no.hi10.disabled, no.sHi10.textContent], [true, why]);
  assert.strictEqual((await render(fx("cx"))).els.cardHi10.hidden, true);
});

test("Full Dolby Vision (FEL): offered with its prerequisites, per-model text, states and conflicts", async function () {
  var s = Object.assign(fx("w25-c5"), { dvFelAvailable: true, model: "OLED77C51LA.DEUQLJP" });
  var page = await render(s);
  assert.strictEqual(page.els.cardDvFel.hidden, false);
  assert.strictEqual(page.els.dvFel.attrs["aria-checked"], "false");
  assert.strictEqual(page.els.sDvFel.textContent, "Off");
  assert.strictEqual(page.els.sDvFelDesc.textContent, "For profile 7 films. Adds the detail and brightness of the second layer. Works on a C5.");
  await click(page, "dvFel");
  assert.deepStrictEqual(serviceCalls(page), ['setDvFel {"enabled":true}']);
  async function els(over) { return (await render(Object.assign({}, s, over))).els; }
  assert.match((await els({ model: "OLED65G54LW" })).sDvFelDesc.textContent, /Not tested on this TV yet\.$/);
  assert.match((await els({ model: "OLED65G48LW", webosVersion: "11.2.0" })).sDvFelDesc.textContent, /Works on a C2, C4, G2, G3, G4 and G6\.$/);
  assert.match((await els({ model: "OLED65G66LS", webosVersion: "11.2.0" })).sDvFelDesc.textContent, /Works on a C2, C4, G2, G3, G4 and G6\.$/);
  assert.match((await els({ model: "OLED65G23LA", webosVersion: "11.2.0" })).sDvFelDesc.textContent, /Works on a C2, C4, G2, G3, G4 and G6\.$/);
  assert.match((await els({ model: "OLED55C2PSA", webosVersion: "10.3.1" })).sDvFelDesc.textContent, /Works on a C2, C4, G2, G3, G4 and G6\.$/);
  var on = { dvFelRequested: true, dvFelReady: true };
  assert.strictEqual((await els(on)).sDvFel.textContent, "On");
  assert.strictEqual((await els({ dvFelRequested: true })).sDvFel.textContent, "On, not registered yet. Use Restart TV in More settings.");
  assert.strictEqual((await els({ dvFelRequested: true, payloadStale: true })).sDvFel.textContent, "On. It starts after Apply");
  assert.strictEqual((await els(Object.assign({ payloadStale: true, payloadStaleFiles: ["libgstdovifel.so"] }, on))).sDvFel.textContent, "On. It starts after Apply");
  var off = await els({ dvHdr10Requested: true });
  assert.strictEqual(off.dvFel.disabled, true);
  assert.strictEqual(off.sDvFel.textContent, "Turn off Play Dolby Vision MKVs as HDR10 first.");
  var both = await els(Object.assign({ dvHdr10Requested: true }, on));
  assert.strictEqual(both.dvFel.disabled, false, "can still be turned off");
  assert.strictEqual(both.sDvFel.textContent, "On, not used while Play Dolby Vision MKVs as HDR10 is on");
  // Full-frame Dolby Vision works together with it (#124).
  assert.strictEqual((await els({ dvL5FullRequested: true })).dvFel.disabled, false);
  assert.strictEqual((await els(Object.assign({ dvL5FullRequested: true }, on))).sDvFel.textContent, "On");
  assert.strictEqual((await els({ dvFelAvailable: false })).cardDvFel.hidden, true);
  assert.strictEqual((await els({ dvFelAvailable: false, dvFelRequested: true })).cardDvFel.hidden, false);
  // A C1 shows it greyed out with the reason, and a CX not at all.
  var why = "Only works with TV firmware 03.53.45 so far.";
  var c1 = (await render(Object.assign(fx("c1-03.21.05"), { dvFelAvailable: false, dvFelRefusal: why }))).els;
  assert.deepStrictEqual([c1.cardDvFel.hidden, c1.dvFel.disabled, c1.sDvFel.textContent], [false, true, why]);
  assert.strictEqual((await render(fx("cx"))).els.cardDvFel.hidden, true);
});

test("Smoother films over HTTPS: a C1 or CX with DTS on sees it, off by default, greyed out with the reason", async function () {
  var s = Object.assign(fx("c1-03.21.05"), { hookInstalled: true, httpsFastRefusal: "" });
  var page = await render(s);
  assert.deepStrictEqual([page.els.cardHttpsFast.hidden, page.els.httpsFast.attrs["aria-checked"], page.els.sHttpsFast.textContent], [false, "false", "Off"]);
  await click(page, "httpsFast");
  assert.deepStrictEqual(serviceCalls(page), ['setHttpsFast {"enabled":true}']);
  assert.strictEqual((await render(Object.assign({}, s, { httpsFastRequested: true, httpsFastReady: true }))).els.sHttpsFast.textContent, "On");
  var why = "Only works with TV firmware 03.53.45 so far.";
  var no = (await render(Object.assign({}, s, { httpsFastRefusal: why }))).els;
  assert.deepStrictEqual([no.cardHttpsFast.hidden, no.httpsFast.disabled, no.sHttpsFast.textContent], [false, true, why]);
  var cx = (await render(Object.assign(fx("cx"), { hookInstalled: true, httpsFastRefusal: "" }))).els;
  assert.deepStrictEqual([cx.cardHttpsFast.hidden, cx.httpsFast.disabled], [false, false]);
  assert.match(cx.sHttpsFastDesc.textContent, /one C1 and one CX/);
  assert.strictEqual((await render(fx("w25-c5"))).els.cardHttpsFast.hidden, true);
});

test("Play Dolby Vision MKVs as HDR10: shown where our MKV reader is bound, off by default, calls the service", async function () {
  var s = Object.assign(fx("w25-c5"), { matroskaBound: true });
  var page = await render(s);
  assert.strictEqual(page.els.cardDvHdr10.hidden, false);
  assert.strictEqual(page.els.dvHdr10.attrs["aria-checked"], "false");
  assert.strictEqual(page.els.sDvHdr10.textContent, "Off");
  await click(page, "dvHdr10");
  assert.deepStrictEqual(serviceCalls(page), ['setDvHdr10 {"enabled":true}']);
  var on = (await render(Object.assign({}, s, { dvHdr10Requested: true }))).els;
  assert.strictEqual(on.dvHdr10.attrs["aria-checked"], "true");
  assert.strictEqual(on.sDvHdr10.textContent, "On");
  // Right after an app update, until Apply, the staged MKV reader is the old one, which ignores the marker.
  var stale = (await render(Object.assign({}, s, { dvHdr10Requested: true, payloadStale: true,
    payloadStaleFiles: ["libgstmatroska.so"] }))).els;
  assert.strictEqual(stale.sDvHdr10.textContent, "On. It starts after Apply");
  assert.match(stale.sDvHdr10.className, /val--warn/);
  // On while the reader is not bound: still shown, so it can be turned off.
  var idle = (await render(Object.assign({}, s, { dvHdr10Requested: true, matroskaBound: false }))).els;
  assert.strictEqual(idle.cardDvHdr10.hidden, false);
  assert.match(idle.sDvHdr10.textContent, /isn't in use/);
  assert.strictEqual((await render(Object.assign({}, s, { matroskaBound: false }))).els.cardDvHdr10.hidden, true);
  assert.strictEqual((await render(fx("c1-03.21.05"))).els.cardDvHdr10.hidden, true);
});

test("DTS from HDMI devices: needs passthrough and a module that can load, says what it waits for", async function () {
  var s = Object.assign(fx("w25-c5"), { hdmiDtsAvailable: true, passthroughRequested: true });
  async function els(over) { return (await render(Object.assign({}, s, over))).els; }
  var page = await render(s);
  assert.strictEqual(page.els.cardExtras.hidden, false);
  assert.strictEqual(page.els.rxHdmiDtsRow.hidden, false);
  assert.strictEqual(page.els.hdmiDts.attrs["aria-checked"], "false");
  assert.strictEqual(page.els.sHdmiDts.textContent, "Off");
  await click(page, "hdmiDts");
  // LG's HDMI service plays DTS only while Show DTS tracks in apps is on, so that goes first.
  assert.deepStrictEqual(serviceCalls(page), ['setAppDts {"enabled":true}', 'setHdmiDts {"enabled":true}']);
  page = await render(Object.assign({}, s, { appDtsRequested: true, appDtsActive: true }));
  await click(page, "hdmiDts");
  assert.deepStrictEqual(serviceCalls(page), ['setHdmiDts {"enabled":true}']);

  var e = await els({ passthroughRequested: false });
  assert.strictEqual(e.hdmiDts.disabled, true);
  assert.strictEqual(e.sHdmiDts.textContent, "Pick DTS or DTS-HD on the Sound screen first.");
  e = await els({ kmodRefusal: "No fit." });
  assert.strictEqual(e.hdmiDts.disabled, true);
  assert.strictEqual(e.sHdmiDts.textContent, "No fit.");
  e = await els({ payloadStale: true, payloadStaleFiles: ["libedidaudio.so"] });
  assert.strictEqual(e.hdmiDts.disabled, true);
  assert.strictEqual(e.sHdmiDts.textContent, "Press Apply on the home screen first.");

  var on = { hdmiDtsRequested: true, kmodLoaded: true, appDtsActive: true };
  e = await els(Object.assign({ hdmiDtsListed: true }, on));
  assert.strictEqual(e.hdmiDts.attrs["aria-checked"], "true");
  assert.strictEqual(e.sHdmiDts.textContent, "On. HDMI devices can send DTS");
  assert.match((await els(on)).sHdmiDts.textContent, /^On, waiting for a receiver on ARC, or on optical without the TV speakers/);
  assert.match((await els({ hdmiDtsRequested: true })).sHdmiDts.textContent, /kernel module isn't loaded/);
  for (var listed of [true, false]) {
    e = await els(Object.assign({}, on, { hdmiDtsListed: listed, appDtsActive: false }));
    assert.match(e.sHdmiDts.textContent, /^On, but the TV stays silent\. Turn on Show DTS tracks in apps too/);
  }
  page = await render(Object.assign({}, s, on));
  await click(page, "hdmiDts");
  assert.deepStrictEqual(serviceCalls(page), ['setHdmiDts {"enabled":false}'], "off leaves the other switch alone");
  assert.strictEqual((await els(Object.assign({ passthroughRequested: false }, on))).hdmiDts.disabled, false, "can still be turned off");

  // Hidden where the TV lists DTS from the factory, but not while it is on.
  assert.strictEqual((await els({ hdmiDtsAvailable: false })).rxHdmiDtsRow.hidden, true);
  assert.strictEqual((await els(Object.assign({ hdmiDtsAvailable: false }, on))).rxHdmiDtsRow.hidden, false);
});

test("DTS from HDMI devices: an untested kernel or a crashed load takes a second press", async function () {
  var page = await render(Object.assign(fx("w25-kmod-untested"), { hdmiDtsAvailable: true }));
  assert.strictEqual(page.els.hdmiDts.disabled, false);
  await click(page, "hdmiDts");
  assert.deepStrictEqual(serviceCalls(page), []);
  assert.match(page.els.sHdmiDts.textContent, /^Press again to load it/);
  page.els.hdmiDts.listeners.blur.forEach(function (fn) { fn.call(page.els.hdmiDts); });
  assert.strictEqual(page.els.sHdmiDts.textContent, "Off", "moving away disarms it");
  await click(page, "hdmiDts");
  await click(page, "hdmiDts");
  assert.deepStrictEqual(serviceCalls(page), ['setAppDts {"enabled":true}', 'setHdmiDts {"enabled":true,"tryUnverified":true}']);

  page = await render(Object.assign(fx("w25-c5"), { hdmiDtsAvailable: true, passthroughRequested: true, kmodRefusal: "Crashed.", kmodCrashed: true }));
  await click(page, "hdmiDts");
  assert.match(page.els.sHdmiDts.textContent, /Press again to retry$/);
  await click(page, "hdmiDts");
  assert.deepStrictEqual(serviceCalls(page), ['setAppDts {"enabled":true}', 'setHdmiDts {"enabled":true}']);
});

test("Dolby Atmos in TrueHD: shown where the TV's decoder is known, off by default, says when it isn't used", async function () {
  var s = Object.assign(fx("w25-c5"), { truehdAtmosAvailable: true });
  var page = await render(s);
  assert.strictEqual(page.els.cardThdAtmos.hidden, false);
  assert.strictEqual(page.els.thdAtmos.attrs["aria-checked"], "false");
  assert.strictEqual(page.els.sThdAtmos.textContent, "Off");
  var desc = async function (extra) { return (await render(Object.assign({}, s, extra))).els.sThdAtmosDesc.textContent; };
  assert.match(await desc({ model: "OLED77C51LA.DEUQLJP" }), /Atmos sound, .* Works on a C5's speakers\.$/);
  assert.match(await desc({ model: "OLED77C6HUP.DUSQLJR", webosVersion: "11.0.0" }), /One C6 shows Dolby Atmos with it\.$/);
  assert.match(await desc({ model: "OLED83G54LW.BEUYLJP", webosVersion: "11.2.0" }), /One G5 shows Dolby Atmos with it\.$/);
  assert.match(await desc({ model: "OLED65G64LW", webosVersion: "11.2.0" }), /One G6 shows Dolby Atmos with it\.$/);
  assert.match(await desc({ model: "OLED65C44LA" }), /Not tested on this TV yet\. If TrueHD is silent, turn this off\.$/);
  assert.match(await desc({ model: "OLED77C51LA.DEUQLJP", webosVersion: "11.0.0" }), /Not tested on this TV yet/);
  await click(page, "thdAtmos");
  assert.deepStrictEqual(serviceCalls(page), ['setTruehdAtmos {"enabled":true}']);
  var state = async function (extra) {
    var els = (await render(Object.assign({}, s, { truehdAtmosRequested: true, truehdAtmosOutputOk: true }, extra))).els;
    assert.strictEqual(els.cardThdAtmos.hidden, false);
    assert.strictEqual(els.thdAtmos.disabled, false, "it can always be turned off");
    return els.sThdAtmos.textContent;
  };
  assert.strictEqual(await state({}), "On");
  assert.match(await state({ truehdAtmosOutputOk: false }), /^On, used only on the TV speakers, or a receiver with Digital Sound Output on Auto$/);
  assert.strictEqual(await state({ payloadStale: true, payloadStaleFiles: ["libgstadecswitch.so"] }), "On. It starts after Apply");
  assert.match(await state({ truehdAtmosAvailable: false }), /^On, but not used/);
  // Hidden on a decoder it doesn't know and on other TVs, greyed out while DTS is off.
  assert.strictEqual((await render(fx("w25-c5"))).els.cardThdAtmos.hidden, true);
  assert.strictEqual((await render(Object.assign(fx("c1-03.21.05"), { truehdAtmosAvailable: true }))).els.cardThdAtmos.hidden, true);
  var off = (await render(Object.assign({}, s, { active: false }))).els;
  assert.strictEqual(off.thdAtmos.disabled, true);
});

test("TrueHD on LG's own route: shown with DTS-HD and TrueHD on webOS 25, off by default, calls the service", async function () {
  var s = fx("w25-c5");
  s.passthroughRequested = true; s.passthroughHdRequested = true;
  var page = await render(s);
  assert.strictEqual(page.els.cardThdNative.hidden, false);
  assert.strictEqual(page.els.thdNative.attrs["aria-checked"], "false");
  assert.strictEqual(page.els.sThdNative.textContent, "Off");
  await click(page, "thdNative");
  assert.deepStrictEqual(serviceCalls(page), ['setTruehdNative {"enabled":true}']);
  var on = (await render(Object.assign({}, s, { truehdNativeRequested: true }))).els;
  assert.strictEqual(on.thdNative.attrs["aria-checked"], "true");
  assert.strictEqual(on.sThdNative.textContent, "On");
  // Right after an app update, until Apply, the staged decoder is the old one: it starts after Apply.
  var stale = (await render(Object.assign({}, s, { truehdNativeRequested: true, payloadStale: true,
    payloadStaleFiles: ["libgstdtsdec.so"] }))).els;
  assert.strictEqual(stale.sThdNative.textContent, "On. It starts after Apply");
  assert.match(stale.sThdNative.className, /val--warn/);
  assert.strictEqual((await render(Object.assign({}, s, { truehdNativeRequested: true, payloadStale: true,
    payloadStaleFiles: ["libgstvideoparsersbad.so"] }))).els.sThdNative.textContent, "On");
  // On while DTS-HD is off: still shown, so it can be turned off.
  var dts = (await render(Object.assign({}, s, { truehdNativeRequested: true, passthroughHdRequested: false }))).els;
  assert.strictEqual(dts.cardThdNative.hidden, false);
  assert.match(dts.sThdNative.textContent, /DTS-HD and TrueHD is off/);
  assert.strictEqual((await render(Object.assign({}, s, { passthroughHdRequested: false }))).els.cardThdNative.hidden, true);
  assert.strictEqual((await render(Object.assign({}, s, { passthroughRequested: false }))).els.cardThdNative.hidden, true);
  assert.strictEqual((await render(fx("c1-03.21.05"))).els.cardThdNative.hidden, true);
});

test("My receiver plays DTS-HD anyway: off by default, shown with DTS-HD on webOS 25, calls the service", async function () {
  var s = fx("w25-c5");
  s.passthroughRequested = true; s.passthroughHdRequested = true;
  var page = await render(s);
  assert.strictEqual(page.els.rxPlaysDtshdRow.hidden, false);
  assert.strictEqual(page.els.rxPlaysDtshd.attrs["aria-checked"], "false");
  assert.match(page.els.sRxPlaysDtshd.textContent, /^Off/);
  await click(page, "rxPlaysDtshd");
  assert.deepStrictEqual(serviceCalls(page), ['setRxPlaysDtshd {"enabled":true}']);
  var on = (await render(Object.assign({}, s, { rxPlaysDtshd: true }))).els;
  assert.strictEqual(on.rxPlaysDtshd.attrs["aria-checked"], "true");
  assert.match(on.sRxPlaysDtshd.textContent, /^On/);
  // Only where the follower applies: DTS-HD passthrough on, webOS 25.
  assert.strictEqual((await render(Object.assign({}, s, { passthroughHdRequested: false }))).els.rxPlaysDtshdRow.hidden, true);
  assert.strictEqual((await render(Object.assign({}, s, { passthroughRequested: false }))).els.rxPlaysDtshdRow.hidden, true);
  assert.strictEqual((await render(fx("c1-03.21.05"))).els.rxPlaysDtshdRow.hidden, true);
});

test("TrueHD decoding is an experimental switch on a C1, and hidden elsewhere", async function () {
  var s = fx("c1-03.53.45-hd44");
  s.c1TrueHdAvailable = true;
  s.hookInstalled = true;
  var page = await render(s);
  assert.strictEqual(page.els.rxTrueHdRow.hidden, false);
  assert.strictEqual(page.els.c1TrueHd.attrs["aria-checked"], "false");
  assert.strictEqual(page.els.sC1TrueHd.textContent, "Off");
  await click(page, "c1TrueHd");
  assert.deepStrictEqual(serviceCalls(page), ['setC1TrueHd {"enabled":true}']);
  assert.strictEqual((await render(fx("cx"))).els.rxTrueHdRow.hidden, true);
  assert.strictEqual((await render(fx("w25-c5"))).els.rxTrueHdRow.hidden, true);
});

test("DTS as Dolby Digital Plus is an experimental switch on webOS 5, and hidden elsewhere", async function () {
  var s = Object.assign(fx("cx"), { hookInstalled: true, dtsEac3Available: true });
  var page = await render(s);
  assert.strictEqual(page.els.rxEac3Row.hidden, false);
  assert.strictEqual(page.els.cardExtras.hidden, false);
  assert.strictEqual(page.els.dtsEac3.attrs["aria-checked"], "false");
  assert.strictEqual(page.els.sDtsEac3.textContent, "Off");
  await click(page, "dtsEac3");
  assert.deepStrictEqual(serviceCalls(page), ['setDtsEac3 {"enabled":true}']);
  assert.strictEqual((await render(fx("cx"))).els.rxEac3Row.hidden, true);
  assert.strictEqual((await render(Object.assign(fx("c1-03.53.45-hd44"), { hookInstalled: true, dtsEac3Available: true }))).els.rxEac3Row.hidden, true);
  assert.strictEqual((await render(fx("w25-c5"))).els.rxEac3Row.hidden, true);
});

test("a CX or C1 with Decode TrueHD registered plays the TrueHD sample, and no other clip", async function () {
  var s = Object.assign(fx("cx"), { hookInstalled: true, c1TrueHdAvailable: true, c1TrueHdRequested: true, c1TrueHdReady: true });
  var page = await render(s);
  assert.strictEqual(page.els.btnCheck.hidden, false);
  await click(page, "btnCheck");
  assert.deepStrictEqual(["tGuided", "tNoReceiver", "tThdOnly", "cardTest", "clipsBody"].map(function (id) { return page.els[id].hidden; }),
    [true, true, false, false, false]);
  assert.strictEqual(page.els.btnPlayTrueHd.disabled, false);
  assert.deepStrictEqual(["tSelfTestText", "tSelfTestRow", "sampleMp4", "sampleTs", "sampleM2ts"].map(function (id) { return page.els[id].hidden; }),
    [true, true, true, true, true]);
  assert.deepStrictEqual(serviceCalls(page), []);
  // Before the decoder is registered there is nothing to play.
  var pending = await render(Object.assign({}, s, { c1TrueHdReady: false }));
  assert.deepStrictEqual([pending.els.btnCheck.hidden, pending.els.cardTest.hidden, pending.els.btnPlayTrueHd.disabled], [true, true, true]);
  var c1 = await render(Object.assign(fx("c1-03.53.45-hd44"), { hookInstalled: true, c1TrueHdAvailable: true, c1TrueHdReady: true }));
  assert.deepStrictEqual([c1.els.cardTest.hidden, c1.els.btnPlayTrueHd.disabled, c1.els.sampleMp4.hidden], [false, false, true]);
});

test("Restart TV needs a second press, and moving away resets it", async function () {
  var page = await render(fx("c1-03.53.45-hd44"));
  await click(page, "btnRestart");
  assert.deepStrictEqual(serviceCalls(page), []);
  assert.strictEqual(page.els.btnRestart.textContent, "Press again to restart now");
  page.els.btnRestart.listeners.blur.forEach(function (fn) { fn(); });
  assert.strictEqual(page.els.btnRestart.textContent, "Restart TV");
  await click(page, "btnRestart");
  await click(page, "btnRestart");
  assert.deepStrictEqual(serviceCalls(page), ["rebootTv {}"]);
});

test("full-rate DTS-HD is a switch in the receiver card while a C1 sends DTS-HD", async function () {
  var page = await render(fx("c1-03.53.45-hd44"));
  assert.strictEqual(page.els.rxHbrRow.hidden, false);
  assert.strictEqual(page.els.hbr.attrs["aria-checked"], "false");
  assert.strictEqual(page.els.sHbr.textContent, "Off");
  await click(page, "hbr");
  assert.deepStrictEqual(serviceCalls(page), ['setHd44Hbr {"enabled":true}']);
  assert.strictEqual((await render(fx("c1-03.21.05"))).els.rxHbrRow.hidden, true);
  assert.strictEqual((await render(fx("w25-c5"))).els.rxHbrRow.hidden, true);
});

test("Prevent short dropouts sits under DTS from HDMI devices, on a C1 only", async function () {
  var c1 = Object.assign(fx("c1-03.53.45-hd44"), { hdmiDtsRequested: true, hdmiDtsInput: 2, hdmiDtsReady: true, hdmiDtsList: "hdmi2: DTS and DTS-HD", hdmiHoldRefusal: "" });
  var page = await render(c1);
  assert.deepStrictEqual([page.els.rxHdmiHoldRow.hidden, page.els.hdmiHold.attrs["aria-checked"], page.els.hdmiHold.disabled, page.els.sHdmiHold.textContent], [false, "false", false, "Off"]);
  await click(page, "hdmiHold");
  assert.deepStrictEqual(serviceCalls(page), ['setHdmiHold {"enabled":true}']);
  page = await render(Object.assign({}, c1, { hdmiHoldRequested: true, hdmiHoldReady: true }));
  assert.deepStrictEqual([page.els.hdmiHold.attrs["aria-checked"], page.els.sHdmiHold.textContent], ["true", "On for HDMI 2"]);
  await click(page, "hdmiHold");
  assert.deepStrictEqual(serviceCalls(page), ['setHdmiHold {"enabled":false}']);
  page = await render(Object.assign({}, c1, { hdmiDtsRequested: false, hdmiDtsInput: 0, hdmiDtsReady: false, hdmiHoldRefusal: "Turn on DTS from HDMI devices first." }));
  assert.deepStrictEqual([page.els.hdmiHold.disabled, page.els.sHdmiHold.textContent], [true, "Turn on DTS from HDMI devices first."]);
  for (var other of [fx("w25-c5"), fx("cx"), Object.assign({}, c1, { otaId: "HE_DTV_W21U_AFADATAA" })])
    assert.strictEqual((await render(other)).els.rxHdmiHoldRow.hidden, true);
});

test("DTS from HDMI devices on a C1 takes one of the four inputs", async function () {
  var c1 = Object.assign(fx("c1-03.53.45-hd44"), { hdmiDtsInput: 0, hdmiDtsRefusal: "" });
  function inputs(page) { return [1, 2, 3, 4].filter(function (n) { return page.els["hdmiDtsIn" + n].attrs["aria-checked"] === "true"; }); }
  var page = await render(c1);
  assert.deepStrictEqual([page.els.rxHdmiDtsRow.hidden, page.els.hdmiDts.attrs["aria-checked"], page.els.hdmiDtsInputs.hidden, inputs(page)], [false, "false", false, [1]]);
  assert.match(page.els.sHdmiDtsDesc.textContent, /Works on one C1/);
  // Off: the pick only waits for the switch.
  await click(page, "hdmiDtsIn3");
  assert.deepStrictEqual([inputs(page), serviceCalls(page)], [[3], []]);
  await click(page, "hdmiDts");
  assert.deepStrictEqual(serviceCalls(page), ['setHdmiDts {"enabled":true,"input":3}'], "and no Show DTS tracks in apps");
  // On: another input is a change at once, the same one is not.
  page = await render(Object.assign({}, c1, { hdmiDtsRequested: true, hdmiDtsInput: 2, hdmiDtsReady: true, hdmiDtsList: "hdmi2: DTS and DTS-HD" }));
  assert.deepStrictEqual([page.els.hdmiDts.attrs["aria-checked"], inputs(page), page.els.sHdmiDts.textContent], ["true", [2], "On. HDMI 2 can send DTS and DTS-HD"]);
  await click(page, "hdmiDtsIn2");
  assert.deepStrictEqual(serviceCalls(page), []);
  await click(page, "hdmiDtsIn4");
  await click(page, "hdmiDts");
  assert.deepStrictEqual(serviceCalls(page), ['setHdmiDts {"enabled":true,"input":4}', 'setHdmiDts {"enabled":false}']);
  // Greyed out with the reason, and no input to pick.
  page = await render(Object.assign({}, c1, { hdmiDtsRefusal: "Pick DTS-HD on the Sound screen first." }));
  assert.deepStrictEqual([page.els.hdmiDts.disabled, page.els.hdmiDtsInputs.hidden, page.els.sHdmiDts.textContent], [true, true, "Pick DTS-HD on the Sound screen first."]);
  // webOS 25 has no input to pick, a CX and a TV with the LM21U chip have no switch.
  page = await render(Object.assign(fx("w25-c5"), { hdmiDtsAvailable: true }));
  assert.deepStrictEqual([page.els.rxHdmiDtsRow.hidden, page.els.hdmiDtsInputs.hidden], [false, true]);
  assert.match(page.els.sHdmiDtsDesc.textContent, /basic DTS to a receiver on optical or ARC/);
  assert.strictEqual((await render(fx("cx"))).els.rxHdmiDtsRow.hidden, true);
  assert.strictEqual((await render(Object.assign({}, c1, { otaId: "HE_DTV_W21U_AFADATAA" }))).els.rxHdmiDtsRow.hidden, true);
});

test("a C1 on an untested firmware shows DTS picked and DTS-HD greyed with the reason", async function () {
  var els = (await render(fx("c1-03.21.05"))).els;
  assert.strictEqual(els["rxTile-dts"].attrs["aria-checked"], "true");
  assert.strictEqual(els["rxTile-off"].attrs["aria-checked"], "false");
  assert.strictEqual(els["rxTile-dtshd"].disabled, true);
  assert.strictEqual(els["rxNote-dtshd"].textContent, "Not tested on firmware 03.21.05 yet.");
  assert.strictEqual(els.rxChecks.hidden, false);
  assert.strictEqual(els.testedBlock.hidden, false);
  assert.strictEqual(els.stActive.textContent, "On");
});

test("a TV with native DTS gets no Sound or Volume tile, and nothing to turn on", async function () {
  var els = (await render(fx("native"))).els;
  assert.strictEqual(els.cardReceiver.hidden, true);
  assert.strictEqual(els.tileSound.hidden, true);
  assert.strictEqual(els.tileVolume.hidden, true);
  assert.strictEqual(els.hero.attrs["data-state"], "native");
  assert.deepStrictEqual(["btnEnable", "btnDisable", "btnCheck", "btnVerdict"].map(function (id) { return els[id].hidden; }), [true, true, true, true]);
});

test("C1 DTS-HD loads a kernel module, so it takes a second press", async function () {
  var page = await render(fx("c1-03.53.45-hd44"));
  // From DTS-HD back to DTS: one press, DTS-HD off and passthrough left on.
  await click(page, "rxTile-dts");
  assert.deepStrictEqual(serviceCalls(page), ['setHd44Passthrough {"enabled":false}']);
  // From DTS to DTS-HD on a kernel it fits: the first press only asks to press again.
  page = await render(Object.assign(fx("c1-03.21.05"), { hd44Available: true }));
  await click(page, "rxTile-dtshd");
  assert.deepStrictEqual(serviceCalls(page), []);
  assert.match(page.els["rxNote-dtshd"].textContent, /Press again/);
  await click(page, "rxTile-dtshd");
  assert.deepStrictEqual(serviceCalls(page), ['setHd44Passthrough {"enabled":true}']);
});

test("webOS 25 DTS-HD from Off turns passthrough on first", async function () {
  var page = await render(fx("w25-c5"));
  await click(page, "rxTile-dtshd");
  assert.deepStrictEqual(serviceCalls(page), [
    'setPassthrough {"enabled":true}', 'setPassthrough {"enabled":true,"hd":true}']);
  // The change's own message stays on screen: the refresh after it is quiet.
  assert.strictEqual(page.els.toast.textContent, "ok");
});

test("webOS 25 DTS-HD on an untested LG sink: the note says why, two presses send the opt-in", async function () {
  var page = await render(Object.assign(fx("w25-c5"), { passthroughSinkOk: false }));
  assert.strictEqual(page.els["rxTile-dtshd"].disabled, false);
  assert.strictEqual(page.els["rxNote-dtshd"].textContent, "This TV's LG audio sink build is not on the tested list. Press twice to try it at your own risk.");
  assert.strictEqual(page.els["rxNote-dtshd"].className, "tile__note tile__note--warn");
  await click(page, "rxTile-dtshd");
  assert.deepStrictEqual(serviceCalls(page), []);
  assert.strictEqual(page.els["rxNote-dtshd"].textContent, "Press again to try it on a TV nobody has tested");
  await click(page, "rxTile-dtshd");
  assert.deepStrictEqual(serviceCalls(page), [
    'setPassthrough {"enabled":true}', 'setPassthrough {"enabled":true,"hd":true,"tryUntestedSink":true}']);
  // While it is tried, the choice says so in the warning style.
  var on = await render(Object.assign(fx("w25-c5"), { passthroughRequested: true, passthroughHdRequested: true,
    passthroughOutput: "external_arc passThrough", passthroughHdReady: true, passthroughSinkOk: false, passthroughSinkForced: true }));
  assert.strictEqual(on.els["rxTile-dtshd"].attrs["aria-checked"], "true");
  assert.strictEqual(on.els["rxNote-dtshd"].textContent, "Trying it: not tested on this TV.");
  assert.strictEqual(on.els["rxNote-dtshd"].className, "tile__note tile__note--warn");
});

test("C1 DTS-HD on untested LG libraries: two presses send the opt-in", async function () {
  var page = await render(Object.assign(fx("c1-03.21.05"), { hd44Available: true, hd44Match: false }));
  assert.strictEqual(page.els["rxTile-dtshd"].disabled, false);
  assert.strictEqual(page.els["rxNote-dtshd"].textContent, "This TV's LG audio libraries are not on the tested list. Press twice to try it at your own risk.");
  await click(page, "rxTile-dtshd");
  assert.deepStrictEqual(serviceCalls(page), []);
  await click(page, "rxTile-dtshd");
  assert.deepStrictEqual(serviceCalls(page), ['setHd44Passthrough {"enabled":true,"tryUntested":true}']);
});

test("the report screen asks the service for this TV's profile and fills the rows", async function () {
  var page = await render(fx("c1-03.21.05"));
  await click(page, "btnRxReport");
  assert.deepStrictEqual(serviceCalls(page), ['report {"profile":"webos6-armel-gst116"}']);
  assert.strictEqual(page.els.screenReport.hidden, false);
  assert.strictEqual(page.els.home.hidden, true);
});

test("the DTS:X switch shows on any TV whose arccontroller reads an env file, a C4 with LG's DTS included", async function () {
  var off = await render(Object.assign({}, fx("native"), { dtsxAvailable: true, dtsxRequested: false, dtsxActive: false }));
  assert.strictEqual(off.els.cardDtsx.hidden, false);
  assert.strictEqual(off.els.sDtsx.textContent, "Off");
  assert.strictEqual(off.els.dtsx.attrs["aria-checked"], "false");
  function sent(page) { return serviceCalls(page).filter(function (c) { return /^setDtsx /.test(c); }); }
  // Not on the tested list: the first press only asks, and moving away takes it back.
  await click(off, "dtsx");
  assert.match(off.els.sDtsx.textContent, /^Press again to try it/);
  off.els.dtsx.listeners.blur.forEach(function (fn) { fn.call(off.els.dtsx); });
  assert.strictEqual(off.els.sDtsx.textContent, "Off");
  await click(off, "dtsx");
  assert.deepStrictEqual(sent(off), []);
  await click(off, "dtsx");
  assert.deepStrictEqual(sent(off), ['setDtsx {"enabled":true}']);

  var tested = await render(Object.assign({}, fx("w25-c5"), { dtsxAvailable: true, dtsxRequested: false, dtsxActive: false }));
  await click(tested, "dtsx");
  assert.deepStrictEqual(sent(tested), ['setDtsx {"enabled":true}'], "a tested TV needs one press");

  var on = await render(Object.assign({}, fx("w25-c5"), { dtsxAvailable: true, dtsxRequested: true, dtsxActive: true,
    dtsxState: "dtsx 5f5401->5f5403" }));
  assert.strictEqual(on.els.dtsx.attrs["aria-checked"], "true");
  assert.strictEqual(on.els.cardExtras.hidden, false);
  await click(on, "dtsx");
  assert.deepStrictEqual(serviceCalls(on).filter(function (c) { return /^setDtsx /.test(c); }), ['setDtsx {"enabled":false}']);
  assert.strictEqual(on.els.sDtsx.textContent, "On. The receiver lists DTS:X now");

  var none = await render(fx("w25-c5"));
  assert.strictEqual(none.els.cardDtsx.hidden, true);
});

test("Dolby Atmos for HDMI devices sits under the DTS:X switch and calls setEarcMat (issue #104)", async function () {
  var off = await render(Object.assign({}, fx("w25-c5"), { dtsxAvailable: true, dtsxRequested: false, dtsxActive: false }));
  assert.strictEqual(off.els.cardEarcMat.hidden, false);
  assert.strictEqual(off.els.sEarcMat.textContent, "Off. Needs DTS:X to the receiver on");
  await click(off, "earcMat");
  assert.deepStrictEqual(serviceCalls(off).filter(function (c) { return /^setEarcMat /.test(c); }), []);

  var on = await render(Object.assign({}, fx("w25-c5"), { dtsxAvailable: true, dtsxRequested: true, dtsxActive: true,
    dtsxState: "dtsx 5f5401->5f5403" }));
  assert.strictEqual(on.els.earcMat.attrs["aria-checked"], "false");
  await click(on, "earcMat");
  assert.deepStrictEqual(serviceCalls(on).filter(function (c) { return /^setEarcMat /.test(c); }), ['setEarcMat {"enabled":true}']);

  var none = await render(fx("w25-c5"));
  assert.strictEqual(none.els.cardEarcMat.hidden, true);
});

// App jails keep their own copy of our binds until a reboot: a tester's HBO Max kept failing after Uninstall.
test("Disable and Uninstall ask for a TV reboot", async function () {
  var page = await render(fx("w25-c5"));
  await click(page, "btnDisable");
  assert.match(page.els.toast.textContent, /^DTS disabled\. Reboot the TV/);
  await click(page, "btnUninstall");
  assert.match(page.els.toast.textContent, /^Uninstalled\. Reboot the TV/);
});

var OFFER = { returnValue: true, latest: "2.93.10", current: "2.92.0", newer: true,
  ipkUrl: "https://github.com/josippapez/dts_restore_plus/releases/download/webos25-2.93.10/x_all.ipk", ipkHash: "ab".repeat(32) };

test("no update banner when the check says none is newer, or the check fails", async function () {
  var none = await render(fx("w25-c5"), ["btnUpdate"], { answers: { checkUpdate: { returnValue: true, latest: "2.92.0", current: "2.92.0", newer: false } } });
  // The app never touches the banner here, so the stub has not even made it.
  var hidden = function (p) { return !p.els.updateBanner || p.els.updateBanner.hidden; };
  assert.strictEqual(hidden(none), true);
  assert.ok(none.calls.indexOf("checkUpdate {}") !== -1, "the check ran");
  var failed = await render(fx("w25-c5"), ["btnUpdate"], { answers: { checkUpdate: { returnValue: false, errorText: "offline" } } });
  assert.strictEqual(hidden(failed), true);
  assert.doesNotMatch(failed.els.toast.textContent || "", /offline/);
});

test("a newer version shows only the Update pill; the warning shows once it is pressed", async function () {
  var page = await render(fx("w25-c5"), ["btnUpdate"], { answers: { checkUpdate: OFFER } });
  assert.strictEqual(page.els.btnUpdate.hidden, false);
  assert.ok(!page.els.updateBanner || page.els.updateBanner.hidden, "no banner before Update is pressed");
  assert.strictEqual(page.els.updateLatest.textContent, "2.93.10");
  await click(page, "btnUpdate");
  assert.strictEqual(page.els.updateBanner.hidden, false);
  assert.match(HTML, /The app closes while it updates\. While DTS is on, the TV finishes the update by itself and says when it's done\./);
  assert.strictEqual(page.els.btnUpdate.hidden, false);
  assert.strictEqual(page.els.updateLatest.textContent, "2.93.10");
  assert.match(HTML, /id="btnUpdate"[^>]* data-nav/);
});

async function clickEl(el) {
  el.listeners.click.forEach(function (fn) { fn.call(el); });
  await settle();
}
function testBuild(version, tvs, extra) {
  return Object.assign({ version: version, installed: false, tvs: tvs, title: "About " + version, text: "For some TVs.",
    ipkUrl: "https://github.com/x/" + version + ".ipk", ipkHash: "cd".repeat(32) }, extra || {});
}

test("Test versions lists the builds for this TV and installs the one that is pressed", async function () {
  var items = [testBuild("2.124.903", ["c1"]), testBuild("2.124.902", ["w25"]), testBuild("2.124.901", ["w25", "c2"], { installed: true })];
  var opts = { answers: { testVersions: { returnValue: true, items: items }, installTestVersion: { returnValue: true, started: true } } };
  var page = await render(fx("w25-c5"), ["btnTestVersions"], opts);
  await click(page, "btnTestVersions");
  assert.strictEqual(page.els.screenTestVersions.hidden, false);
  var cards = page.els.testVersionsList.children;
  assert.deepStrictEqual(cards.map(function (c) { return c.children[0].textContent; }), ["About 2.124.902", "About 2.124.901"]);
  var buttons = cards.map(function (c) { return c.children[2].children[0]; });
  assert.deepStrictEqual(buttons.map(function (b) { return b.textContent; }), ["Install 2.124.902", "2.124.901 is installed"]);
  await clickEl(buttons[1]);
  assert.notStrictEqual(buttons[0].disabled, true, "the installed one does nothing");
  await clickEl(buttons[0]);
  assert.deepStrictEqual(serviceCalls(page).filter(function (c) { return /^install/.test(c); }),
    ["installTestVersion " + JSON.stringify({ ipkUrl: items[1].ipkUrl, ipkHash: items[1].ipkHash })]);
  assert.strictEqual(page.els.testVersionsLine.textContent, "Starting the update…");
  assert.deepStrictEqual(buttons.map(function (b) { return b.disabled; }), [true, true]);
});

test("Test versions says when there is none for this TV, the list can't be read, or the install doesn't start", async function () {
  var none = await render(fx("w25-c5"), [], { answers: { testVersions: { returnValue: true, items: [testBuild("2.124.903", ["c1"])] } } });
  await click(none, "btnTestVersions");
  assert.strictEqual(none.els.testVersionsLine.textContent, "There's no test version for this TV right now.");
  var offline = await render(fx("w25-c5"), [], { answers: { testVersions: { returnValue: false, errorText: "timed out" } } });
  await click(offline, "btnTestVersions");
  assert.match(offline.els.testVersionsLine.textContent, /^Couldn't get the list\. Check that the TV is online.*\(timed out\)$/);
  var refused = await render(fx("w25-c5"), [], { answers: { testVersions: { returnValue: true, items: [testBuild("2.124.902", ["w25"])] },
    installTestVersion: { returnValue: false, errorText: "no space" } } });
  await click(refused, "btnTestVersions");
  var b = refused.els.testVersionsList.children[0].children[2].children[0];
  await clickEl(b);
  assert.strictEqual(refused.els.testVersionsLine.textContent, "The update could not start: no space");
  assert.strictEqual(b.disabled, false);
});

test("coming back to the app, and Check again, look for a new version", async function () {
  var opts = { answers: { checkUpdate: { returnValue: true, latest: "2.92.0", current: "2.92.0", newer: false } } };
  var page = await render(fx("w25-c5"), ["btnUpdate"], opts);
  function checks() { return page.calls.filter(function (c) { return c === "checkUpdate {}"; }).length; }
  assert.strictEqual(checks(), 1);
  await page.visible(false);
  assert.strictEqual(checks(), 1, "not while the app is in the background");
  opts.answers.checkUpdate = OFFER;
  await page.visible(true);
  assert.strictEqual(checks(), 2);
  assert.strictEqual(page.els.btnUpdate.hidden, false);
  await click(page, "btnRefresh");
  assert.strictEqual(checks(), 3);
});

test("coming back from the TV's settings reads the sound output again", async function () {
  var status = Object.assign({}, fx("w25-c5"), { passthroughOutput: "external_arc auto" });
  var page = await render(status);
  assert.match(page.els["rxNote-dtshd"].textContent, /^The TV says Digital Sound Output is on Auto\./);
  // LG's settings only take the focus, the page stays visible under them.
  status.passthroughOutput = "external_arc passThrough";
  await page.focus();
  assert.strictEqual(page.els["rxNote-dtshd"].textContent, "");
});

test("Update now sends back exactly what the check offered, and a refusal shows on the banner", async function () {
  var page = await render(fx("w25-c5"), ["btnUpdate"], { answers: { checkUpdate: OFFER } });
  await click(page, "btnUpdate");
  var sent = serviceCalls(page).filter(function (c) { return c.indexOf("installUpdate ") === 0; });
  assert.deepStrictEqual(sent.map(function (c) { return JSON.parse(c.slice(14)); }), [{ ipkUrl: OFFER.ipkUrl, ipkHash: OFFER.ipkHash }]);
  assert.strictEqual(page.els.btnUpdate.disabled, true);
  var refused = await render(fx("w25-c5"), ["btnUpdate"], { answers: { checkUpdate: OFFER, installUpdate: { returnValue: false, errorText: "refused" } } });
  await click(refused, "btnUpdate");
  assert.match(refused.els.updateProgress.textContent, /could not start: refused/);
  assert.strictEqual(refused.els.btnUpdate.disabled, false);
});

function sleep(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }
function heroOf(page) {
  var e = page.els;
  return { state: e.hero.attrs["data-state"], title: e.heroTitle.textContent,
    buttons: ["btnCheck", "btnEnable", "btnDisable", "btnVerdict", "btnForce", "btnTellUs"].filter(function (id) { return e[id].hidden === false; }) };
}

test("a call lost as the service shut down is sent once more; only a denied call shows the permission fix", async function () {
  var off = Object.assign({}, fx("w25-c5"), { active: false });
  var lost = { returnValue: false, errorCode: -1, errorText: "Message not processed." };
  var count = function (page) { return page.calls.filter(function (c) { return c === "enable {}"; }).length; };
  var permShown = function (page) { return !!page.els.permBlock && page.els.permBlock.hidden === false; };

  var once = await render(off, [], { answers: { enable: [lost, { returnValue: true, profile: "webos25-armel-gst124" }] } });
  await click(once, "btnEnable");
  assert.strictEqual(count(once), 2);
  assert.doesNotMatch(once.els.toast.textContent, /failed/);
  assert.strictEqual(permShown(once), false);

  var twice = await render(off, [], { answers: { enable: [lost] } });
  await click(twice, "btnEnable");
  assert.strictEqual(count(twice), 2, "sent once more, not again and again");
  assert.match(twice.els.toast.textContent, /Message not processed/);
  assert.strictEqual(permShown(twice), false);

  var denied = await render(off, [], { answers: { enable: [{ returnValue: false, errorText: 'Denied method call "exec" for category "/"' }] } });
  await click(denied, "btnEnable");
  assert.strictEqual(count(denied), 1);
  assert.strictEqual(permShown(denied), true);
});

test("the home card maps the status: on, off, refresh, unsupported", async function () {
  var base = fx("w25-c5");
  var on = heroOf(await render(base));
  assert.deepStrictEqual(on, { state: "on", title: "DTS and TrueHD sound is on", buttons: ["btnCheck", "btnDisable"] });

  var off = await render(Object.assign({}, base, { active: false }));
  assert.deepStrictEqual(heroOf(off), { state: "off", title: "DTS and TrueHD sound is off", buttons: ["btnEnable"] });
  assert.strictEqual(off.els.btnEnable.textContent, "Turn on");
  await click(off, "btnEnable");
  assert.ok(off.calls.indexOf("enable {}") !== -1, "Turn on is Enable");

  var stale = await render(Object.assign({}, base, { hookStale: true }));
  assert.deepStrictEqual(heroOf(stale), { state: "refresh", title: "One more step to finish the update", buttons: ["btnEnable", "btnDisable"] });
  assert.strictEqual(stale.els.btnEnable.textContent, "Apply");
  assert.strictEqual(stale.els.hookStaleNote.hidden, false);
  var payload = await render(Object.assign({}, base, { active: false, payloadStale: true, payloadStaleReason: "The decoders are older." }));
  assert.strictEqual(heroOf(payload).state, "refresh");
  assert.strictEqual(payload.els.payloadStaleReason.textContent, "The decoders are older.");

  var untested = await render(Object.assign({}, base, { supported: false, verified: false, active: false, verdict: "unverified", canForce: true }));
  assert.deepStrictEqual(heroOf(untested), { state: "try", title: "You can try DTS on this TV", buttons: ["btnForce"] });
  assert.strictEqual(untested.els.forceWarning.hidden, false);
  assert.deepStrictEqual([untested.els.stActive.hidden, untested.els.verdictReason.hidden], [true, true]);
  // It takes a second press, and a report is asked for only after that.
  await click(untested, "btnForce");
  assert.deepStrictEqual(serviceCalls(untested), []);
  assert.strictEqual(untested.els.btnForce.textContent, "Press again to turn it on");
  await click(untested, "btnForce");
  assert.deepStrictEqual(serviceCalls(untested), ['enable {"force":true}']);
  var refused = await render(Object.assign({}, base, { supported: false, active: false, verdict: "refused", canForce: false }));
  assert.deepStrictEqual(heroOf(refused).buttons, ["btnVerdict"]);
  assert.strictEqual(refused.els.verdictBlock.hidden, true);
  await click(refused, "btnVerdict");
  assert.strictEqual(refused.els.verdictBlock.hidden, false);
  assert.match(refused.els.verdictReport.textContent, /^PRODUCT_ID=OLED77C51LA\n/);
  var tried = await render(Object.assign({}, base, { verified: false, verdict: "forced" }));
  assert.deepStrictEqual(heroOf(tried).buttons, ["btnCheck", "btnDisable", "btnTellUs"]);
  assert.match(tried.els.heroText.textContent, /Send a report, also when it works/);
  await click(tried, "btnTellUs");
  assert.strictEqual(tried.els.screenReport.hidden, false);

  // Installed again while the TV still cleans up: no button, and no report to send.
  var later = [];
  var wait = Object.assign({}, base, { supported: false, verified: false, active: false, hookInstalled: false, verdict: "unverified", canForce: true, cleaningUp: true });
  var cleaning = await render([wait, wait, Object.assign({}, base, { active: false, hookInstalled: false })], [], { later: later });
  assert.deepStrictEqual(heroOf(cleaning), { state: "cleaning", title: "One moment, the TV is cleaning up", buttons: [] });
  assert.strictEqual(cleaning.els.forceWarning.hidden, true);
  assert.match(cleaning.els.stActive.textContent, /Checking again/);
  assert.strictEqual(cleaning.els.toast.textContent, "The TV is cleaning up");
  // It looks again by itself until the TV is done.
  assert.strictEqual(later.length, 1);
  later[0]();
  await sleep(50);
  assert.strictEqual(heroOf(cleaning).state, "cleaning");
  assert.strictEqual(later.length, 2);
  later[1]();
  await sleep(50);
  assert.deepStrictEqual(heroOf(cleaning), { state: "off", title: "DTS and TrueHD sound is off", buttons: ["btnEnable"] });
  assert.strictEqual(later.length, 2);
});

test("an app update is finished by itself when the app opens", async function () {
  var waiting = Object.assign({}, fx("w25-c5"), { payloadStale: true, payloadStaleFiles: ["libgstdovifel.so"], updateWaiting: true });
  var done, answers = { finishUpdate: new Promise(function (r) { done = r; }) };
  var status = Object.assign({}, waiting);
  var page = await render(status, ["tileMore"], { answers: answers });
  assert.deepStrictEqual(heroOf(page), { state: "cleaning", title: "Finishing the update", buttons: [] });
  assert.deepStrictEqual(serviceCalls(page), ["finishUpdate {}"]);
  await press(page, "btnTest");
  assert.strictEqual(page.els.toast.textContent, "Finishing the update, one moment…", "nothing that changes the TV runs meanwhile");
  // The TV uses the new files now.
  Object.assign(status, { payloadStale: false, payloadStaleFiles: [], updateWaiting: false });
  done({ returnValue: true, finished: true });
  await settle();
  assert.strictEqual(heroOf(page).state, "on");
  assert.strictEqual(page.els.toast.textContent, "The update is in use now");
  await page.focus();
  assert.deepStrictEqual(serviceCalls(page), ["finishUpdate {}"], "once");

  // Nothing to finish by itself: DTS is off, or the TV would refuse. The card asks, as before.
  page = await render(Object.assign({}, waiting, { active: false, updateWaiting: false }));
  assert.deepStrictEqual([heroOf(page).state, serviceCalls(page)], ["refresh", []]);
});

test("an update that could not be finished keeps Apply, and turning a switch on tries it again first", async function () {
  var status = Object.assign({}, fx("w25-c5"), { payloadStale: true, payloadStaleFiles: ["libgstdovifel.so"], updateWaiting: true,
    dvFelAvailable: true, dvFelRequested: false });
  var no = { returnValue: false, errorText: "No room" };
  var mock = { finishUpdate: [no, no, { returnValue: true, finished: true }] };
  var page = await render(status, [], { answers: mock });
  assert.deepStrictEqual(heroOf(page), { state: "refresh", title: "One more step to finish the update", buttons: ["btnEnable", "btnDisable"] });
  assert.strictEqual(page.els.toast.textContent, "The update isn't in use yet: No room");
  await click(page, "dvFel");
  assert.deepStrictEqual(serviceCalls(page), ["finishUpdate {}", "finishUpdate {}"], "the switch waits for it");
  await click(page, "dvFel");
  assert.deepStrictEqual(serviceCalls(page).slice(2), ["finishUpdate {}", 'setDvFel {"enabled":true}']);
  // Turning one off needs no new files.
  page = await render(Object.assign({}, status, { dvFelRequested: true, dvFelReady: true }), [], { answers: { finishUpdate: no } });
  await click(page, "dvFel");
  assert.deepStrictEqual(serviceCalls(page), ["finishUpdate {}", 'setDvFel {"enabled":false}']);
});

// disableBackHistoryAPI is set, so the TV leaves Back to the app on every screen (#189).
test("Back on the home screen asks the TV to close the app, on other screens it goes back", async function () {
  var page = await render(fx("w25-c5")), asked = 0;
  var back = function () { page.docKey.forEach(function (fn) { fn({ keyCode: 461, preventDefault: function () {} }); }); };
  page.window.PalmSystem = { platformBack: function () { asked++; } };
  await click(page, "tileMore");
  back();
  assert.deepStrictEqual([page.els.home.hidden, asked], [false, 0]);
  back();
  assert.deepStrictEqual([page.els.home.hidden, asked], [false, 1]);
  delete page.window.PalmSystem;
  back();
});

test("the home tiles open their screens, and Back puts the focus on the tile that opened it", async function () {
  var page = await render(Object.assign({}, fx("w25-c5"), { passthroughRequested: true, passthroughOutput: "external_arc passThrough" }));
  var focused = function (id) { return page.els[id].classList.contains("is-focused"); };
  await click(page, "tileSound");
  assert.strictEqual(page.els.screenSound.hidden, false);
  assert.strictEqual(page.els.home.hidden, true);
  assert.strictEqual(focused("rxTile-dts"), true, "Sound opens on the picked choice");
  await click(page, "btnSoundBack");
  assert.strictEqual(page.els.screenSound.hidden, true);
  assert.strictEqual(page.els.home.hidden, false);
  assert.strictEqual(focused("tileSound"), true);

  // Volume has its own screen, apart from More settings; the remote's Back key goes back too.
  await click(page, "tileVolume");
  assert.deepStrictEqual([page.els.screenVolume.hidden, page.els.screenSettings.hidden], [false, true]);
  assert.strictEqual(focused("gDtsUp"), true);
  page.docKey.forEach(function (fn) { fn({ keyCode: 461, preventDefault: function () {} }); });
  assert.strictEqual(page.els.screenVolume.hidden, true);
  assert.strictEqual(focused("tileVolume"), true);
  await click(page, "tileMore");
  assert.deepStrictEqual([page.els.screenVolume.hidden, page.els.screenSettings.hidden], [true, false]);
  assert.strictEqual(focused("btnDetails"), true);
  await click(page, "btnSettingsBack");
  assert.strictEqual(focused("tileMore"), true);
  await click(page, "tileVolume");
  await click(page, "btnVolumeBack");
  assert.strictEqual(focused("tileVolume"), true);

  // Check it works from the card; from Sound, Back to Sound and Done to home.
  await click(page, "btnCheck");
  assert.strictEqual(page.els.screenTest.hidden, false);
  await click(page, "btnTestBack");
  assert.strictEqual(focused("btnCheck"), true);
  await click(page, "tileSound");
  await click(page, "btnRxTest");
  await click(page, "btnTestBack");
  assert.strictEqual(page.els.screenSound.hidden, false);
  assert.strictEqual(focused("btnRxTest"), true);
  await click(page, "btnRxReport");
  await click(page, "btnReportBack");
  assert.strictEqual(focused("btnRxReport"), true);
  await click(page, "btnRxTest");
  await click(page, "btnTHome");
  assert.strictEqual(page.els.home.hidden, false);
  assert.strictEqual(focused("tileSound"), true);
});

test("a tile is hidden when its feature is not on this TV", async function () {
  var w25 = (await render(fx("w25-c5"))).els;
  assert.deepStrictEqual([w25.tileSound.hidden, w25.tileVolume.hidden], [false, false]);
  assert.strictEqual(w25.tileSoundSum.textContent, "The TV decodes DTS and TrueHD.");
  assert.strictEqual(w25.tileVolumeSum.textContent, "DTS and TrueHD play at their normal level.");
  // Volume only exists on webOS 25; the C1 still has Sound.
  var c1 = (await render(fx("c1-03.21.05"))).els;
  assert.deepStrictEqual([c1.tileSound.hidden, c1.tileVolume.hidden], [false, true]);
  var native = (await render(fx("native"))).els;
  assert.deepStrictEqual([native.tileSound.hidden, native.tileVolume.hidden], [true, true]);
});

test("Where do you listen only guides: it follows the sound output, and the tiles still drive the setting", async function () {
  var arc = (await render(Object.assign({}, fx("w25-c5"), { passthroughRequested: true, passthroughOutput: "external_arc passThrough" }))).els;
  assert.strictEqual(arc.listenRx.attrs["aria-checked"], "true");
  assert.strictEqual(arc.listenTvText.hidden, true);
  assert.strictEqual(arc.cardReceiver.hidden, false);
  var speakers = await render(Object.assign({}, fx("w25-c5"), { passthroughOutput: "tv_speaker pcm" }));
  assert.strictEqual(speakers.els.listenTv.attrs["aria-checked"], "true");
  assert.strictEqual(speakers.els.listenTvText.hidden, false);
  // On the TV's speakers there is nothing to send: no tiles, no setup panel, Report still there.
  assert.deepStrictEqual([speakers.els.cardReceiver.hidden, speakers.els.rxPanel.hidden, speakers.els.listenTvActions.hidden], [true, true, false]);
  await click(speakers, "btnListenReport");
  assert.strictEqual(speakers.els.screenReport.hidden, false);
  await click(speakers, "btnReportBack");
  await click(speakers, "listenRx");
  assert.deepStrictEqual([speakers.els.cardReceiver.hidden, speakers.els.rxPanel.hidden], [false, false]);
  assert.strictEqual(speakers.els.listenRx.attrs["aria-checked"], "true");
  assert.strictEqual(speakers.els.listenTvText.hidden, true);
  assert.deepStrictEqual(serviceCalls(speakers).filter(function (c) { return !/^report /.test(c); }), [], "picking where you listen sets nothing");
  await click(speakers, "rxTile-dts");
  assert.deepStrictEqual(serviceCalls(speakers).filter(function (c) { return !/^report /.test(c); }), ['setPassthrough {"enabled":true,"hd":false}']);
});

test("volume saves on its own a moment after the last press, with no Save button", async function () {
  assert.doesNotMatch(HTML, /btnSaveGain|Save audio settings/);
  var page = await render(fx("w25-c5"));
  await click(page, "gDtsUp");
  await click(page, "gDtsUp");
  await click(page, "pThdUp");
  assert.strictEqual(page.els.gainDts.textContent, "+1 dB");
  assert.strictEqual(page.els.tileVolumeSum.textContent, "DTS +1 dB, TrueHD 0 dB.");
  assert.deepStrictEqual(serviceCalls(page), [], "not saved while still pressing");
  await sleep(900);
  assert.deepStrictEqual(serviceCalls(page), ['setMakeupGain {"dts":1,"truehd":0,"presetDts":"off","presetThd":"light","centerDts":0,"centerThd":0}']);
  assert.match(page.els.gainSaved.textContent, /^Saved/);
});

test("the message about a playing clip goes away by itself", async function () {
  var later = [], half = { rendered: true, url: "a.wav", label: "A, no DRC" };
  var page = await render(fx("w25-c5"), [], { later: later, laterMs: 5200,
    answers: { test: { returnValue: true, pass: true, summary: "ok", results: {} }, abPreview: { returnValue: true, a: half, b: half } } });
  await click(page, "btnCheck");
  await click(page, "btnAb");
  for (var press of [["btnPlayTrueHd", /^Playing truehd sample/], ["btnAbA", /^Playing A, no DRC/]]) {
    later.length = 0;
    await click(page, press[0]);
    assert.match(page.els.toast.textContent, press[1]);
    assert.strictEqual(page.els.toast.hidden, false);
    assert.strictEqual(later.length, 1, press[0]);
    later[0]();
    assert.strictEqual(page.els.toast.hidden, true);
  }
});

test("the A/B render saves a pending volume change first", async function () {
  var page = await render(fx("w25-c5"));
  page.els.btnAb.disabled = false;
  await click(page, "gThdDn");
  await click(page, "btnAb");
  var calls = serviceCalls(page);
  assert.match(calls[0], /^setMakeupGain /);
  assert.deepStrictEqual(calls.slice(1), ['getClip {"clip":"mp4"}', "abPreview {}"]);
});

test("Check it works runs the self-test by itself and shows the answer on a line", async function () {
  var page = await render(fx("w25-c5"), [], { answers: { test: { returnValue: true, pass: true, summary: "ok", results: {} } } });
  await click(page, "btnCheck");
  assert.deepStrictEqual(serviceCalls(page), ['getClip {"clip":"mp4"}', 'getClip {"clip":"truehd"}', "test {}"]);
  assert.strictEqual(page.els.tAuto.textContent, "Checked automatically: DTS and TrueHD play on this TV.");
  // Test again does not run it a second time.
  await click(page, "btnTHome");
  var again = serviceCalls(page).length;
  await click(page, "btnCheck");
  await click(page, "btnTAgain");
  assert.strictEqual(serviceCalls(page).length, again + 1);
  // A TV with nothing of ours to test, or no way to send sound, has nothing to run.
  var c1 = await render(fx("c1-03.21.05"));
  await click(c1, "btnCheck");
  assert.deepStrictEqual(serviceCalls(c1), []);
});

// The test clips aren't in the package. The service gets one from the internet when it is asked for it.
var TESTED = { returnValue: true, pass: true, summary: "ok", results: {} };
function later() { var l = {}; l.answer = new Promise(function (resolve) { l.give = resolve; }); return l; }
function pause(ms) { return new Promise(function (r) { setTimeout(r, ms); }); }
// What the guided test's player was given, "" before the first play.
function played(page) { return typeof page.els.tVideo.src === "string" ? page.els.tVideo.src : ""; }
function clipCalls(page) {
  return page.calls.filter(function (c) { return /^(getClip|test|abPreview) /.test(c); })
    .map(function (c) { return c.replace(/^getClip \{"clip":"(\w+)"\}$/, "$1").replace(" {}", ""); });
}

test("the automatic check gets the two small clips, Run self-test the big ones too, each only once", async function () {
  var page = await render(fx("w25-c5"), [], { answers: { test: TESTED } });
  await click(page, "btnCheck");
  assert.deepStrictEqual(clipCalls(page), ["mp4", "truehd", "test"]);
  await click(page, "btnTest");
  assert.deepStrictEqual(clipCalls(page).slice(3), ["ts", "m2ts", "test"]);
  await click(page, "btnTest");
  assert.deepStrictEqual(clipCalls(page).slice(6), ["test"]);

  // A C2 plays no TrueHD without the switch, and TS only where its TS reader is in use.
  var c2 = await render(Object.assign(fx("c2"), { tsBound: false }), [], { answers: { test: TESTED } });
  await click(c2, "btnCheck");
  await click(c2, "btnTest");
  assert.deepStrictEqual(clipCalls(c2), ["mp4", "test", "test"]);
  var ts = await render(Object.assign(fx("c2"), { tsBound: true }), [], { answers: { test: TESTED } });
  await click(ts, "btnCheck");
  await click(ts, "btnTest");
  assert.deepStrictEqual(clipCalls(ts), ["mp4", "test", "ts", "m2ts", "test"]);
});

test("a Play button gets its own clip, and a second press plays it without asking again", async function () {
  var page = await render(fx("w25-c5"), [], { answers: { test: TESTED } });
  await click(page, "btnCheck");
  await click(page, "btnPlayM2ts");
  await click(page, "btnPlayM2ts");
  assert.deepStrictEqual(clipCalls(page).slice(3), ["m2ts"]);
  assert.strictEqual(page.els.testVideo.src, "payload/testfiles/DTS-HD-MA-5.1.m2ts");
  // The automatic check doesn't run on a C1, so nothing is downloaded before the press.
  var c1 = await render(fx("c1-03.21.05"), ["btnRxTest"]);
  await click(c1, "btnRxTest");
  assert.deepStrictEqual(clipCalls(c1), []);
  await click(c1, "btnTPlay");
  assert.deepStrictEqual(clipCalls(c1), ["mp4"]);
  assert.strictEqual(c1.els.tVideo.src, "payload/testfiles/DTS-in-mp4.mp4");
});

test("a download says what it gets and how big it is, and the clip plays once it is there", async function () {
  var l = later(), page = await render(fx("c1-03.21.05"), ["btnRxTest"], { answers: { getClip: l.answer } });
  await click(page, "btnRxTest");
  await click(page, "btnTPlay");
  assert.notStrictEqual(page.els.toast.textContent, "Getting the test clip, 3 MB…", "a clip that is there answers before this");
  await pause(550);
  assert.deepStrictEqual([page.els.toast.hidden, page.els.toast.textContent], [false, "Getting the test clip, 3 MB…"]);
  assert.deepStrictEqual([page.els.tStep1.hidden, page.els.tStep2.hidden, played(page)], [false, true, ""]);
  l.give({ returnValue: true });
  await settle();
  assert.strictEqual(page.els.toast.hidden, true);
  assert.deepStrictEqual([page.els.tStep2.hidden, played(page)], [false, "payload/testfiles/DTS-in-mp4.mp4"]);

  var auto = later(), c5 = await render(fx("w25-c5"), [], { answers: { getClip: auto.answer, test: TESTED } });
  await click(c5, "btnCheck");
  assert.match(c5.els.tAuto.textContent, /^Checking that DTS and TrueHD play on this TV/);
  await pause(550);
  assert.strictEqual(c5.els.tAuto.textContent, "Getting the test clips, 3 MB…");
  assert.doesNotMatch(c5.els.toast.textContent, /^Getting/, "the automatic check talks on its own line");
  // The button takes over: one self-test in the end, not two.
  await click(c5, "btnTest");
  await pause(550);
  assert.strictEqual(c5.els.toast.textContent, "Getting the test clips, 24 MB…");
  auto.give({ returnValue: true });
  await settle();
  assert.deepStrictEqual(clipCalls(c5).filter(function (c) { return c === "test"; }), ["test"]);
  assert.strictEqual(c5.els.tAuto.textContent, "Checked automatically: DTS and TrueHD play on this TV.");
});

test("nothing starts after a download when the screen was left or another clip was asked for", async function () {
  var l = later(), page = await render(fx("w25-c5"), ["btnTestBack"], { answers: { getClip: l.answer, test: TESTED } });
  await click(page, "btnCheck");
  await click(page, "btnTPlay");
  await pause(550);
  assert.strictEqual(page.els.toast.hidden, false);
  await click(page, "btnTestBack");
  assert.strictEqual(page.els.toast.hidden, true);
  l.give({ returnValue: true });
  await settle();
  assert.strictEqual(played(page), "");
  assert.strictEqual(clipCalls(page).indexOf("test"), -1);

  var dts = later(), c5 = await render(fx("w25-c5"), [], { answers: { test: TESTED,
    getClip: [{ returnValue: false, errorText: "offline" }, dts.answer, { returnValue: true }] } });
  await click(c5, "btnCheck");
  await click(c5, "btnTPlay");
  await click(c5, "btnTPlayThd");
  dts.give({ returnValue: true });
  await settle();
  assert.strictEqual(played(c5), "payload/testfiles/TrueHD-5.1.mkv");
});

test("without the internet the app says so, and the buttons work again", async function () {
  var offline = { returnValue: false, errorText: "The TV can't reach GitHub (ENOTFOUND)." };
  var said = "Couldn't get the test clip. The TV can't reach GitHub (ENOTFOUND). It needs the internet once for this.";
  var page = await render(fx("w25-c5"), [], { answers: { test: TESTED, getClip: [offline, offline, { returnValue: true }] } });
  await click(page, "btnCheck");
  assert.strictEqual(page.els.tAuto.textContent, "The automatic check didn't run. " + said.replace("clip.", "clips."));
  assert.deepStrictEqual(clipCalls(page), ["mp4"]);
  await click(page, "btnTPlay");
  assert.deepStrictEqual([page.els.toast.textContent, page.els.tStep1.hidden], [said, false]);
  await click(page, "btnTPlay");
  assert.strictEqual(page.els.tVideo.src, "payload/testfiles/DTS-in-mp4.mp4");

  var ab = await render(Object.assign(fx("w25-c5"), { dtsPayloadStaged: true }), [], { answers: { getClip: offline } });
  await click(ab, "btnAb");
  assert.deepStrictEqual(clipCalls(ab), ["mp4"]);
  assert.deepStrictEqual([ab.els.toast.textContent, ab.els.abA.textContent, ab.els.btnAb.disabled], ["A/B failed: " + said, "Not run yet", false]);
});

test("a clip the self-test didn't have says so, and the others still count", async function () {
  var res = { returnValue: true, pass: true, summary: "ok", results: { mp4: { verdict: "PASS" }, truehd: { verdict: "PASS" },
    ts: { verdict: "MISSING" }, m2ts: { verdict: "MISSING" } } };
  var page = await render(fx("w25-c5"), [], { answers: { test: res } });
  await click(page, "btnCheck");
  assert.deepStrictEqual(["tRmp4", "tRts", "tRm2ts", "tRtruehd"].map(function (id) { return page.els[id].textContent; }),
    ["PASS (decoded)", "Not downloaded yet", "Not downloaded yet", "PASS (decoded)"]);
  assert.strictEqual(page.els.tAuto.textContent, "Checked automatically: DTS and TrueHD play on this TV.");
});

test("a TV that cannot send to a receiver gets the self-test and the clips, not the guided steps", async function () {
  var page = await render(fx("c2"));
  await click(page, "btnRxTest");
  assert.strictEqual(page.els.tGuided.hidden, true);
  assert.strictEqual(page.els.tNoReceiver.hidden, false);
  assert.strictEqual(page.els.clipsBody.hidden, false);
  assert.ok(page.calls.indexOf("test {}") !== -1);
});

test("More settings has no empty column: one card left takes the whole width", async function () {
  var layout = {};
  var shown = function () { return layout.body.children.filter(function (c) { return !c.hidden; }).map(function (c) { return c.id; }); };
  await render(fx("w25-c5"), [], { settingsLayout: layout });
  assert.deepStrictEqual(shown(), ["cardAppDts", "cardExtras", "cardThisTv"]);
  assert.doesNotMatch(layout.body.className, /screen__body--one/, "a C5 gets two columns");
  await render(fx("native"), [], { settingsLayout: layout });
  assert.deepStrictEqual(shown(), ["cardThisTv"]);
  assert.match(layout.body.className, / screen__body--one$/);
});

test("a switch that can't work is disabled and says why, in place of its state", async function () {
  var s = fx("w25-c5");
  s.active = false;
  s.edidType = "TrueHD";
  var page = (await render(s)).els;
  assert.strictEqual(page.multich.disabled, true);
  assert.strictEqual(page.sMultich.textContent, "Turn on DTS first.");
  assert.strictEqual(page.sMultich.hidden, false);
  assert.strictEqual(page.appDts.disabled, true);
  assert.strictEqual(page.sAppDts.textContent, "Turn on DTS first.");
  assert.strictEqual(page["rxTile-dts"].disabled, true);
  assert.strictEqual(page["rxNote-dts"].textContent, "Turn on DTS first.");
  assert.strictEqual(page.gainNote.textContent, "Turn on DTS first.");
  assert.strictEqual(page.gainNote.hidden, false);
  assert.strictEqual(page.btnAb.disabled, true);
  assert.strictEqual(page.abNote.textContent, "Turn on DTS first.");
  assert.strictEqual(page.btnRxTest.disabled, true);
  assert.strictEqual(page.rxNow.textContent, "Right now: DTS and TrueHD sound is off.");
  var on = (await render(Object.assign(fx("w25-c5"), { edidType: "TrueHD", dtsPayloadStaged: true }))).els;
  assert.strictEqual(on.btnRxTest.disabled, false);
  assert.deepStrictEqual([on.multich.disabled, on.appDts.disabled, on.btnAb.disabled, on.gainNote.hidden], [false, false, false, true]);
  assert.strictEqual(on.sMultich.hidden, true);
});

test("DTS:X is disabled while another arccontroller.env is in place", async function () {
  var s = Object.assign(fx("w25-c5"), { dtsxAvailable: true, dtsxForeign: true });
  var page = await render(s);
  assert.strictEqual(page.els.dtsx.disabled, true);
  assert.match(page.els.sDtsx.textContent, /isn't the app's/);
  assert.strictEqual((await render(Object.assign(s, { dtsxForeign: false }))).els.dtsx.disabled, false);
});

test("the C1's full-rate switch is disabled without the kernel module", async function () {
  var s = fx("c1-03.53.45-hd44");
  var page = (await render(Object.assign(s, { kmodLoaded: false }))).els;
  assert.strictEqual(page.hbr.disabled, true);
  assert.strictEqual(page.sHbr.textContent, "Needs the kernel module, which loads when DTS-HD is on.");
  assert.strictEqual((await render(fx("c1-03.53.45-hd44"))).els.hbr.disabled, false);
});

test("a CX with DTS-HD on offers full-rate before its kernel module loads", async function () {
  var page = await render(Object.assign(fx("cx"), { hd44Available: true, hd44Requested: true, hd44Ddp: true }));
  assert.strictEqual(page.els.rxHbrRow.hidden, false);
  assert.strictEqual(page.els.hbr.disabled, false);
  assert.strictEqual(page.els.sHbr.textContent, "Off");
  await click(page, "hbr");
  assert.deepStrictEqual(serviceCalls(page), ['setHd44Hbr {"enabled":true}']);
  assert.strictEqual((await render(Object.assign(fx("cx"), { hd44Available: true }))).els.rxHbrRow.hidden, true);
});

test("the home card asks for a report only on a TV that can't be tried", async function () {
  var s = Object.assign(fx("w25-c5"), { active: false, verified: false, verdict: "unverified", verdictReason: "No table match.", canForce: true });
  var p = (await render(s)).els;
  assert.deepStrictEqual([p.btnEnable.hidden, p.btnVerdict.hidden, p.verdictReason.hidden, p.btnForce.hidden], [true, true, true, false]);
  p = (await render(Object.assign(s, { canForce: false }))).els;
  assert.deepStrictEqual([p.btnEnable.hidden, p.btnVerdict.hidden, p.verdictReason.hidden, p.btnForce.hidden], [true, false, false, true]);
  var ok = (await render(Object.assign(fx("w25-c5"), { active: false }))).els;
  assert.deepStrictEqual([ok.btnEnable.hidden, ok.btnVerdict.hidden], [false, true]);
});

test("a TV that keeps LG's MKV reader gets the switch, and a reason where it can't help", async function () {
  var on = { mkvFixShow: true, mkvFixSupported: true, mkvFixRequested: false };
  var page = await render(Object.assign(fx("native"), on));
  assert.strictEqual(page.els.cardMkvFix.hidden, false);
  assert.strictEqual(page.els.mkvFix.disabled, false);
  assert.strictEqual(page.els.btnMkvReport.hidden, true);
  assert.match(page.els.heroText.textContent, /nothing to turn on for DTS\. Do MKV films stutter\?/);
  await click(page, "mkvFix");
  assert.deepStrictEqual(serviceCalls(page), ['setMkvFix {"enabled":true}']);
  page = await render(Object.assign(fx("native"), on, { mkvFixSupported: false }));
  assert.strictEqual(page.els.mkvFix.disabled, true);
  assert.match(page.els.sMkvFix.textContent, /Send a report/);
  assert.strictEqual(page.els.btnMkvReport.hidden, false);
  // On but unusable after an update: it can still be turned off, and Remove is offered.
  page = await render(Object.assign(fx("native"), on, { mkvFixSupported: false, mkvFixRequested: true }));
  assert.strictEqual(page.els.mkvFix.disabled, false);
  assert.strictEqual(page.els.btnUninstall.disabled, false);
  page = await render(fx("native"));
  assert.strictEqual(page.els.cardMkvFix.hidden, true);
});

test("the Wi-Fi check is offered on Wi-Fi only, and says what it did", async function () {
  var page = await render(fx("w25-c5"));
  assert.strictEqual(page.els.cardWifiCheck.hidden, true);
  page = await render(Object.assign(fx("native"), { wifiCheckAvailable: true }));
  assert.strictEqual(page.els.cardWifiCheck.hidden, false);
  assert.strictEqual(page.els.sWifiCheck.textContent, "Off");
  await click(page, "wifiCheck");
  assert.deepStrictEqual(serviceCalls(page), ['setWifiCheck {"enabled":true}']);
  // On, now with a cable: it can still be turned off.
  page = await render(Object.assign(fx("w25-c5"), { wifiCheckRequested: true,
    wifiCheckLast: { state: "fine", at: "2026-12-29 18:20", before: 4700, after: null },
    wifiCheckFixed: { state: "fixed", at: "2026-12-29 18:06", before: 13, after: 19000 } }));
  assert.strictEqual(page.els.cardWifiCheck.hidden, false);
  assert.strictEqual(page.els.sWifiCheck.textContent,
    "On. Fine at the last check, 29 Dec, 18:20. Reconnected 29 Dec, 18:06, when it was at 13 KB/s");
  var late = await render(Object.assign(fx("w25-c5"), { wifiCheckRequested: true,
    wifiCheckLast: { state: "fixed", at: "2027-01-01 08:19", before: "late", after: 1852 },
    wifiCheckFixed: { state: "fixed", at: "2027-01-01 08:19", before: "late", after: 1852 } }));
  assert.strictEqual(late.els.sWifiCheck.textContent, "On. Reconnected 1 Jan, 08:19, when most packets came too late");
  await click(page, "wifiCheck");
  assert.deepStrictEqual(serviceCalls(page), ['setWifiCheck {"enabled":false}']);
});

test("every picture the page names ships with the app", function () {
  var names = (HTML.match(/<img src="[^"]+"/g) || []).map(function (s) { return s.slice(10, -1); });
  assert.ok(names.indexOf("img/full-frame-off.svg") >= 0);
  names.forEach(function (n) { assert.ok(fs.existsSync(path.join(APPDIR, n)), n); });
});

test("Send DTS to the receiver is a switch on a C2 that can do it", async function () {
  assert.strictEqual((await render(fx("c2"))).els.rxDtsSendRow.hidden, true);
  var c2 = await render(Object.assign(fx("c2"), { active: true, hookInstalled: true, dtsSendAvailable: true }));
  assert.strictEqual(c2.els.rxDtsSendRow.hidden, false);
  assert.strictEqual(c2.els.sDtsSend.textContent, "Off");
  await click(c2, "dtsSend");
  assert.deepStrictEqual(serviceCalls(c2), ['setDtsSend {"enabled":true}']);
});
