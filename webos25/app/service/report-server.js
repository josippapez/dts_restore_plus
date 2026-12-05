/* Serves the full report to a phone on the same network, for a few minutes.
 *
 *   node report-server.js DIR TOKEN PORT LIFETIME_MS
 *
 * DIR holds report.txt. Only /TOKEN (a page) and /TOKEN/report.txt answer; any other
 * path gets a 404, so the random token is the only way in. It writes its pid to
 * DIR/server.pid once it listens, and exits after LIFETIME_MS. Started detached by the
 * service's shareReport. ES5 and core modules only: it runs on the TV's own node. */
var http = require("http");
var fs = require("fs");

var dir = process.argv[2], token = process.argv[3];
var port = parseInt(process.argv[4], 10), lifetime = parseInt(process.argv[5], 10);
if (!dir || !/^[0-9a-f]{32}$/.test(token || "") || !(port > 0) || !(lifetime > 0)) {
  console.error("usage: report-server.js DIR TOKEN PORT LIFETIME_MS");
  process.exit(2);
}

function esc(s) { return s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;"); }

function page(text) {
  return '<!DOCTYPE html><html><head><meta charset="utf-8">' +
    '<meta name="viewport" content="width=device-width,initial-scale=1"><title>DTS Enabler report</title>' +
    '<style>body{font:16px system-ui,sans-serif;margin:16px;color:#111}' +
    'pre{white-space:pre-wrap;word-break:break-all;font:12px ui-monospace,monospace;background:#f2f2f2;padding:8px}' +
    '.b{display:inline-block;margin:0 8px 8px 0;padding:10px 14px;font:inherit;border:1px solid #888;' +
    'border-radius:6px;background:#fff;color:#111;text-decoration:none}</style></head><body>' +
    '<h1>DTS Enabler report</h1>' +
    '<p>Attach the file to a new issue on GitHub, or copy the text and paste it there.</p>' +
    '<p><a class="b" href="/' + token + '/report.txt" download="dts-enabler-report.txt">Download</a>' +
    '<button class="b" id="copy">Copy</button>' +
    '<a class="b" href="https://github.com/josippapez/dts_restore_plus/issues/new/choose">New issue on GitHub</a></p>' +
    '<pre id="report">' + esc(text) + '</pre>' +
    // The page is plain http, where phones have no clipboard API: select the text and copy it.
    '<script>document.getElementById("copy").onclick=function(){' +
    'var r=document.createRange();r.selectNodeContents(document.getElementById("report"));' +
    'var s=window.getSelection();s.removeAllRanges();s.addRange(r);var ok=false;' +
    'try{ok=document.execCommand("copy")}catch(e){}' +
    'this.textContent=ok?"Copied":"Selected. Copy it now";};</script>' +
    '</body></html>';
}

var server = http.createServer(function (req, res) {
  var head = { "Cache-Control": "no-store", "Referrer-Policy": "no-referrer", "X-Content-Type-Options": "nosniff" };
  var url = (req.url || "").split("?")[0];
  if (req.method !== "GET" || (url !== "/" + token && url !== "/" + token + "/report.txt")) {
    head["Content-Type"] = "text/plain; charset=utf-8";
    res.writeHead(404, head);
    res.end("Not found\n");
    return;
  }
  var text;
  try { text = fs.readFileSync(dir + "/report.txt", "utf8"); } catch (e) { text = "The report is gone. Make a new one on the TV.\n"; }
  if (url === "/" + token) {
    head["Content-Type"] = "text/html; charset=utf-8";
    res.writeHead(200, head);
    res.end(page(text));
    return;
  }
  head["Content-Type"] = "text/plain; charset=utf-8";
  head["Content-Disposition"] = 'attachment; filename="dts-enabler-report.txt"';
  res.writeHead(200, head);
  res.end(text);
});

server.on("error", function (e) {
  console.error(e.message);
  process.exit(1);
});
server.listen(port, "0.0.0.0", function () {
  fs.writeFileSync(dir + "/server.pid", String(process.pid));
});
setTimeout(function () { process.exit(0); }, lifetime);
