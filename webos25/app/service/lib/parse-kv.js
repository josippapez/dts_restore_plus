/* Parser for the KEY=value lines the generated shell scripts print. Split out of
 * service.js; the code is moved as it was. */
"use strict";

/* ---- small helper ---- */
function parseKv(stdout) {
  var kv = {};
  (stdout || "").split("\n").forEach(function (line) {
    var i = line.indexOf("=");
    if (i > 0) kv[line.slice(0, i).trim()] = line.slice(i + 1).trim();
  });
  return kv;
}


module.exports = {
  parseKv: parseKv
};
