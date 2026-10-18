-- M5 check: did the load-path substitution take effect?
--
-- Target: {75dc9c228091bed9}Fake Progress Bar -- a shipped script that does
-- nothing but register a Luna template (uuid 5cd62361-800a-4a17-bc63-26c91f175fe3,
-- name "Fake Progress Bar"). The replacement chunk is the same script recompiled
-- with our float-ABI luac, with only the template name changed to
-- "Fake Progress Bar [DBH M5]".
--
-- The script loads in the boot burst (frame 0), so by frame 120 the template is
-- registered. If the edited name shows up here, the engine executed bytecode
-- produced by our compiler and delivered through DBHook's lua_load substitution.

local say = DBH.Log

local UUID = "5cd62361-800a-4a17-bc63-26c91f175fe3"
local WANT = "Fake Progress Bar [DBH M5]"

local frames = 0
local done = false

DBH.OnFrame(function()
  if done then return end
  frames = frames + 1
  if frames < 120 then return end
  done = true

  local t = QDR and QDR[UUID]
  if t == nil then
    say("M5: template " .. UUID .. " not registered (nil)")
    return
  end
  say("M5: template name = " .. tostring(t._name) ..
      " uuid=" .. tostring(t._uuid) ..
      " runtime=" .. tostring(t._runtime_id))
  if tostring(t._name) == WANT then
    say("M5: ** SUBSTITUTION CONFIRMED **")
  else
    say("M5: name unchanged - substitution did not take effect")
  end
end)
