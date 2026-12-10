"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var cp = require("node:child_process");
var fs = require("node:fs");
var path = require("node:path");
var {service, ROOT} = require("./helpers");

/* Where adecswitch is ranked. LG's gst_cool_init_check() applies [rank] and then
 * [sw_decoder] (gst-plugins-cool gstcool.c), in every process that plays media.
 * Only its playbin3 player applies [rank] again (GenericPipeline's constructor in
 * libpf). Its static players, which web apps use for MSE audio, do not: they
 * create the top-ranked decoder for the codec and never grant a decproxy the
 * audio resource, so adecswitch there hangs AC-3 and E-AC-3 at the start (HBO
 * Max on a C3; reproduced on a C5 with an MSE page). */
var STOCK = "[rank]\ndecproxy=300\nac3_audiodec=290\n\n[sw_decoder]\navdec_mp3=0\navdec_ac3=0\n\n[decode]\nin_size=128\n";

function generators() {
  var install = fs.readFileSync(path.join(ROOT, "webos25/restore/install.sh"), "utf8");
  var cli = /awk '\n((?:(?!awk ')[\s\S])*?)\n\s*' "\$GC_LIVE" > "\$GC_OVR"/.exec(install);
  var app = /<<'B64GC'\n(\S+)\nB64GC/.exec(service.w25Enable(false));
  assert.ok(cli && app, "both gstcool generators were found");
  return {"install.sh": cli[1], "app": Buffer.from(app[1], "base64").toString("utf8")};
}

function section(conf, name) {
  var out = [], inside = false;
  conf.split("\n").forEach(function (line) {
    if (/^\[/.test(line)) inside = line === "[" + name + "]";
    else if (inside && line.indexOf("=") > 0) out.push(line.split("="));
  });
  return out;
}

function apply(ranks, conf, name) {
  section(conf, name).forEach(function (kv) { ranks[kv[0]] = Number(kv[1]); });
  return ranks;
}

Object.keys(generators()).forEach(function (name) {
  test(name + ": adecswitch is ranked in LG's playbin3 pipelines and nowhere else", function () {
    var conf = cp.execFileSync("awk", [generators()[name]], {input: STOCK, encoding: "utf8"});
    // Compiled rank, as the registry has it before LG's configuration is applied.
    var staticPlayer = apply(apply({adecswitch: 320}, conf, "rank"), conf, "sw_decoder");
    assert.equal(staticPlayer.adecswitch, 0, "a static player must not find adecswitch");
    assert.ok(staticPlayer.ac3_audiodec > staticPlayer.adecswitch);

    var playbin = apply(Object.assign({}, staticPlayer), conf, "rank");
    assert.ok(playbin.adecswitch > playbin.decproxy, "decodebin3 must pick adecswitch ahead of decproxy");
    assert.equal(playbin.avdec_truehd, 310);
    assert.equal(playbin.avdec_mlp, 310);
    assert.equal(conf.replace(/^(adecswitch|avdec_truehd|avdec_mlp)=\d+\n/gm, ""), STOCK, "nothing else changes");
  });
});
