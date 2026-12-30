/* Luna methods for the in-app update check and install. Split out of service.js; the
 * code is moved as it was. */
"use strict";

var APP_ID = require("./constants").APP_ID;
var GITHUB_HOSTS = require("./constants").GITHUB_HOSTS;
var PKG_ID = require("./constants").PKG_ID;
var SERVICE_DIR = require("./constants").SERVICE_DIR;
var rootExec = require("./root-exec").rootExec;
var service = require("./runtime").service;

/* ---- Update check and one-press update ----
 * checkUpdate reads the manifest every release publishes (the one Homebrew Channel
 * reads) and answers whether a newer version is out. installUpdate hands that release's
 * .ipk to the Homebrew Channel's own install method. HBC runs as root, so installUpdate
 * takes no URL of its own: it only accepts the URL and hash this process's checkUpdate
 * built from a manifest it fetched, and the URL is always the release asset of the
 * version in that manifest. installTestVersion does the same with the list of test versions. */
var UPDATE_MANIFEST_URL = "https://github.com/josippapez/dts_restore_plus/releases/latest/download/" + APP_ID + ".manifest.json";
var UPDATE_ASSET_BASE = "https://github.com/josippapez/dts_restore_plus/releases/download/webos25-";
var HBC_INSTALL = "luna://org.webosbrew.hbchannel.service/install";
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
 * host). The TVs' Node has no fetch. Only GitHub hosts are followed. */
function httpsGetText(url, timeoutMs, maxChars, hops) {
  return new Promise(function (resolve, reject) {
    var u;
    try { u = new (require("url").URL)(url); } catch (e) { reject(new Error("bad url")); return; }
    if (u.protocol !== "https:" || !GITHUB_HOSTS.test(u.hostname)) { reject(new Error("refused host " + u.hostname)); return; }
    // Not get(url, options, callback): Node 8 (webOS 5 and 6) doesn't know that form.
    var req = require("https").get({ protocol: u.protocol, hostname: u.hostname, port: u.port, path: u.pathname + u.search,
      headers: { "User-Agent": "dts-enabler-update-check", "Accept-Encoding": "gzip" } }, function (res) {
      var code = res.statusCode;
      if (code >= 300 && code < 400 && res.headers.location) {
        res.resume();
        if ((hops || 0) >= 5) { reject(new Error("too many redirects")); return; }
        httpsGetText(new (require("url").URL)(res.headers.location, url).toString(), timeoutMs, maxChars, (hops || 0) + 1).then(resolve, reject);
        return;
      }
      if (code !== 200) { res.resume(); reject(new Error("HTTP " + code)); return; }
      var body = "", text = res;
      if (res.headers["content-encoding"] === "gzip") {
        text = res.pipe(require("zlib").createGunzip());
        text.on("error", reject);
      }
      text.setEncoding("utf8");
      text.on("data", function (c) {
        body += c;
        if (body.length > maxChars) { req.destroy(); reject(new Error("answer too large")); }
      });
      text.on("end", function () { resolve(body); });
      res.on("error", reject);
    });
    req.setTimeout(timeoutMs, function () { req.destroy(new Error("timed out")); });
    req.on("error", reject);
  });
}

function installedVersion() {
  return JSON.parse(require("fs").readFileSync(SERVICE_DIR + "/package.json", "utf8")).version;
}

/* Fetches the manifest and answers what checkUpdate answers. Every call re-fetches: webOS
 * stops this service a few seconds after a reply, so nothing from an earlier call survives
 * to the next one. */
