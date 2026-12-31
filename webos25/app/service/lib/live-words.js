/* Live view: from what the TV says to words for a film watcher. No I/O in here; live-sample.js
 * gathers and live-server.js serves.
 *
 * Every text that leaves this file is written here. Nothing from a log, a Luna reply or the
 * kernel is passed on as it is: names and numbers are looked up or parsed first, because those
 * lines hold stream names and pipeline ids, and an app's own may hold a link or a token.
 * ES5 and no modules: it runs on the TV's own node, 8.12 on webOS 5 and 6. */
"use strict";

/* ---- LG's eARC output word ----
 * "Sndout EARC Outputtype" is five numbers: 2 (a format is set), codec, channels, sample rate,
 * mixed. LG's codec numbers, read in the C6's libumi. Seen on testers' TVs: 1, 2, 4, 5, 6, 7, 10
 * and 11. Mixed 0 is a track passed on as it is, 1 is sound the TV made itself. */
var WORD_CODECS = {
  1: ["pcm", "PCM"], 2: ["ac3", "Dolby Digital"], 3: ["aac", "AAC"], 4: ["dts", "DTS"],
  5: ["eac3", "Dolby Digital Plus"], 6: ["truehd", "Dolby TrueHD"], 7: ["mat", "Dolby MAT"], 8: ["dts", "DTS-HD"],
  9: ["aac", "AAC"], 10: ["dts", "DTS-HD Master Audio"], 11: ["dts", "DTS:X"]
};
/* OutputCodec in LG's sndout file: what its kernel driver does with the ARC or eARC output. */
var DRIVER = { PCM: "PCM", DD: "Dolby Digital", DDP: "Dolby Digital Plus", AAC: "AAC", AUTO_AAC: "AAC", MAT: "Dolby MAT" };

/* "2,7,0,0,1" from amixer's ": values=2,7,0,0,1". */
function parseWord(text) {
  var m = /(?:^|=)\s*(\d+),(\d+),(\d+),(\d+),([01])\s*$/m.exec(text || "");
  return m ? { set: +m[1], codec: +m[2], channels: +m[3], rate: +m[4], mixed: +m[5] === 1 } : null;
}
function wordText(w) { return [w.set, w.codec, w.channels, w.rate, w.mixed ? 1 : 0].join(","); }

/* What the word alone says: {kind, name, untouched}. kind "" is a word we don't know. */
function readWord(w) {
  var c = w && w.set === 2 && WORD_CODECS[w.codec];
  if (!c) return { kind: "", name: "", untouched: false };
  return { kind: c[0], name: c[0] === "pcm" ? pcmName(w.channels) : c[1], untouched: !w.mixed && c[0] !== "pcm" };
}
// LG sends more than two channels only when the word names six or eight (gstpcm51dec.c, pcm51_receiver).
function pcmName(channels) { return channels >= 6 ? "PCM, " + channels + " channels" : "PCM stereo"; }

