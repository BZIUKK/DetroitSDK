local say = DBH.Log
local done = false

DBH.OnFrame(function(frame)
  if done or frame < 3000 then return end
  done = true
  for _, id in ipairs({13076, 13077, 247, 3858, 6579, 21446, 21447, 1817}) do
    local ok, obj = pcall(NewOS, "", 1023, id)
    local name = "?"
    if ok and obj ~= nil then
      local nok, n = pcall(function() return obj:GetEventName() end)
      if nok then name = tostring(n) end
    end
    say("SNDPTR: " .. id .. " ok=" .. tostring(ok) .. " obj=" .. tostring(obj) .. " name=" .. name)
  end
end)
