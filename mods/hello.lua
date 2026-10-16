-- DBH sample mod — exercises the Phase 4 Lua bridge.
--
-- Loaded by DBHook from <game>\mods\*.lua. Proves three things:
--   1. the C -> Lua injection worked (this file runs at all),
--   2. DBH.Log reaches DBHook.log from Lua,
--   3. DBH.OnFrame delivers a per-frame event into Lua.

DBH.Log("hello from the mod sandbox (DBH " .. tostring(DBH.version) .. ")")

local ticks = 0

DBH.OnFrame(function(frame)
  ticks = ticks + 1
  -- ~once every 5 s at 60 fps
  if ticks % 300 == 0 then
    DBH.Log("heartbeat: frame=" .. frame .. " ticks=" .. ticks)
  end
end)
