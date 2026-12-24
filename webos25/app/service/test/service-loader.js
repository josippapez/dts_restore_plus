"use strict";

/* Loads service.js and the modules it requires from lib/ the way webOS does (CommonJS), but
 * inside a vm context, so the tests can stand in for the TV-only webos-service module and
 * replace internal functions (rootExec, detectProfile, ...) after load.
 *
 * Every module is compiled in one shared context with the usual module wrapper. A name a
 * module declares at its top level (a function, a var, or a var it imports from another
 * module) is reachable through get(name) and replaceable through mock(name, value): mock
 * rebinds that name in EVERY module that declares it, which is what replacing the one
 * global binding did when the service was a single file. A name no module declares (process,
 * for one) is set on the context, as before. */
var fs = require("node:fs");
var path = require("node:path");
var vm = require("node:vm");

var SERVICE_DIR = path.resolve(__dirname, "..");
var SERVICE = path.join(SERVICE_DIR, "service.js");
var LIB = path.join(SERVICE_DIR, "lib");

function libFiles() {
  return fs.readdirSync(LIB).filter(function (f) { return /\.js$/.test(f); }).sort().map(function (f) { return path.join(LIB, f); });
}

/* The whole service as text: service.js, then every module under lib/. For the tests that
 * look for a literal in the source. */
function serviceSource() {
  return [SERVICE].concat(libFiles()).map(function (f) { return fs.readFileSync(f, "utf8"); }).join("\n");
}

/* Top-level function and var names, split into what a module defines and what it merely
 * imports from a sibling (var X = require("./mod").X;). */
function declaredNames(source) {
  var defined = {}, imported = {}, m, re = /^(?:function|var) ([A-Za-z_$][\w$]*)(.*)$/gm;
  while ((m = re.exec(source))) {
    if (/^ = require\("\.\//.test(m[2])) imported[m[1]] = true; else defined[m[1]] = true;
  }
  return {defined: defined, imported: imported};
}

// Appended to each module: reads and rebinds that module's own top-level names.
var PEEK = "\n;module.__peek = function (n) { return eval(n); };" +
  "\nmodule.__poke = function (n, v) { eval(n + ' = v'); };\n";

function loadService(FakeService, globals) {
  var context = Object.assign({
    Buffer: Buffer, console: console,
    // The service's 30 s idle exit must neither hold a test file open nor end it.
    setTimeout: function (fn, ms) { var t = setTimeout(fn, ms); t.unref(); return t; },
    clearTimeout: clearTimeout, process: {exit: function () {}}
  }, globals);
  vm.createContext(context);
  var cache = {};

  function requireFrom(dir) {
    return function (name) {
      if (name === "webos-service") return FakeService;
      if (name.charAt(0) !== ".") return require(name);
      if (name.slice(-5) === ".json") return require(path.resolve(dir, name));
      return load(path.resolve(dir, name.slice(-3) === ".js" ? name : name + ".js"));
    };
  }
  function load(file) {
    if (cache[file]) return cache[file].exports;
    var source = fs.readFileSync(file, "utf8");
    var mod = {exports: {}, names: declaredNames(source)};
    cache[file] = mod;
    var fn = vm.runInContext("(function (exports, require, module, __filename, __dirname) {" + source + PEEK + "})", context, {filename: file});
    fn.call(mod.exports, mod.exports, requireFrom(path.dirname(file)), mod, file, path.dirname(file));
    return mod.exports;
  }

  var exports = load(SERVICE);
  var modules = Object.keys(cache).map(function (f) { return cache[f]; });

  return {
    exports: exports,
    get: function (name) {
      for (var i = 0; i < modules.length; i++) if (modules[i].names.defined[name]) return modules[i].__peek(name);
      throw new Error("no module defines " + name);
    },
    mock: function (name, value) {
      // The service directory used to be __dirname; it is SERVICE_DIR now that the code sits in lib/.
      var local = name === "__dirname" ? "SERVICE_DIR" : name, found = false;
      modules.forEach(function (m) {
        if (m.names.defined[local] || m.names.imported[local]) { m.__poke(local, value); found = true; }
      });
      if (!found) context[name] = value;
    }
  };
}

module.exports = {SERVICE_DIR, SERVICE, LIB, libFiles, serviceSource, loadService};
