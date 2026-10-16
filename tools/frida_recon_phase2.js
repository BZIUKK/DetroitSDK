'use strict';
// Phase 2 recon: when does the game load DXGI_Helper.dll, and can we read the
// frame dispatcher scheduler (base+0x2A171E8 -> +8) from outside?
// Evidence only; nothing is hooked in the game's hot paths beyond the loader.
// Frida 17+ API: Module.findExportByName was removed -> use Process.findModuleByName.

var GAME = /DetroitBecomeHuman\.exe/i;
var t0 = Date.now();
var loadCount = 0;

function findExport(modName, fn) {
  try {
    var m = Process.findModuleByName(modName);
    if (!m) return null;
    if (typeof m.findExportByName === 'function') return m.findExportByName(fn);
    if (typeof m.getExportByName === 'function') { try { return m.getExportByName(fn); } catch (e) { return null; } }
  } catch (e) {}
  return null;
}

function gameBase() {
  var m = Process.enumerateModules().find(function (x) { return GAME.test(x.name); });
  return m ? m.base : null;
}

function readState(tag) {
  try {
    var base = gameBase();
    if (!base) { send({ t: 'state', tag: tag, err: 'no DetroitBecomeHuman.exe module' }); return; }
    var p1 = base.add(0x2A171E8).readPointer();
    var sched = p1.add(8).readPointer();
    var cur = sched.readU32();
    var frame = sched.add(0x1564 * 4).readU32();
    send({
      t: 'state', tag: tag,
      base: base.toString(), p1: p1.toString(), sched: sched.toString(),
      curTask: cur, frameCount: frame, ms: Date.now() - t0
    });
  } catch (e) {
    send({ t: 'state', tag: tag, err: String(e), ms: Date.now() - t0 });
  }
}

// Count and timestamp every DLL load; flag DXGI_Helper and other anchors.
['LoadLibraryW', 'LoadLibraryExW', 'LoadLibraryA', 'LoadLibraryExA'].forEach(function (fn) {
  var addr = findExport('kernel32.dll', fn);
  if (!addr) { send({ t: 'hook_miss', fn: fn }); return; }
  var wide = /W$/.test(fn);
  send({ t: 'hook_ok', fn: fn, addr: addr.toString() });
  Interceptor.attach(addr, {
    onEnter: function (args) {
      try { this.n = wide ? args[0].readUtf16String() : args[0].readAnsiString(); }
      catch (e) { this.n = null; }
    },
    onLeave: function (ret) {
      loadCount++;
      var n = this.n || '';
      if (/DXGI_Helper/i.test(n)) {
        send({ t: 'DXGI_HELPER_LOAD', idx: loadCount, name: n, ok: !ret.isNull(), ms: Date.now() - t0 });
      } else if (/steam_api64|dxgi\.dll|d3d11|d3d12|vulkan-1|nvapi/i.test(n)) {
        send({ t: 'anchor_load', idx: loadCount, name: n, ok: !ret.isNull(), ms: Date.now() - t0 });
      }
    }
  });
});

send({
  t: 'init',
  ms: Date.now() - t0,
  dxgiHelperAlreadyLoaded: !!Process.enumerateModules().find(function (m) { return /DXGI_Helper/i.test(m.name); }),
  addr0x2A171E8InModule: (function () {
    var b = gameBase();
    if (!b) return null;
    return b.add(0x2A171E8).toString();
  })(),
  gameDirModules: Process.enumerateModules()
    .filter(function (m) { return /DXGI_Helper|steam_api64|bink|libpad|libexpat|mfc140|vcruntime/i.test(m.name); })
    .map(function (m) { return m.name + '@' + m.base; })
});

readState('t0');

var i = 0;
var id = setInterval(function () {
  readState('sample' + i);
  if (++i > 40) clearInterval(id);
}, 4000);
