/* The test clips. They aren't in the package: they were more than half of it, and most people
 * never play them. get-clip.js gets one from our GitHub release the first time something needs it.
 * The originals are in restore/testfiles. How to publish a changed one: RELEASING.md. */
"use strict";

var CLIPS_URL = "https://github.com/josippapez/dts_restore_plus/releases/download/test-clips-1/";
// The page has the same names and sizes in TEST_FILES (js/screens.js).
var CLIPS = {
  mp4:    { file: "DTS-in-mp4.mp4",     size: 2687264,
            sha256: "228208a77a6d55ea2e47ae9107585da3358b3b141a97b922fd4994e38299696b" },
  ts:     { file: "DTS-HD-MA-5.1.ts",   size: 10240000,
            sha256: "8fcaf87ef8008a4a9b8923933a71606ff335bf496965cf85e3869370f743fa57" },
  m2ts:   { file: "DTS-HD-MA-5.1.m2ts", size: 10457856,
            sha256: "c5498ac591efa951a4719961b3b8725ace93c620079dfd22d602b58422e58ec9" },
  truehd: { file: "TrueHD-5.1.mkv",     size: 585933,
            sha256: "ec5bb29bb9c797ac3dc8f246eb3c70806661d9ef7fdde4459a771ba958a4aa2a" }
};

module.exports = {
  CLIPS_URL: CLIPS_URL,
  CLIPS: CLIPS
};
