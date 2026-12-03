-- DBH fault-recovery smoke test (Phase 5, docs/history/phase3-journal.md §26.3/§26.6).
--
-- PURPOSE: prove that a mod-issued CppCall which faults *inside the engine* is
-- recovered by the crash guard and surfaced as a catchable Lua error, instead of
-- taking the process down.
--
-- The first draft passed a bogus numeric receiver (0xDEADBEEF) and the engine
-- rejected it gracefully (no fault), so it proved nothing. The documented fault
-- (docs/history/phase3-journal.md §18.1 / §21.12) is passing a *valid service handle* in a
-- slot the census shows carries an object handle (`lud`): the engine then
-- dereferences a service as a game object and faults.
--
-- This version tries one candidate per frame and logs each result:
--   ok=false err=DBH: CppCall faulted inside the engine   -> recovery WORKED
--   game death with the last line naming a candidate       -> recovery FAILED
--   ok=true for every candidate                            -> no trigger, retry
--
-- Deliberately inert by default: deployed as faulttest.lua.off. Rename it to
-- faulttest.lua while the game runs; the ~2 s hot-reload poll loads it.

local function svc(name)
  local c = QDScript and QDScript[name]
  if c == nil then return nil end
  return c['']
end

local cands = {
  { 'S18: HasVariable("LockFrameRate", object-slot = GS_GLOBAL_VARIABLES service)', function()
      local a, b = svc('GC_VARIABLE_CONTAINER'), svc('GS_GLOBAL_VARIABLES')
      assert(a and b, 'missing singleton')
      CppCall(a, 'HasVariable', 'LockFrameRate', b)
    end },
  { 'GetVariableInt("TSDone", object-slot = GAME_ENGINE_SERVICE)', function()
      local a, b = svc('GC_VARIABLE_CONTAINER'), svc('GAME_ENGINE_SERVICE')
      assert(a and b, 'missing singleton')
      CppCall(a, 'GetVariableInt', 'TSDone', b)
    end },
  { 'HasVariable("LockFrameRate", object-slot = GC_VARIABLE_CONTAINER itself)', function()
      local a = svc('GC_VARIABLE_CONTAINER')
      assert(a, 'missing singleton')
      CppCall(a, 'HasVariable', 'LockFrameRate', a)
    end },
  { 'GetVariableInt("TSDone", object-slot = GC_SCRIPT_CONTEXT)', function()
      local a, b = svc('GC_VARIABLE_CONTAINER'), svc('GC_SCRIPT_CONTEXT')
      assert(a and b, 'missing singleton')
      CppCall(a, 'GetVariableInt', 'TSDone', b)
    end },
  { 'GetVariableComInstance("LockFrameRate", object-slot = GS_GLOBAL_VARIABLES)', function()
      local a, b = svc('GC_VARIABLE_CONTAINER'), svc('GS_GLOBAL_VARIABLES')
      assert(a and b, 'missing singleton')
      CppCall(a, 'GetVariableComInstance', 'LockFrameRate', b)
    end },
}

local i = 0
DBH.OnFrame(function(frame)
  if i >= #cands then return end
  i = i + 1
  local name, fn = cands[i][1], cands[i][2]
  local ok, err = pcall(fn)
  DBH.Log('faulttest[' .. i .. '/' .. #cands .. ']: ' .. name
          .. ' -> ok=' .. tostring(ok) .. ' err=' .. tostring(err))
end)
