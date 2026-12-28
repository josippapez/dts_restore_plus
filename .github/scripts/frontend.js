"use strict";

// From the repo root: npm ci --prefix .github/scripts
// With port 9222 free, run: node .github/scripts/frontend.js /path/to/chrome
const fs = require("node:fs");
const http = require("node:http");
const os = require("node:os");
const path = require("node:path");
const { setTimeout: delay } = require("node:timers/promises");
const { spawn } = require("node:child_process");
const CDP = require("chrome-remote-interface");
const mockWebOS = require("../../webos25/app/service/test/mock-webos");
const root = path.resolve("webos25/app");
const [chrome, isolation] = process.argv.slice(2);
const { resolution } = require(path.join(root, "appinfo.json"));
const profiles = path.join(root, "service/test/fixtures");
const cases = fs.readdirSync(profiles).filter(f => f.endsWith(".json"));
if (!cases.length) throw Error("No service fixtures found");

const server = http.createServer((req, res) => {
  const { pathname } = new URL(req.url, "http://localhost");
  const file = path.join(root, pathname === "/" ? "index.html" : pathname);
  if (!file.startsWith(root + path.sep) || !fs.statSync(file, { throwIfNoEntry: false })?.isFile()) {
    return res.writeHead(404).end();
  }
  fs.createReadStream(file).pipe(res);
});

async function connect(browser) {
  const timeout = AbortSignal.timeout(10_000);
  while (!timeout.aborted && browser.exitCode === null && !browser.signalCode) {
    try {
      const target = await CDP.New({ host: "127.0.0.1" });
      return CDP({ target, local: true });
    } catch (err) {
      if (err.code !== "ECONNREFUSED") throw err;
      await delay(100);
    }
  }
  throw Error(timeout.aborted ? "Timed out waiting for DevTools" : "Chromium exited before DevTools was ready");
}

// Run in Chromium. Give startup promises and unhandled rejections two frames to settle.
async function readProfile() {
  await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)));
  return window.lastStatus && window.lastStatus.profile;
}

async function check({ Page, Runtime, Emulation }) {
  const [width, height] = resolution.split("x").map(Number);
  await Emulation.setDeviceMetricsOverride({ width, height, deviceScaleFactor: 1, mobile: false });
  await Page.enable();
  await Runtime.enable();
  let failed = false;
  const errors = [];
  Runtime.exceptionThrown(({ exceptionDetails: e }) => errors.push(e.exception?.description || e.text));

  for (const name of cases) {
    const status = require(path.join(profiles, name));
    const { identifier } = await Page.addScriptToEvaluateOnNewDocument({
      source: `localStorage.clear(); window.webOS = (${mockWebOS})(${JSON.stringify(status)});`
    });
    const loaded = Page.loadEventFired();
    await Page.navigate({ url: "http://127.0.0.1:" + server.address().port + "/" });
    await loaded;
    const { result, exceptionDetails } = await Runtime.evaluate({
      expression: `(${readProfile})()`, awaitPromise: true
    });
    if (exceptionDetails) throw Error(exceptionDetails.text);
    if (result.value !== status.profile) errors.push("The app did not load the expected TV profile");
    await Page.removeScriptToEvaluateOnNewDocument({ identifier });
    console.log(name, errors.length ? errors : "OK");
    if (errors.length) failed = true;
    errors.length = 0;
  }
  return failed ? 1 : 0;
}

server.listen(0, "127.0.0.1", async () => {
  const profile = fs.mkdtempSync(path.join(os.tmpdir(), "webos-ui-"));
  const browser = spawn(chrome, ["--headless", "--remote-debugging-port=9222", "--disable-gpu", "--disable-background-networking",
    ...(isolation === "--isolated" ? ["--no-sandbox", "--disable-dev-shm-usage"] : []),
    "--user-data-dir=" + profile, "about:blank"], { stdio: "inherit", timeout: 60000 });
  browser.on("exit", () => {
    if (!browser.killed) process.exitCode = 1;
    server.close();
    // Chromium's helper processes can still write here. rmSync's maxRetries doesn't delete what they add, so start over.
    for (let tries = 20; tries--;) {
      try { fs.rmSync(profile, { recursive: true, force: true }); break; } catch (error) {
        if (!tries) console.warn("Could not remove " + profile + ": " + error.message);
        Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 100);
      }
    }
  });
  process.exitCode = 1;
  try {
    const client = await connect(browser);
    process.exitCode = await check(client);
    await client.close();
  } finally {
    browser.kill();
  }
});
