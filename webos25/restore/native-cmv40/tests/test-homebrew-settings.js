// Development-only: run against patched w25-optin.js. No TV or real settings.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const vm = require("node:vm");
const cp = require("node:child_process");
const file = process.argv[2];
assert(file, "pass the patched w25-optin.js path");
const code = fs.readFileSync(file, "utf8");
const body = code.slice(code.indexOf("function w25DvCmv40StatusSteps()"),
                        code.indexOf("/* Read by our MKV reader"));
assert(body.includes("function w25DvCmv40Steps"));
const dir = fs.mkdtempSync(path.join(os.tmpdir(), "cmv40-gui-"));
try {
  const D = path.join(dir, "settings"), R = path.join(dir, "ready"), P = path.join(dir, "p7dv"), F = path.join(D, "dv-cmv40");
  const bin = path.join(dir, "bin"); fs.mkdirSync(bin);
  fs.mkdirSync(D, {mode: 0o755}); fs.chmodSync(D,0o755);
  // Only owner is mocked; the remaining stat fields are real filesystem data.
  fs.writeFileSync(path.join(bin,"stat"), '#!/bin/sh\ncase "$2" in %u) echo 0;; %u:%a:%s) printf "0:"; /usr/bin/stat -c %a:%s "$3";; *) exec /usr/bin/stat "$@";; esac\n', {mode:0o755});
  const ctx = { W25_DEST:D, W25_DV_CMV40_FLAG:F, W25_DV_CMV40_READY:R, W25_P7_DV:P };
  vm.createContext(ctx); vm.runInContext(body,ctx);
  const run = mode => cp.execFileSync("sh", ["-c",ctx.w25DvCmv40Steps(mode)], {env:{...process.env,PATH:bin+":"+process.env.PATH},encoding:"utf8"});
  assert.throws(()=>ctx.w25DvCmv40Steps("all; reboot"));
  assert.match(run("all"), /ERROR=Verified/); assert(!fs.existsSync(F));
  fs.writeFileSync(R,""); fs.writeFileSync(P,"");
  assert.match(run("all"), /DV_CMV40=all/); assert.equal(fs.readFileSync(F,"utf8"),"all\n");
  assert.match(run("no-l2"), /DV_CMV40=no-l2/); assert.equal(fs.readFileSync(F,"utf8"),"no-l2\n");
  fs.unlinkSync(R);
  assert.match(run("off"), /DV_CMV40=off/); assert(!fs.existsSync(F));
  fs.writeFileSync(R,""); const other=path.join(dir,"other");fs.writeFileSync(other,"untouched");fs.symlinkSync(other,F);
  assert.match(run("all"),/ERROR=Unsafe settings file/); assert.equal(fs.readFileSync(other,"utf8"),"untouched");
  console.log("PASS: invalid mode, unavailable parser, all, no-l2, off, symlink refusal");
} finally { fs.rmSync(dir,{recursive:true,force:true}); }
