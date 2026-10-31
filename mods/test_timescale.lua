-- test_timescale.lua - quick CppCall probe for SetTimeScale, bind F4
local TAG = 'TEST_TS'
local frozen = false

DBH.OnFrame(function()
  if DBH.Input and DBH.Input.WasPressed and DBH.Input.WasPressed('F4') then
    frozen = not frozen
    local val = frozen and 0 or 1
  local receivers = {
    {name='GC_VARIABLE_CONTAINER', obj=QDScript and QDScript.GC_VARIABLE_CONTAINER and QDScript.GC_VARIABLE_CONTAINER['']},
    {name='GS_3D_ENGINE', obj=QDScript and QDScript.GS_3D_ENGINE and QDScript.GS_3D_ENGINE['']},
    {name='GameManager', obj=(QDScript and QDScript.GO_4d4a19cbbd3d106e and QDScript.GO_4d4a19cbbd3d106e['']) or nil},
  }
  local best = nil; local best_res = nil
  for _, r in ipairs(receivers) do
    if r.obj then
      local ok2, res2 = pcall(function() return CppCall(r.obj, 'SetTimeScale', val) end)
      DBH.Log(string.format('%s try %s ok=%s res=%s', TAG, r.name, tostring(ok2), tostring(res2)))
      if ok2 then best = r.name; best_res = res2 end
    end
  end
  DBH.Log(string.format('%s F4 -> %s value=%d best=%s res=%s', TAG,
    frozen and 'FREEZE' or 'UNFREEZE', val, tostring(best), tostring(best_res)))
  end
end)

DBH.Log(TAG .. ' loaded; F4 toggles SetTimeScale probe')