function fetchOffer() {
  var current = installedVersion();
  return httpsGetText(UPDATE_MANIFEST_URL, 8000, 65536).then(function (text) {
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

/* ---- Test versions ----
 * The builds somebody has to try before their change goes into a release: GitHub pre-releases
 * with a test-* tag (the test-build skill). Only one whose notes name the TVs it is for, as in
 * <!-- tvs: w25 --> with the names V.kind gives them, is listed. A replaced one loses that line.
 * An older version than the installed one stays out: its boot script would be older too. */
var RELEASES_URL = "https://api.github.com/repos/josippapez/dts_restore_plus/releases?per_page=60";
var RELEASE_DOWNLOADS = "https://github.com/josippapez/dts_restore_plus/releases/download/";

function testVersion(release, current) {
  var notes = String(release.body || ""), title = String(release.name || "");
  var tvs = /<!-- tvs: ([a-z0-9 ]+) -->/.exec(notes);
  if (!release.prerelease || !tvs || !/^test-[a-z0-9-]+$/.test(String(release.tag_name))) return null;
  var found = null;
  (release.assets || []).forEach(function (a) {
    var v = /_(\d+\.\d+\.9\d\d)_all\.ipk$/.exec(String(a.name));
    var sha = /^sha256:([0-9a-f]{64})$/.exec(String(a.digest));
    if (!v || !sha || a.name !== APP_ID + v[0] || compareVersions(v[1], current) < 0) return;
    found = { version: v[1], installed: v[1] === current, tvs: tvs[1].split(" "),
      title: title.replace(/^Test: DTS Enabler [0-9.]+, /, ""),
      text: notes.split(/\r?\n\r?\n/)[0].replace(/^Test only, not an app release\.\s*/, "").replace(/\*\*/g, ""),
      ipkUrl: RELEASE_DOWNLOADS + release.tag_name + "/" + a.name, ipkHash: sha[1] };
  });
  return found;
}

function fetchTestVersions() {
  var current = installedVersion();
  return httpsGetText(RELEASES_URL, 15000, 2000000).then(function (text) {
    var list = JSON.parse(text);
    if (!Array.isArray(list)) throw new Error("unexpected answer");
    return list.map(function (r) { return testVersion(r, current); }).filter(Boolean)
      .sort(function (a, b) { return compareVersions(b.version, a.version); });
  });
}

service.register("testVersions", function (message) {
  fetchTestVersions().then(function (items) {
    message.respond({ returnValue: true, items: items });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.message || String(e) });
  });
});

/* Runs HBC's install and reports each of its replies to onMsg(payload). */
function hbcInstall(args, onMsg) {
  var sub = service.subscribe(HBC_INSTALL, { ipkUrl: args.ipkUrl, ipkHash: args.ipkHash, id: APP_ID, subscribe: true });
  sub.on("response", function (m) { onMsg((m && m.payload) || {}); });
  sub.on("cancel", function () { onMsg({ cancelled: true }); });
}

/* Replacing the package kills this service, so a root shell of its own waits until the TV has another
 * version than this one and asks its service to finish the update (finishUpdate). Without this the TV
 * would keep the old files until somebody opens the app again. It gives up after 15 minutes. */
function finishAfterInstall() {
  var wait = [
    'n=0',
    'while :; do',
    '  V=$(luna-send -n 1 -w 5000 luna://com.webos.applicationManager/getAppInfo "{\\"id\\":\\"' + APP_ID + '\\"}" | sed -n "s/.*\\"version\\":\\"\\([0-9.]*\\)\\".*/\\1/p")',
    '  [ -n "$V" ] && [ "$V" != ' + installedVersion() + ' ] && break',
    '  n=$((n + 1)); [ "$n" -lt 300 ] || exit 0; sleep 3',
    'done',
    'for n in 1 2 3 4 5; do',
    '  R=$(luna-send -n 1 -w 180000 luna://' + PKG_ID + '/finishUpdate "{}")',
    '  case "$R" in *\\"finished\\":*) break;; esac; sleep 3',
    'done',
    'case "$R" in *\\"finished\\":true*) luna-send -n 1 luna://com.webos.notification/createToast "{\\"sourceId\\":\\"' + APP_ID +
      '\\",\\"message\\":\\"DTS Enabler $V is in use now\\"}";; esac'
  ].join("\n");
  return rootExec("S=; command -v setsid >/dev/null 2>&1 && S=setsid\n$S sh -c '" + wait + "' </dev/null >/dev/null 2>&1 &");
}

/* {ipkUrl, ipkHash} must be exactly what a fresh fetch offers now. It answers once the install
 * has started. The install runs on, and updateStatus reports it for as long as this service is
 * alive (HBC kills it when the package is replaced). */
function startInstall(message, fetchOffers) {
  var p = message.payload || {};
  if (updateState.running) {
    message.respond({ returnValue: false, errorText: "an update is already running" });
    return;
  }
  fetchOffers().then(function (offers) {
    var offer = offers.filter(function (o) { return p.ipkUrl === o.ipkUrl && p.ipkHash === o.ipkHash; })[0];
    if (!offer) {
      message.respond({ returnValue: false, errorText: "refused: not the update this service offered" });
      return;
    }
    updateState = { running: true, statusText: "Starting…" };
    // If this fails, the app finishes the update when it opens.
    finishAfterInstall().catch(function () {});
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
}

service.register("installUpdate", function (message) {
  startInstall(message, function () { return fetchOffer().then(function (o) { return o.newer ? [o] : []; }); });
});

service.register("installTestVersion", function (message) {
  startInstall(message, function () {
    return fetchTestVersions().then(function (list) { return list.filter(function (t) { return !t.installed; }); });
  });
});

service.register("updateStatus", function (message) {
  message.respond(Object.assign({ returnValue: true }, updateState));
});
