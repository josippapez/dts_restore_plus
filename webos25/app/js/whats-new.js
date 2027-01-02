/* DTS Enabler - the text of the What's new screen, newest version first.
 *
 * Every release needs an entry: check-app-version.sh refuses a version without one, and
 * release-notes.js puts the same text on the GitHub release page.
 * Write what a person watching films notices, in one or two plain sentences. Leave out
 * what only changes the code or the docs. `type` is the heading it goes under (TYPES); a fix
 * says what went wrong. `tvs` lists the kinds of TV (V.kind in view.js)
 * the item is for; without it every TV shows it. ES5 only, like view.js.
 */
(function (root) {
  "use strict";

  var NEWS = [
    { version: "2.128.923", items: [
      { type: "fix", text: "Test version. Full Dolby Vision (FEL) asked for more memory than a B4 has, which could freeze the picture at the start. A film that needs too much now plays in normal Dolby Vision instead. For a B4, B5 and B6. None of them has run this version yet.", tvs: ["w25"] },
      { type: "new", text: "Test version. Experimental switch in More settings for a B2, B3, B4, B5, B6 and A2 with webOS 25 or 26: Dolby Vision for profile 7 films. Works on one B4.", tvs: ["w25"] }
    ] },
    { version: "2.128.5", items: [
      { type: "new", text: "Experimental switch in More settings for webOS 25: 10-bit H.264 films. It plays Hi10P files up to 1080p, mostly anime, which LG's player refuses. Works on a C5. On webOS 26 and on the B series it can't be turned on yet.", tvs: ["w25"] }
    ] },
    { version: "2.128.4", items: [
      { type: "better", text: "Fix slow Wi-Fi now notices a stuck Wi-Fi within about a minute instead of up to 10, on TVs with a MediaTek Wi-Fi chip like the C5. If the switch is already on, turn it off and on, then restart the TV. Tried on a C5." },
      { type: "better", text: "A G6 on firmware 43.22.54 is now on the tested list, so DTS turns on with one press.", tvs: ["w25"] },
      { type: "better", text: "Full Dolby Vision (FEL) now works on a G6 too.", tvs: ["w25"] }
    ] },
    { version: "2.128.3", items: [
      { type: "fix", text: "Back on the app's home screen did nothing. Now it leaves the app, and newer TVs ask you first. Tried on a C5." },
      { type: "fix", text: "DTS-HD could be turned on with the receiver on optical, where it can't work. Now it's greyed out there, with the reason. On a C1 the same goes for DTS from HDMI devices.", tvs: ["c1", "cx"] },
      { type: "better", text: "A C6 on firmware 43.11.71 is now on the tested list, so DTS turns on with one press.", tvs: ["w25"] },
      { type: "better", text: "A C2 on firmware 43.21.74 is now on the tested list, so DTS turns on with one press.", tvs: ["w25"] }
    ] },
    { version: "2.128.2", items: [
      { type: "new", text: "Experimental switch under DTS from HDMI devices: Prevent short dropouts. Turn it on when the sound from a player on HDMI cuts out for under a second. It needs firmware 03.53.45. Works on a C1 with a soundbar.", tvs: ["c1"] },
      { type: "better", text: "A G2 on firmware 43.22.27 is now on the tested list, so DTS turns on with one press.", tvs: ["w25"] },
      { type: "fix", text: "On a C9, E9 or W9 the app said that DTS isn't available. Now it says that the TV plays DTS by itself.", tvs: ["native"] }
    ] },
    { version: "2.128.1", items: [
      { type: "fix", text: "Subtitles inside MP4 files lost the first one or two letters of every line. Now they show whole. Tried on a C5.", tvs: ["w25"] },
      { type: "better", text: "A C3 on firmware 43.21.96 is now on the tested list, so DTS turns on with one press.", tvs: ["w25"] },
      { type: "better", text: "A C1 on firmware 03.36.50 is now on the tested list, so DTS turns on with one press.", tvs: ["c1"] },
      { type: "better", text: "A UN73 on firmware 04.50.56 is now on the tested list, so DTS turns on with one press.", tvs: ["cx"] }
    ] },
    { version: "2.128.0", items: [
      { type: "new", text: "A UR73 with webOS 23, and other TVs with the same board, can now play DTS in stereo. Works on a 65UR73. Two experimental extras aren't tested on a TV yet: Dolby Digital 5.1 for a receiver on optical or ARC, on the Sound screen, and Decode TrueHD.", tvs: ["c2"] },
      { type: "new", text: "Experimental switch in More settings: DTS from HDMI devices. A player on one HDMI input can send DTS, DTS-HD and DTS:X to an eARC receiver. It needs firmware 03.53.45 and DTS-HD picked. Works on a C1 with a soundbar.", tvs: ["c1"] }
    ] },
    { version: "2.127.0", items: [
      { type: "new", text: "TVs with webOS 5 and a Realtek chip, like the BX, can now send DTS to a receiver or soundbar as Dolby Digital Plus 5.1 instead of stereo. It's an experimental switch in More settings. Tried on a BX with a Sonos soundbar.", tvs: ["cx"] },
      { type: "better", text: "On a TV nobody has tested yet, the app now asks you to try DTS first and to send a report after that. Before, it said risky and asked for the report first." },
      { type: "better", text: "A C5 on firmware 33.30.80 is now on the tested list, so DTS turns on with one press.", tvs: ["w25"] },
      { type: "fix", text: "On some TVs the test clips didn't download. Now they do." }
    ] },
    { version: "2.126.0", items: [
      { type: "fix", text: "With Full Dolby Vision (FEL) on, some films stuttered, A Bronx Tale for example. Now they play smoothly. Tried on a C5, and on a C4 with webOS 26.", tvs: ["w25"] },
      { type: "fix", text: "With Full Dolby Vision (FEL) on, some films could stutter. Now they should play smoothly. Tried on a C5, not on a C1 yet.", tvs: ["c1"] },
      { type: "better", text: "App updates now finish by themselves, without Apply. After this one, open the app once more. If you update in the app, later ones don't need that. Tried on a C5." }
    ] },
    { version: "2.125.0", items: [
      { type: "new", text: "A B1, a QNED91 and other webOS 6 TVs with the same chip can now send DTS to the receiver as Dolby Digital 5.1. Pick it on the Sound screen. Works on a B1 and a QNED91.", tvs: ["c1"] },
      { type: "new", text: "DTS from HDMI devices now also works while the TV's speakers and a soundbar play together (WOW Orchestra). Tried on a G5 with an LG soundbar.", tvs: ["w25"] },
      { type: "fix", text: "Dolby Digital Plus 7.1 without Atmos was only chopped clicks on an eARC receiver. Now it plays. Tried on a C5 with a Marantz.", tvs: ["w25"] },
      { type: "fix", text: "In MKV films, Dolby Digital Plus 7.1 from a Blu-ray reached the receiver as plain Dolby Digital, without its Atmos. Now it arrives as Dolby Digital Plus. Tried on a C1 with a Denon.", tvs: ["c1"] },
      { type: "better", text: "The app keeps DTS from turning into loud noise at the receiver after Dolby Atmos or an MP3. It now does that without a step that could crash the TV's sound chip. Tried on a C1 with DTS picked, not on a G1 or CX yet.", tvs: ["c1", "cx"] },
      { type: "better", text: "The app is much smaller: 10 MB to download instead of 41 MB. The TV now gets the test clips from GitHub the first time you run a test." },
      { type: "better", text: "Full-rate DTS-HD now says that TrueHD only goes to the receiver with it on.", tvs: ["c1", "cx"] },
      { type: "fix", text: "The message about a playing test clip stayed on the screen after the clip had ended. Now it goes away." }
    ] },
    { version: "2.124.4", items: [
      { type: "fix", text: "Films with very large subtitle fonts in the file, like some anime, stopped with a playback error when they were streamed. Now they play. Tried on a C5, not on a C1 yet.", tvs: ["w25", "c1"] },
      { type: "fix", text: "With 5.1 when the TV decodes on, films with DTS or TrueHD didn't open. Now they should, no TV has run it yet.", tvs: ["c2"] },
      { type: "better", text: "A G4 on firmware 43.21.73 or 43.21.96 is now on the tested list, so DTS turns on without Try anyway.", tvs: ["w25"] }
    ] },
    { version: "2.124.3", items: [
      { type: "fix", text: "On webOS 5 and 6 the app never offered new versions or test versions. Now it does.", tvs: ["cx", "c1"] }
    ] },
    { version: "2.124.2", items: [
      { type: "fix", text: "Making the full report while something was playing could leave the TV without sound until a restart. The part of the report that could do that is gone." }
    ] },
    { version: "2.124.1", items: [
      { type: "new", text: "More settings has a new experimental switch, Fix slow Wi-Fi. It's for Wi-Fi that sometimes gets very slow until the TV reconnects: the app measures the speed every 10 minutes and reconnects when it's very slow. Tried on a C5, where a film played on through a reconnect. It hasn't met a real slow spell yet." }
    ] },
    { version: "2.124.0", items: [
      { type: "new", text: "More settings, This TV now has Test versions: fixes and features for your TV that somebody still has to try. Pick one and the app installs it like an update." },
      { type: "fix", text: "Plex offered no DTS after the TV started, although Show DTS tracks in apps was on. Now it does. After you turn that switch on, restart the TV once.", tvs: ["w25"] },
      { type: "fix", text: "With DTS from HDMI devices on, a PC or player on HDMI could lose its picture and sound for a moment, again and again, when the TV dropped the receiver's sound for a second. Now the app ignores such short drops. Tried on a C5 over optical, not with an eARC receiver yet.", tvs: ["w25"] },
      { type: "fix", text: "With DTS from HDMI devices on, the TV could stay silent and say that the audio isn't supported, because it also needs Show DTS tracks in apps. Now the switch turns on both. Kodi 22 can't play DTS while that's on.", tvs: ["w25"] },
      { type: "fix", text: "After you changed DTS from HDMI devices or Show DTS tracks in apps, players on HDMI only sent stereo to an eARC soundbar or receiver until the TV was restarted. Now they keep multichannel sound. Tried on a C5.", tvs: ["w25"] },
      { type: "fix", text: "Dolby Atmos in TrueHD did nothing when the TV plays on its speakers and the optical output at the same time. Now it works there too. Tried on a G6.", tvs: ["w25"] },
      { type: "better", text: "With DTS-HD and TrueHD picked, a receiver that takes DTS but no DTS-HD now gets DTS 5.1 on webOS 25, instead of sound decoded by the TV. Tried on a C5 with a Sonos soundbar.", tvs: ["w25"] },
      { type: "better", text: "A G1 on firmware 03.53.45 is now on the tested list, so DTS turns on without Try anyway.", tvs: ["c1"] },
      { type: "better", text: "On a B1 and other webOS 6 TVs with the same chip, DTS is loud noise at the receiver. Now the app warns you and asks for a second press first.", tvs: ["c1"] },
      { type: "better", text: "A BX and a NANO79 on firmware 04.64.00 are now on the tested list, so DTS turns on without Try anyway.", tvs: ["cx"] }
    ] },
    { version: "2.123.3", items: [
      { type: "fix", text: "DTS-HD and TrueHD could stay greyed out with Digital Sound Output on Pass Through, because the TV can report Auto until a video plays. Now the app says what the TV reports, and you can press twice to pick it anyway.", tvs: ["w25"] }
    ] },
    { version: "2.123.2", items: [
      { type: "fix", text: "With TrueHD on LG's own route on, the TrueHD test slowed down or went silent when the clip started again. The same could happen to a film played again after its end. Now both keep playing. Tried on a C2.", tvs: ["w25"] }
    ] },
    { version: "2.123.1", items: [
      { type: "fix", text: "If you changed the TV's sound output while the app was open, the app still showed the old one, so DTS-HD could stay greyed out. Now it looks again when you come back from the TV's settings." }
    ] },
    { version: "2.123.0", items: [
      { type: "new", text: "NanoCell and LCD TVs with webOS 5 and a Realtek chip can now send DTS to an ARC or eARC receiver: pick DTS on the Sound screen. Experimental, it works on a NANO91 with an Onkyo. Keep the receiver turned down at first.", tvs: ["cx"] },
      { type: "better", text: "A NANO91 on firmware 04.63.25 is now on the tested list, so DTS turns on without Try anyway.", tvs: ["cx"] },
      { type: "fix", text: "Turn off forgot that you picked DTS-HD. Now it's still picked when you turn DTS on again.", tvs: ["c1", "cx"] },
      { type: "fix", text: "Installing the app again right after removing it could say that your TV isn't on the supported list. Now the app says that the TV is still cleaning up, and goes on by itself.", tvs: ["w25"] }
    ] },
    { version: "2.122.0", items: [
      { type: "fix", text: "Switching from a TrueHD or DTS-HD track to a Dolby Digital Plus track sent PCM to the receiver. Now it gets Dolby Digital Plus.", tvs: ["c1"] },
      { type: "better", text: "A C1 on firmware 03.40.87 is now on the tested list, so DTS and DTS-HD turn on without Try anyway.", tvs: ["c1"] }
    ] },
    { version: "2.121.7", items: [
      { type: "fix", text: "Dolby Vision profile 7 MP4 films with two video tracks didn't start with Full Dolby Vision (FEL) on. Now they play, with both layers.", tvs: ["w25"] },
      { type: "fix", text: "If you remove the app while the TV is on, other apps have their sound back after about 10 seconds. Before, it took about half a minute.", tvs: ["w25"] },
      { type: "fix", text: "Removing the app while the TV is on no longer leaves its startup link behind. No TV has tried this yet.", tvs: ["c1", "cx", "c2", "native"] },
      { type: "better", text: "An A2 on firmware 33.31.75 is now on the tested list, so DTS turns on without Try anyway.", tvs: ["w25"] }
    ] },
    { version: "2.121.6", items: [
      { type: "better", text: "A C2, G2 or CS on a firmware nobody has tested yet now gets Try anyway, if LG's files on it are the same as on a TV the app knows. Before, the app refused it.", tvs: ["c2"] },
      { type: "better", text: "A G3 on firmware 43.21.71 is now on the tested list, so DTS turns on without Try anyway.", tvs: ["w25"] }
    ] },
    { version: "2.121.5", items: [
      { type: "new", text: "A C2, G2 or CS on firmware 13.30.85 (webOS 23) can now turn on DTS. It has the same LG files as two CS TVs where DTS plays, but no TV on this firmware has run it yet.", tvs: ["c2"] }
    ] },
    { version: "2.121.3", items: [
      { type: "new", text: "The switch 5.1 when the TV decodes now also covers the TV speakers and a soundbar playing together (WOW Orchestra): DTS films should reach the soundbar as Dolby instead of stereo. Experimental, no TV has run it yet.", tvs: ["w25"] }
    ] },
    { version: "2.121.2", items: [
      { type: "fix", text: "The Update button also shows when you come back to the app, not only after you close and reopen it." },
      { type: "better", text: "What's new stays on the home screen after you've read it." }
    ] },
    { version: "2.121.1", items: [
      { type: "better", text: "Turning DTS to a receiver, DTS-HD or DTS from HDMI devices on or off is up to 15 seconds faster.", tvs: ["w25"] },
      { type: "better", text: "DTS:X to the receiver asks for a second press on a TV that isn't on the tested list." }
    ] },
    { version: "2.121.0", items: [
      { type: "new", text: "On a C2, G2 or CS with webOS 23, the new switch Send DTS to the receiver sends DTS, DTS-HD and DTS:X to an eARC receiver. Experimental: it worked on one CS with a test script, and no TV has run the switch yet.", tvs: ["c2"] },
      { type: "better", text: "Dolby Atmos in TrueHD now has a first report from a C6: the TV shows Dolby Atmos, with a soundbar on Auto and with the TV speakers and a soundbar together.", tvs: ["w25"] }
    ] },
    { version: "2.120.4", items: [
      { type: "fix", text: "A film could, rarely, freeze at the start or at a change of sound track, and leave the TV without sound until a restart.", tvs: ["w25"] },
      { type: "fix", text: "Closing a film could, rarely, leave the TV without sound until a restart.", tvs: ["w25"] },
      { type: "fix", text: "Dolby Digital Plus tracks from Blu-ray discs without Atmos could reach a receiver as stereo. They should now go out as Dolby Digital Plus. Not tested with a receiver yet.", tvs: ["w25"] }
    ] },
    { version: "2.120.3", items: [
      { type: "fix", text: "A film could hang when it jumped right after a change between an AAC sound track and a Dolby or DTS one.", tvs: ["w25"] },
      { type: "fix", text: "Jumping in a film right while the TV changed between two Dolby sound tracks could leave the TV without sound until a restart.", tvs: ["w25"] },
      { type: "fix", text: "A film could go on from the wrong place when it jumped right after a change to a Dolby sound track.", tvs: ["w25"] }
    ] },
    { version: "2.120.2", items: [
      { type: "new", text: "Dolby Atmos in TrueHD, for the TV's own speakers, now also shows on a C2, C3, C4, C6, G4 and G5 with firmware we've checked. Not tested on those TVs yet. If TrueHD is silent, turn it off.", tvs: ["w25"] },
      { type: "new", text: "Dolby Atmos in TrueHD also runs for a soundbar or receiver when Digital Sound Output is on Auto, and for the TV speakers and a soundbar together. Experimental, not tested on a TV yet.", tvs: ["w25"] },
      { type: "better", text: "Full Dolby Vision (FEL) and Full-frame Dolby Vision now work together.", tvs: ["w25"] },
      { type: "fix", text: "With the sound on the TV speakers and the soundbar together, as with WOW Orchestra, the app didn't say why DTS wasn't sent. It now says to pick the soundbar alone.", tvs: ["w25"] }
    ] },
    { version: "2.120.1", items: [
      { type: "fix", text: "With Dolby Atmos in TrueHD on, the TV could lose all sound until a restart when a film jumped just as its sound track changed.", tvs: ["w25"] }
    ] },
    { version: "2.120.0", items: [
      { type: "better", text: "More settings: example pictures under some switches show what they change.", tvs: ["w25", "c1"] }
    ] },
    { version: "2.119.0", items: [
      { type: "new", text: "Experimental switch in More settings: Dolby Atmos in TrueHD, for the TV's own speakers. LG's Dolby decoder then plays TrueHD films with their Atmos sound. Only for a C5 on firmware 33.31.68 so far.", tvs: ["w25"] },
      { type: "fix", text: "Dolby Vision profile 7 films played as HDR10 on a C6.", tvs: ["w25"] },
      { type: "fix", text: "The app said it was waiting for a receiver when one was connected but the TV's sound settings kept DTS from it. It now says which setting.", tvs: ["w25"] }
    ] },
    { version: "2.118.0", items: [
      { type: "new", text: "Experimental switch in More settings: TrueHD on LG's own route. LG then knows a film has Dolby Atmos, so the TV can show its Atmos notice.", tvs: ["w25"] },
      { type: "fix", text: "TV sound could stop when a TrueHD film started on a soundbar or receiver. AV Sync now does nothing during DTS-HD and TrueHD films sent there.", tvs: ["w25"] },
      { type: "fix", text: "A film that resumed after a slow start could play as noise on a soundbar or receiver.", tvs: ["w25"] },
      { type: "fix", text: "Messages told you to press Enable, a button the app no longer has." }
    ] },
    { version: "2.117.1", items: [
      { type: "fix", text: "TrueHD films could start with about a second of noise on a soundbar or receiver.", tvs: ["w25"] }
    ] },
    { version: "2.117.0", items: [
      { type: "new", text: "Experimental switch in More settings: Smoother films over HTTPS, for large films that stutter from a secure (https) address. Needs firmware 04.64.00. Works on a C1, not tested on a CX yet.", tvs: ["cx"] }
    ] },
    { version: "2.116.0", items: [
      { type: "new", text: "Experimental switch in More settings: Smoother films over HTTPS, for large films that stutter from a secure (https) address. Needs firmware 03.53.45.", tvs: ["c1"] }
    ] },
    { version: "2.115.0", items: [
      { type: "new", text: "This What's new screen. You can open it again from More settings." },
      { type: "better", text: "The app now keeps all its files in its own folder, so removing the app removes them too. Press Apply to move them.", tvs: ["w25", "c1", "c2", "cx"] },
      { type: "better", text: "MKV films with many subtitle or sound tracks should play without stutter. Not tested on one of these TVs yet.", tvs: ["cx", "c2"] },
      { type: "better", text: "You can open every section while the app is still checking the TV." },
      { type: "fix", text: "The app never finished checking the TV when its sound had stopped responding. The app now tells you to unplug the TV.", tvs: ["w25"] }
    ] },
    { version: "2.114.1", items: [
      { type: "fix", text: "DTS-HD sent to a soundbar or receiver could play as static when a film resumed.", tvs: ["w25"] }
    ] },
    { version: "2.114.0", items: [
      { type: "new", text: "Switch in More settings: Smoother MKV films with many tracks. For stutter in LG's own player, not tested on a real TV yet.", tvs: ["native"] },
      { type: "better", text: "MKV films with many subtitle or sound tracks play at full speed.", tvs: ["w25", "c1"] }
    ] },
    { version: "2.113.1", items: [
      { type: "fix", text: "DTS-HD could stay off on the receiver after a switch from a Dolby track.", tvs: ["cx"] },
      { type: "fix", text: "Show DTS tracks in apps failed on TVs where LG already has it on.", tvs: ["w25"] }
    ] },
    { version: "2.113.0", items: [
      { type: "new", text: "Experimental switch in More settings: Full Dolby Vision (FEL), for profile 7 films. Needs firmware 03.53.45.", tvs: ["c1"] }
    ] },
    { version: "2.112.3", items: [
      { type: "fix", text: "Receivers played plain DTS from webOS 26 as loud noise. The TV now decodes it itself.", tvs: ["w25"] },
      { type: "fix", text: "A film that resumed on a saved sound track could stay silent.", tvs: ["w25"] },
      { type: "fix", text: "A film could crash, though rarely, when it closed right after a sound track switch.", tvs: ["w25"] }
    ] },
    { version: "2.112.0", items: [
      { type: "new", text: "UHD Blu-ray films in M2TS files play in Dolby Vision.", tvs: ["w25"] },
      { type: "new", text: "Experimental switch in More settings: DTS from HDMI devices, for a receiver on optical or ARC.", tvs: ["w25"] },
      { type: "fix", text: "Full Dolby Vision (FEL) froze on real films and broke the picture after a skip.", tvs: ["w25"] }
    ] }
  ];

  var TYPES = [["new", "New"], ["better", "Improved"], ["fix", "Fixed"]];

  /** Items under their headings, without the empty ones: [{title, items}]. */
  function groups(items) {
    return TYPES.map(function (t) {
      return { title: t[1], items: items.filter(function (i) { return i.type === t[0]; }) };
    }).filter(function (g) { return g.items.length; });
  }

  /* a.b.c versus x.y.z, number by number: above 0 if a is newer. */
  function compare(a, b) {
    var x = String(a).split("."), y = String(b).split(".");
    for (var i = 0; i < 3; i++) {
      var d = (parseInt(x[i], 10) || 0) - (parseInt(y[i], 10) || 0);
      if (d) return d;
    }
    return 0;
  }

  /** What this kind of TV shows: [{version, items}], up to the app's own version. */
  function forTv(kind, version) {
    return NEWS.map(function (n) {
      return { version: n.version, items: n.items.filter(function (i) {
        return !i.tvs || i.tvs.indexOf(kind) >= 0;
      }) };
    }).filter(function (n) { return n.items.length && compare(n.version, version) <= 0; });
  }

  /** True when that list has something newer than the version it was last opened on. */
  function hasNew(kind, version, seen) {
    return forTv(kind, version).some(function (n) { return compare(n.version, seen) > 0; });
  }

  var api = { NEWS: NEWS, TYPES: TYPES, groups: groups, compare: compare, forTv: forTv, hasNew: hasNew };
  if (typeof module === "object" && module.exports) module.exports = api;
  else root.DtsNews = api;
})(this);
