/* DTS Enabler - the text of the What's new screen, newest version first.
 *
 * Every release needs an entry: check-app-version.sh refuses a version without one, and
 * release-notes.js puts the same text on the GitHub release page.
 * Write what a person watching films notices, in one or two plain sentences. Leave out
 * what only changes the code or the docs. `tvs` lists the kinds of TV (V.kind in view.js)
 * the item is for; without it every TV shows it. ES5 only, like view.js.
 */
(function (root) {
  "use strict";

  var NEWS = [
    { version: "2.115.0", items: [
      { text: "The app now keeps all its files in its own folder, so removing the app removes them too. Press Apply to move them.", tvs: ["w25", "c1", "c2", "cx"] },
      { text: "MKV films with many subtitle or sound tracks should play without stutter. Not tested on one of these TVs yet.", tvs: ["cx", "c2"] },
      { text: "You can open every section while the app is still checking the TV." },
      { text: "Fixed: the app never finished loading when the TV's sound had stopped responding. It now tells you to unplug the TV.", tvs: ["w25"] },
      { text: "This What's new screen. You can open it again from More settings." }
    ] },
    { version: "2.114.1", items: [
      { text: "Fixed: DTS-HD sent to a soundbar or receiver could play as static when a film resumed.", tvs: ["w25"] }
    ] },
    { version: "2.114.0", items: [
      { text: "MKV films with many subtitle or sound tracks play at full speed.", tvs: ["w25", "c1"] },
      { text: "New switch in More settings: Smoother MKV films with many tracks. For stutter in LG's own player, not tested on a real TV yet.", tvs: ["native"] }
    ] },
    { version: "2.113.1", items: [
      { text: "Fixed: DTS-HD could stay off on the receiver after a switch from a Dolby track.", tvs: ["cx"] },
      { text: "Show DTS tracks in apps no longer fails on TVs where LG already has it on.", tvs: ["w25"] }
    ] },
    { version: "2.113.0", items: [
      { text: "New experimental switch in More settings: Full Dolby Vision (FEL), for profile 7 films. Needs firmware 03.53.45.", tvs: ["c1"] }
    ] },
    { version: "2.112.3", items: [
      { text: "On webOS 26 the TV now decodes plain DTS itself, because receivers played it as loud noise.", tvs: ["w25"] },
      { text: "Fixed: a film that resumed on a saved sound track could stay silent.", tvs: ["w25"] },
      { text: "Fixed a rare crash when a film closed right after a sound track switch.", tvs: ["w25"] }
    ] },
    { version: "2.112.0", items: [
      { text: "UHD Blu-ray films in M2TS files play in Dolby Vision.", tvs: ["w25"] },
      { text: "Fixed: Full Dolby Vision (FEL) froze on real films and broke the picture after a skip.", tvs: ["w25"] },
      { text: "New experimental switch in More settings: DTS from HDMI devices, for a receiver on optical or ARC.", tvs: ["w25"] }
    ] }
  ];

  /* a.b.c versus x.y.z, number by number: above 0 if a is newer. */
  function compare(a, b) {
    var x = String(a).split("."), y = String(b).split(".");
    for (var i = 0; i < 3; i++) {
      var d = (parseInt(x[i], 10) || 0) - (parseInt(y[i], 10) || 0);
      if (d) return d;
    }
    return 0;
  }

  /** What this kind of TV shows: [{version, items: [text]}], up to the app's own version. */
  function forTv(kind, version) {
    return NEWS.map(function (n) {
      return { version: n.version, items: n.items.filter(function (i) {
        return !i.tvs || i.tvs.indexOf(kind) >= 0;
      }).map(function (i) { return i.text; }) };
    }).filter(function (n) { return n.items.length && compare(n.version, version) <= 0; });
  }

  /** True when that list has something newer than the version it was last opened on. */
  function hasNew(kind, version, seen) {
    return forTv(kind, version).some(function (n) { return compare(n.version, seen) > 0; });
  }

  var api = { NEWS: NEWS, compare: compare, forTv: forTv, hasNew: hasNew };
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.DtsNews = api;
})(this);