/* The [ARC] part of LG's sndout file. */
function parseDriver(text) {
  var part = (/\[ARC\]([\s\S]*?)(?:\n\[|$)/.exec(text || "") || [])[1] || "";
  var m = /(?:^|\s)OutputCodec=([\w-]+)/.exec(part);
  if (!m) return "";
  return m[1] === "Pass-Through" || m[1] === "NONE" || DRIVER.hasOwnProperty(m[1]) ? m[1] : "";
}

/* ---- Our own logs ----
 * The route log has only a time of day, fel.log and 51.log date and time, last-decision seconds.
 * A file's change time is that of its newest line, so each line gets a real time from its
 * distance to that one, whatever time zone the player and this server have. */
var DAY = 86400000;
function stamp(text, mtime) {
  var lines = [], prev = null;
  String(text || "").split("\n").forEach(function (l) {
    var m = /^(?:(\d{4})-(\d\d)-(\d\d) )?(\d\d):(\d\d):(\d\d)(?:\.(\d{1,3}))? (.*)$/.exec(l);
    if (!m) return;
    var tod = ((+m[4] * 60 + +m[5]) * 60 + +m[6]) * 1000 + +(m[7] || 0);
    var at = m[1] ? Date.UTC(+m[1], +m[2] - 1, +m[3]) + tod : tod;
    if (!m[1]) while (prev !== null && at < prev - 1000) at += DAY;     // past midnight
    prev = at;
    lines.push({ at: at, text: m[8] });
  });
  var shift = lines.length ? mtime - lines[lines.length - 1].at : 0;
  lines.forEach(function (l) { l.at += shift; });
  return lines;
}

/* What the TV had to do on the way, in words. Null is a line that is no trouble. */
function troubleOf(s) {
  if (/^carrier slow/.test(s)) return "The film came too slowly for a moment, so the TV sent short silence";
  if (/^eARC Pass Through unavailable .*sending silence/.test(s)) return "The receiver link was not ready for a moment, so the TV sent silence";
  if (/sending silence/.test(s)) return "LG mixed the sound for a moment, so the TV sent silence, not noise";
  if (/^LG's sink did not play within/.test(s)) return "LG's player took long to start the sound";
  if (/^failed, decoding instead/.test(s) || /^ddp: failed/.test(s) || /^ddp: \S+ takes over/.test(s)) return "Sending the track untouched stopped working, so the TV does it another way";
  if (/^not armed: .*earc_route is not loaded/.test(s)) return "The app's kernel module is not loaded, so lossless sound can't go out";
  if (/^not armed: .*has no earc_route lease/.test(s)) return "Another player still held the way to the receiver";
  if (/^not armed: eARC Pass Through unavailable/.test(s)) return "The receiver link was not ready when the track started";
  if (/^dts: \d+-byte core period too long/.test(s)) return "This DTS track doesn't fit the lossless way, so plain DTS goes out";
  if (/^ddp: a DTS-HD frame does not fit/.test(s)) return "Part of this DTS-HD track is too big to send, so the rest goes out as plain DTS";
  if (/^ddp: sound output is no longer the receiver/.test(s)) return "The sound output changed, so the TV sent silence";
  if (/keeps (mixing eARC|sending PCM), the .* gets stereo/.test(s) || /LG keeps the receiver on stereo/.test(s)) return "LG kept the receiver on stereo";
  if (/^truehd: LG's own decoder could not be set up/.test(s)) return "LG's own TrueHD decoder didn't start, so the TV decodes it another way";
  if (/^decode LG's sound renderer/.test(s) || /^dts: LG's sound renderer/.test(s)) return "LG's sound part was not ready in time, so the TV decodes";
  if (/^decode Digital Sound Output is/.test(s)) return "Digital Sound Output is not on Pass Through, so the TV decodes";
  var lost = /^ddp: \d+ groups.* (\d+) lost$/.exec(s);
  if (lost && +lost[1] > 0) return "Some of the sound got lost on the way to the receiver";
  return null;
}

/* lines: every log's lines in order of time, from the start of this film.
 * way: "sent" untouched, "core" plain DTS untouched, "silence" for now, "starting", "decoded",
 * "lg" LG's own decoder, or "" when the logs say nothing about the track that plays. */
function readRoute(lines, now) {
  var r = { track: "", atmos: false, way: "", channels: 0, trouble: null, at: 0 };
  function set(track, way, at) { r.track = track || r.track; r.way = way; r.at = at; }
  function begin(track, way, at) { r.track = track; r.atmos = false; r.channels = 0; r.way = way; r.at = at; }
  lines.forEach(function (l) {
    var s = l.text, m, why = troubleOf(s);
    if (why) r.trouble = { text: why, at: l.at };
    if (/^armed on /.test(s)) begin("truehd", "starting", l.at);          // "dts: HD" follows at once for DTS
    else if (/^dts: HD, whole/.test(s)) set("dtshd", r.way === "sent" ? "sent" : "starting", l.at);
    else if ((m = /^truehd: MAT carrier caps (with|without) Atmos/.exec(s))) { r.track = "truehd"; r.atmos = m[1] === "with"; }
    else if (/^(eARC unmixed, )?carrier passes/.test(s) || /^LG's output is Pass-Through/.test(s)) set("", "sent", l.at);
    else if (/sending silence|^ddp: .*silence until the next stream/.test(s) && !/^carrier slow/.test(s)) set("", "silence", l.at);
    else if (/^ddp: armed on /.test(s)) begin("hd", "sent", l.at);
    // The route log starts over at 64 KB: this line, every 10 s, is what a long film leaves in it.
    else if (/^ddp: \d+ groups/.test(s)) { if (r.way !== "sent" && now - l.at < 20000) begin("hd", "sent", l.at); }
    else if (/^failed, decoding instead/.test(s)) set("", "decoded", l.at);
    else if (/^ddp: \S+ takes over/.test(s)) set("", "", l.at);
    else if (/^truehd: LG's own decoder takes it/.test(s)) begin("truehd", "lg", l.at);
    else if (/^truehd: (decoding instead|LG's own decoder could not)/.test(s)) begin("truehd", "decoded", l.at);
    else if (/^dts: (decoding|not a 48 kHz DTS core)|^dts: .*, decoding$/.test(s)) begin("dts", "decoded", l.at);
    else if (/^dts: (the receiver lists no DTS-HD, sending plain DTS|.*core only$)/.test(s)) begin("dts", "core", l.at);
    else if (/^dts: waiting for LG's sound renderer/.test(s)) { if (r.way !== "sent") begin("dts", "core", l.at); }
    else if ((m = /^pcm: (\d) channels to the receiver/.exec(s))) r.channels = +m[1];
    else if (/^pcm: LG keeps/.test(s)) r.channels = 2;
    // The C2's own decoders: "dtsdec51: 6 channels at 48000 Hz, 5.1 to the receiver".
    else if ((m = /^(dts|truehd)dec51: (\d+) channels at \d+ Hz, (5\.1|stereo)/.exec(s))) {
      begin(m[1], "decoded", l.at);
      r.channels = m[3] === "stereo" ? 2 : 6;
    }
    else if (/^passthrough /.test(s)) begin("dts", "core", l.at);         // last-decision
    else if (/^decode /.test(s)) begin("dts", "decoded", l.at);
    else if (/^disarmed$|^ddp: stopped after/.test(s) && r.way !== "decoded") begin("", "", l.at);
  });
  return r;
}

var TRACKS = {
  ac3: "Dolby Digital", eac3: "Dolby Digital Plus", truehd: "Dolby TrueHD", mat: "Dolby MAT (TrueHD or Dolby Atmos)", dts: "DTS",
  dtshd: "DTS-HD or DTS:X", hd: "DTS-HD or Dolby TrueHD", aac: "AAC", pcm: "PCM", flac: "FLAC", opus: "Opus", mp3: "MP3", vorbis: "Vorbis"
};
// LG's names in getAudioInputProperty.
var LG_CODECS = { ac3: "ac3", eac3: "eac3", "true-hd": "truehd", truehd: "truehd", dts: "dts", aac: "aac", pcm: "pcm", flac: "flac",
  opus: "opus", mp3: "mp3", vorbis: "vorbis" };

/* {codec, atmos} from LG's getAudioInputProperty reply. Webos 24 and older answer without a list. */
function parseInput(reply) {
  var list = reply && reply.audioInputProperty;
  if (!Array.isArray(list)) return null;
  var p = list[list.length - 1] || {};
  return { codec: LG_CODECS.hasOwnProperty(p.codec) ? LG_CODECS[p.codec] : "", atmos: p.immersive === "atmos" };
}

var OUTPUTS = {
  tv_speaker: "TV speakers", external_arc: "Receiver or soundbar on HDMI (ARC or eARC)", external_optical: "Optical output",
  bt_soundbar: "Bluetooth", tv_speaker_external_arc: "TV speakers and soundbar together",
  tv_speaker_external_optical: "TV speakers and optical output together", tv_speaker_bluetooth: "TV speakers and Bluetooth together",
  headphone: "Headphones", external_speaker: "Audio Out jack", mobile_phone: "Phone", tv_external_speaker: "TV speakers and Audio Out together",
  tv_speaker_headphone: "TV speakers and headphones together"
};
var MODES = { passThrough: "Pass Through", auto: "Auto", pcm: "PCM" };
function parseSettings(reply) {
  var s = reply && reply.settings;
  if (!s || typeof s !== "object") return null;
  return { output: OUTPUTS.hasOwnProperty(s.soundOutput) ? s.soundOutput : s.soundOutput ? "other" : "",
    mode: MODES.hasOwnProperty(s.soundOutputDigital) ? s.soundOutputDigital : "" };
}

/* What the receiver says it takes. DTS is missing from the short list on some TVs, so both count. */
var TAKES = [["PCM", "PCM"], ["DD", "Dolby Digital"], ["DD+", "Dolby Digital Plus"], ["TrueHD", "Dolby TrueHD"], ["DTS", "DTS"],
  ["DTSHD", "DTS-HD"], ["DTSHD_MA", "DTS-HD Master Audio"], ["DTSX_P1", "DTS:X"], ["AAC", "AAC"]];
function parseReceiver(reply) {
  if (!reply || typeof reply.arcActivation !== "string") return null;
  var seen = {}, channels = 0;
  (Array.isArray(reply.earcCapability) ? reply.earcCapability : []).forEach(function (c) { seen[c] = true; });
  (Array.isArray(reply.advancedEarcCapability) ? reply.advancedEarcCapability : []).forEach(function (c) {
    if (!c) return;
    seen[c.audioCodingType] = true;
    if (c.audioCodingType === "PCM" && c.maxChannelNumber > channels) channels = +c.maxChannelNumber || 0;
  });
  return {
    link: reply.arcActivation === "eARC" ? "eARC" : reply.arcActivation === "ARC" ? "ARC" : "",
    takes: TAKES.filter(function (t) { return seen[t[0]] === true; }).map(function (t) {
      return t[0] === "PCM" && channels > 2 && channels <= 32 ? "PCM up to " + channels + " channels" : t[1];
    }),
    atmos: reply.earcATMOS === true
  };
}

/* ---- Picture ---- */

/* The film on the main screen, from LG's videooutput service. key tells one play from the next and
 * never leaves the server. */
function parseVideo(reply) {
  var sinks = reply && reply.video;
  if (!Array.isArray(sinks)) return null;
  var v = sinks.filter(function (x) { return x && x.sink === "MAIN"; })[0] || {};
  if (v.connected !== true) return { on: false, key: "" };
  var info = v.videoInfo || {}, hdr = String(info.hdrType || "");
  var rate = +v.frameRate || 0;
  return {
    on: true,
    key: [v.context, v.appId, v.connectedSource].join(" "),
    from: v.connectedSource === "VDEC" ? "film" : v.connectedSource === "HDMI" ? "HDMI" : "other",
    width: +v.width || 0, height: +v.height || 0,
    rate: rate > 240 ? rate / 100 : rate,                  // a TV channel's is in hundredths
    range: { DolbyVision: "Dolby Vision", HDR10: "HDR10", HDR10Plus: "HDR10+", HLG: "HLG", none: "SDR" }[hdr] || ""
  };
}

/* LG's video decoder in the kernel log, on LG's own chips from webOS 6 on:
 *   vdec NOT (082) init_codec 3235: vdec:506d2000, ch0,hevc,dovi,dovi_bl,tiled,4k_cont,shvc_el res 3840x2160 fr ...
 *   vdisp_open_instance 1351: [VDISP0] dolby, clk_src:GSTC ...
 *   monitor 1908: [VDISP0] 3840x2160p23.97,q3,m4786,d0,n0,f0,o4776
 *   vdisp_close_instance 1374: [VDISP0] close vdisp:506ce000, out 2555, match 2570, drop 0, noack 0, freerun 0
 * The close line names the letters: o pictures out, m matched, d dropped (too late), n refused by
 * the display. They count from the open line on, over seeks. The monitor line comes every second
 * after a start or a seek, then after 5, 10 and every 20. */
function VideoLog() { this.open = {}; this.codecs = {}; this.lag = Infinity; this.seq = -1; this.busy = false; }
VideoLog.prototype.feed = function (line, uptime) {
  if (line === "LIVE busy") { this.busy = true; this.open = {}; return; }
  var m = /^\d+,(\d+),(\d+),[^;]*;(.*)$/.exec(line), s, at, n;
  if (!m || +m[1] <= this.seq) return;                     // cat starts over after a gap
  this.seq = +m[1];
  at = +m[2] / 1e6;
  s = m[3];
  // The kernel's clock stands still while the TV sleeps: the smallest distance to the uptime is the sleep.
  if (uptime - at < this.lag) this.lag = uptime - at;
  if ((m = /init_codec +\d+: vdec:[0-9a-f]+, ch(\d+),([\w,]+) res /.exec(s))) {
    this.codecs[m[1]] = "," + m[2] + ",";
  } else if ((m = /\[VDISP(\d+)\] (.*)$/.exec(s))) {
    n = m[1];
    s = m[2];
    if (/vdisp_open_instance/.test(line)) this.open[n] = { from: at, dolby: /^dolby/.test(s) };
    else if (/^close vdisp/.test(s)) delete this.open[n];
    else if ((m = /^(\d+)x(\d+)([a-z])([\d.]+),q\d+,m\d+,d(\d+),n(\d+),f\d+,o(\d+)/.exec(s))) {
      var o = this.open[n] || (this.open[n] = { from: null, dolby: false });
      o.width = +m[1];
      o.height = +m[2];
      o.interlaced = m[3] === "i";
      o.rate = +m[4];
      o.dropped = +m[5];
      o.refused = +m[6];
      o.shown = +m[7];
    }
  }
};
/* The biggest picture that is open: previews and menus use a decoder too. age: seconds since it opened. */
VideoLog.prototype.film = function (uptime) {
  var best = null, self = this;
  Object.keys(this.open).forEach(function (n) {
    var o = self.open[n];
    if (best && (o.width || 0) * (o.height || 0) < (best.width || 0) * (best.height || 0)) return;
    var codec = self.codecs[n] || "";
    best = { width: o.width, height: o.height, interlaced: o.interlaced, rate: o.rate, dropped: o.dropped, refused: o.refused, shown: o.shown,
      dolby: o.dolby || codec.indexOf(",dovi,") !== -1, layers: codec.indexOf(",shvc_el,") !== -1 ? 2 : 0,
      age: o.from === null || self.lag === Infinity ? null : Math.max(0, uptime - self.lag - o.from) };
  });
  return best;
};

/* fel.log, from the start of this film: whether both Dolby Vision layers play. */
function readFel(lines) {
  var f = { profile: 0, both: null };
  lines.forEach(function (l) {
    if (/^profile 7: /.test(l.text)) { f.profile = 7; f.both = null; }
    else if (/^FEL from /.test(l.text)) { f.profile = 7; f.both = true; }
    else if (/^no FEL from /.test(l.text)) { f.profile = 7; f.both = false; }
  });
  return f;
}

/* ---- The page ---- */

function ago(ms) {
  var s = Math.max(0, Math.round(ms / 1000));
  if (s < 60) return s < 10 ? "just now" : s + " seconds ago";
  var min = Math.round(s / 60);
  if (min < 60) return min === 1 ? "a minute ago" : min + " minutes ago";
  var h = Math.round(min / 60);
  return h === 1 ? "an hour ago" : h + " hours ago";
}
function thousands(n) { return String(n).replace(/\B(?=(\d{3})+$)/g, " "); }
function trackName(t, atmos) { return TRACKS[t] ? TRACKS[t] + (atmos ? " with Dolby Atmos" : "") : ""; }
var FAMILY = { ac3: "ac3", eac3: "eac3", truehd: "truehd", mat: "truehd", dts: "dts", dtshd: "dts", hd: "", aac: "aac" };
var UNKNOWN = "Unknown";

/* The sound: {track, what, leaves, tone}. x: {word, on, driver, settings, input, route}. */
function sound(x) {
  var route = x.route, word = readWord(x.word), out = (x.settings || {}).output || "";
  var hdmi = out === "external_arc" || out === "tv_speaker_external_arc";
  var earc = hdmi && x.on === true && !!word.kind;
  var input = x.input && x.input.codec ? x.input : null;
  var r = { track: "", what: UNKNOWN, leaves: UNKNOWN, tone: "" };

  /* Our logs name the track, unless LG or its output word says another one plays now: a track LG
   * plays by itself leaves no line. LG's "pcm" is what our own route tells it. */
  if (route.way && route.way !== "sent" && route.way !== "silence" && route.way !== "starting") {
    var other = input && input.codec !== "pcm" && FAMILY[input.codec] !== FAMILY[route.track] ||
      earc && word.untouched && (word.kind === "ac3" || word.kind === "eac3") && route.track !== word.kind;
    if (other) route = { track: "", atmos: false, way: "", channels: 0, trouble: route.trouble };
  }
  if (route.track) r.track = trackName(route.track, route.atmos);
  else if (input) r.track = trackName(input.codec, input.atmos);
  else if (earc && word.untouched) r.track = trackName(word.kind === "dts" ? "dts" : word.kind, false);
  if (earc && word.kind === "dts" && word.untouched && (!route.track || route.track === "dts") && (!input || input.codec === "dts")) r.track = word.name;

  if (route.way === "sent") {
    if (hdmi && x.driver && x.driver !== "Pass-Through") {
      r.what = "Not clear yet";
      r.leaves = "Not clear yet. Our route sends the track untouched, but LG's sound driver says " + (DRIVER[x.driver] || "it sends nothing");
      r.tone = "warn";
      return r;
    }
    r.what = "Goes to the receiver untouched";
    r.leaves = r.track + ", untouched";
    r.tone = "ok";
    return r;
  }
  if (route.way === "core") {
    r.what = "Plain DTS goes to the receiver untouched";
    r.leaves = "DTS, untouched";
    r.tone = "ok";
    return r;
  }
  if (route.way === "silence") {
    r.what = "The TV sends silence for a moment while the way to the receiver is set up";
    r.leaves = "Silence";
    r.tone = "warn";
    return r;
  }
  if (route.way === "starting") {
    r.what = "The way to the receiver is being set up";
    return r;
  }

  var decodes = route.way === "lg" ? "LG's own decoder in the TV plays it" : "The TV decodes it";
  if (!out) {
    if (route.way) r.what = decodes;
    return r;
  }
  if (!hdmi) {
    if (route.way || out !== "external_optical" && r.track) r.what = decodes;
    r.leaves = out === "external_optical" ? "Unknown. The TV doesn't say what goes out over optical" : "Nothing goes to a receiver over HDMI";
    return r;
  }
  if (route.way) r.what = decodes;

  // Plain ARC, or an eARC word we can't read: LG's driver is the only one that says what it sends.
  if (!earc) {
    if (DRIVER[x.driver]) r.leaves = x.driver === "PCM" ? "PCM stereo" : DRIVER[x.driver] + ", made by the TV";
    else if (x.driver === "Pass-Through") r.leaves = r.track && !route.way ? r.track + ", untouched" : "A track passed on untouched, the TV doesn't say which";
    return r;
  }
  if (route.way === "decoded" && word.untouched) {
    // LG's word can keep the last track's format after our decoder took over (a CS, #61).
    r.leaves = x.driver && x.driver !== "Pass-Through" && x.driver !== "NONE" ? x.driver === "PCM" ? pcmName(route.channels) : DRIVER[x.driver] + ", made by the TV" : UNKNOWN;
    return r;
  }
  if (word.untouched) {
    if (x.driver && x.driver !== "Pass-Through") {
      r.what = r.leaves = "Not clear yet";
      r.leaves += ". LG asks for " + word.name + " untouched, but its sound driver says " + (DRIVER[x.driver] || "it sends nothing");
      return r;
    }
    var same = !input || FAMILY[input.codec] === FAMILY[word.kind];
    r.what = same ? "Goes to the receiver untouched" : "LG changes it on the way to the receiver";
    r.leaves = word.name + (same ? ", untouched" : "");
    r.tone = same ? "ok" : "";
    return r;
  }
  if (word.kind === "pcm") {
    r.leaves = word.name;
  } else if (word.kind === "dts" || word.kind === "truehd") {
    // LG can't make DTS or TrueHD: mixed here means the receiver gets something else (issue #51).
    r.leaves = DRIVER[x.driver] ? DRIVER[x.driver] + ", made by the TV. Not " + word.name : "Not " + word.name + " itself: LG mixes the sound. As what is unknown";
  } else {
    r.leaves = word.name + ", made by the TV" + (word.kind === "mat" ? " (it can carry Dolby Atmos)" : "");
  }
  if (!route.way) r.what = r.track || word.kind !== "pcm" ? "The TV decodes it" + (word.kind === "pcm" ? "" : " and makes a new track for the receiver") : UNKNOWN;
  return r;
}

function size(w, h) {
  if (h === 1088) h = 1080;                                // the decoder's own size, in whole blocks
  if (h === 2176) h = 2160;
  return w + " x " + h + (w >= 3840 ? " (4K)" : w === 1920 && h === 1080 ? " (Full HD)" : "");
}

/* {on, rows}: on is null when the TV doesn't say whether a film plays. x: {video, film, fel, logBusy}. */
function picture(x) {
  var v = x.video, f = x.film, rows = [];
  var on = v ? v.on : f ? true : null;
  var hdmi = !!v && v.on && v.from === "HDMI";
  if (!on) return { on: on, rows: rows };
  if (v && v.on && v.from !== "film") f = null;
  var w = f && f.width || v && v.width, h = f && f.height || v && v.height, rate = f && f.rate || v && v.rate;
  if (w && h) rows.push(["Size and rate", size(w, h) + (rate ? ", " + Math.round(rate * 100) / 100 + (f && f.interlaced ? " half" : "") + " pictures a second" : ""), ""]);
  else rows.push(["Size and rate", UNKNOWN, ""]);
  var range = v && v.range || (f && f.dolby ? "Dolby Vision" : "");
  if (range === "Dolby Vision" || !range && x.fel.profile) {
    var both = x.fel.both === true || !!f && f.layers === 2;
    rows.push(["Colour", "Dolby Vision" + (x.fel.profile ? ", profile " + x.fel.profile : both ? ", profile 7" : hdmi ? "" : ", profile unknown"), "ok"]);
    if (both) rows.push(["Second layer (FEL)", "Both layers play", "ok"]);
    else if (x.fel.both === false) rows.push(["Second layer (FEL)", "Not used right now, only the main layer plays", "warn"]);
  } else {
    rows.push(["Colour", range || UNKNOWN, ""]);
  }
  if (f && f.shown !== undefined) {
    rows.push(["Pictures shown", thousands(f.shown) + " since the film started", ""]);
    rows.push(["Pictures dropped", thousands(f.dropped) + (f.refused ? ", and the screen refused " + thousands(f.refused) : ""), f.dropped + f.refused ? "warn" : "ok"]);
  }
  return { on: on, rows: rows };
}

/* Everything for one answer. raw is what live-sample.js has now; the page prints the rows as
 * they are, and copy is the same as text for an issue. */
function view(raw, now) {
  var pic = picture(raw), route = readRoute(raw.lines, now);
  var snd = sound({ word: raw.word, on: raw.earcOn, driver: raw.driver, settings: raw.settings, input: raw.input, route: route });
  var idle = pic.on === false && !route.way && !(raw.input && raw.input.codec);
  var s = raw.settings, rx = raw.receiver, hdmiOut = !!s && /external_arc$/.test(s.output);
  var rows = [], top = [], out = { title: "", line: "", tone: "", sound: rows, picture: pic.rows, note: "", copy: "" };

  if (idle) {
    out.title = "No film is playing";
    out.line = "Start one on the TV. This page follows by itself.";
  } else {
    out.title = snd.track || "Sound track unknown";
    out.line = snd.what === UNKNOWN ? "The TV doesn't say what happens to the sound" : snd.what;
    out.tone = snd.tone;
    // The page has these two as its headline.
    top = [["Track", snd.track || UNKNOWN], ["What happens to it", snd.what]];
    rows.push(["Leaves the TV as", snd.leaves, ""]);
  }
  rows.push(["Sound output", s && s.output ? OUTPUTS[s.output] || "Another output" : UNKNOWN, ""]);
  if (s && s.mode) rows.push(["Digital Sound Output", MODES[s.mode], ""]);
  if (hdmiOut) {
    rows.push(["Link", raw.earcOn === true ? "eARC" : raw.earcOn === false ? rx && rx.link === "ARC" ? "ARC" : "No eARC" : rx && rx.link || UNKNOWN, ""]);
    rows.push(["The receiver takes", rx && rx.takes.length ? rx.takes.join(", ") + (rx.atmos ? ", Dolby Atmos" : "") : UNKNOWN, ""]);
  }
  if (!idle) {
    rows.push(["Last trouble", route.trouble ? route.trouble.text + ", " + ago(now - route.trouble.at) : raw.logs ? "None seen in this film" : UNKNOWN, route.trouble ? "warn" : ""]);
  }
  if (pic.on && raw.logBusy) out.note = "This TV writes too much to its log to count pictures.";
  else if (pic.rows.length > 2 && raw.film && raw.film.shown !== undefined) out.note = "LG counts the pictures every 20 seconds, more often after a start or a jump.";

  var text = ["DTS Enabler live view" + (raw.tv ? ", " + raw.tv : "")];
  if (idle) text.push(out.title);
  text = text.concat(top.concat(rows, pic.rows).map(function (r) { return r[0] + ": " + r[1]; }));
  if (hdmiOut) text.push("LG's own values: Outputtype " + (raw.word ? wordText(raw.word) : "unread") + ", eARC " + (raw.earcOn === null ? "unread" : raw.earcOn ? "on" : "off") +
    ", driver " + (raw.driver || "unread"));
  out.copy = text.join("\n");
  return out;
}

module.exports = {
  parseWord: parseWord, wordText: wordText, readWord: readWord, parseDriver: parseDriver, stamp: stamp, troubleOf: troubleOf, readRoute: readRoute,
  parseInput: parseInput, parseSettings: parseSettings, parseReceiver: parseReceiver, parseVideo: parseVideo, VideoLog: VideoLog,
  readFel: readFel, sound: sound, picture: picture, view: view
};
