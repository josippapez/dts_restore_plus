/* Luna methods for the in-app update check and install. Split out of service.js; the
 * code is moved as it was. */
"use strict";

var APP_ID = require("./constants").APP_ID;
var SERVICE_DIR = require("./constants").SERVICE_DIR;
var service = require("./runtime").service;

/* ---- Update check and one-press update ----
 * checkUpdate reads the manifest every release publishes (the one Homebrew Channel
 * reads) and answers whether a newer version is out. installUpdate hands that release's
 * .ipk to the Homebrew Channel's own install method. HBC runs as root, so installUpdate
 * takes no URL of its own: it only accepts the URL and hash this process's checkUpdate
 * built from a manifest it fetched, and the URL is always the release asset of the
 * version in that manifest. */
var UPDATE_MANIFEST_URL = "https://github.com/josippapez/dts_restore_plus/releases/latest/download/" + APP_ID + ".manifest.json";
var UPDATE_ASSET_BASE = "https://github.com/josippapez/dts_restore_plus/releases/download/webos25-";
var HBC_INSTALL = "luna://org.webosbrew.hbchannel.service/install";
var UPDATE_HOSTS = /(^|\.)(github\.com|githubusercontent\.com)$/;
var VERSION_RE = /^\d+(\.\d+){1,3}$/;

var updateState = { running: false };      // what installUpdate has seen from HBC so far

/* a.b.c versus x.y.z, number by number: 1 if a is newer, -1 if older, 0 if equal. */
function compareVersions(a, b) {
  var x = String(a).split("."), y = String(b).split(".");
  for (var i = 0; i < Math.max(x.length, y.length); i++) {
    var d = (parseInt(x[i], 10) || 0) - (parseInt(y[i], 10) || 0);
    if (d) return d > 0 ? 1 : -1;
  }
  return 0;
}

/* GET a text body over https, following redirects (GitHub sends the asset to another
 * host). Node 16 here has no fetch. Only GitHub hosts are followed. */
function httpsGetText(url, timeoutMs, hops) {
  return new Promise(function (resolve, reject) {
    var u;
    try { u = new (require("url").URL)(url); } catch (e) { reject(new Error("bad url")); return; }
    if (u.protocol !== "https:" || !UPDATE_HOSTS.test(u.hostname)) { reject(new Error("refused host " + u.hostname)); return; }
    var req = require("https").get(url, { headers: { "User-Agent": "dts-enabler-update-check" } }, function (res) {
      var code = res.statusCode;
      if (code >= 300 && code < 400 && res.headers.location) {
        res.resume();
        if ((hops || 0) >= 5) { reject(new Error("too many redirects")); return; }
        httpsGetText(new (require("url").URL)(res.headers.location, url).toString(), timeoutMs, (hops || 0) + 1).then(resolve, reject);
        return;
      }
      if (code !== 200) { res.resume(); reject(new Error("HTTP " + code)); return; }
      var body = "";
      res.setEncoding("utf8");
      res.on("data", function (c) {
        body += c;
        if (body.length > 65536) { req.destroy(); reject(new Error("manifest too large")); }
      });
      res.on("end", function () { resolve(body); });
      res.on("error", reject);
    });
    req.setTimeout(timeoutMs, function () { req.destroy(new Error("timed out")); });
    req.on("error", reject);
  });
}

/* Fetches the manifest and answers what checkUpdate answers. Every call re-fetches: webOS
 * stops this service a few seconds after a reply, so nothing from an earlier call survives
 * to the next one. */
function fetchOffer() {
  var current = JSON.parse(require("fs").readFileSync(SERVICE_DIR + "/package.json", "utf8")).version;
  return httpsGetText(UPDATE_MANIFEST_URL, 8000).then(function (text) {
    var m = JSON.parse(text);
    var sha = m && m.ipkHash && m.ipkHash.sha256;
    if (!m || m.id !== APP_ID || !VERSION_RE.test(String(m.version)) ||
        m.ipkUrl !== APP_ID + "_" + m.version + "_all.ipk" || !/^[0-9a-f]{64}$/.test(String(sha))) {
      throw new Error("unexpected manifest");
    }
    var res = { returnValue: true, latest: m.version, current: current, newer: compareVersions(m.version, current) > 0 };
    if (res.newer) {
      res.ipkUrl = UPDATE_ASSET_BASE + m.version + "/" + m.ipkUrl;
      res.ipkHash = sha;
    }
    return res;
  });
}

service.register("checkUpdate", function (message) {
  fetchOffer().then(function (res) {
    message.respond(res);
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: "update check failed: " + (e.message || String(e)) });
  });
});

/* Runs HBC's install and reports each of its replies to onMsg(payload). */
function hbcInstall(args, onMsg) {
  var sub = service.subscribe(HBC_INSTALL, { ipkUrl: args.ipkUrl, ipkHash: args.ipkHash, id: APP_ID, subscribe: true });
  sub.on("response", function (m) { onMsg((m && m.payload) || {}); });
  sub.on("cancel", function () { onMsg({ cancelled: true }); });
}

/* installUpdate: {ipkUrl, ipkHash} must be exactly what a fresh manifest fetch offers now.
 * It answers once the install has started; the install runs on, and updateStatus reports
 * it for as long as this service is alive (HBC kills it when the package is replaced). */
service.register("installUpdate", function (message) {
  var p = message.payload || {};
  if (updateState.running) {
    message.respond({ returnValue: false, errorText: "an update is already running" });
    return;
  }
  fetchOffer().then(function (offer) {
    if (!offer.newer || p.ipkUrl !== offer.ipkUrl || p.ipkHash !== offer.ipkHash) {
      message.respond({ returnValue: false, errorText: "refused: not the update this service offered" });
      return;
    }
    updateState = { running: true, statusText: "Starting…" };
    try {
      hbcInstall(offer, function (r) {
        if (r.returnValue === false || r.cancelled && !updateState.finished) {
          updateState = { running: false, failed: true, errorText: r.errorText || "the Homebrew Channel stopped the update" };
        } else if (r.finished) {
          updateState = { running: false, finished: true, statusText: r.statusText || "Finished." };
        } else {
          updateState = { running: true, statusText: r.statusText || updateState.statusText, progress: r.progress };
        }
      });
    } catch (e) {
      updateState = { running: false, failed: true, errorText: e.message || String(e) };
    }
    message.respond({ returnValue: true, started: true });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: "update check failed: " + (e.message || String(e)) });
  });
});

service.register("updateStatus", function (message) {
  message.respond(Object.assign({ returnValue: true }, updateState));
});
