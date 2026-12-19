-- langprobe.lua - read-only probe for the engine's language getters and
-- Connor's deviance score.
--
-- Language comes from QDR.GameManager, the same getters the game's own scripts
-- use. Deviance comes from DBH.Game.Relations.GetRelation('deviance') when the
-- optional relations helper is loaded, otherwise from the generic GUID-keyed
-- Vars store. Both are read on a timer and logged only when a value changes,
-- so the log stays readable while the menu is open.
--
-- Run it, change GUI / voice / subtitle language in the menu, then start the
-- chapter. The log will show which getter follows which option and when
-- connor_deviance starts changing.

local say = DBH.Log
local INTERVAL = 60  -- frames (~1 s at 60 fps)

local function fmt(v)
  if type(v) == 'number' then
    if v == math.floor(v) then return string.format('%d', v) end
    return string.format('%.3f', v)
  end
  return tostring(v)
end

local function manager()
  if type(QDR) ~= 'table' then return nil end
  return QDR.GameManager
end

local function lang_text()
  local gm = manager()
  if type(gm) ~= 'userdata' then return 'gm=' .. type(gm) end

  local out = {}
  local ok, v

  ok, v = pcall(function() return gm:GetIhmLanguage() end)
  out[#out + 1] = 'gui=' .. (ok and fmt(v) or ('ERR:' .. tostring(v)))
  ok, v = pcall(function() return gm:GetAudioLanguage() end)
  out[#out + 1] = 'audio=' .. (ok and fmt(v) or ('ERR:' .. tostring(v)))
  ok, v = pcall(function() return gm:GetSubtitleLanguage() end)
  out[#out + 1] = 'sub=' .. (ok and fmt(v) or ('ERR:' .. tostring(v)))
  ok, v = pcall(function() return gm:GetSystemLanguage() end)
  out[#out + 1] = 'sys=' .. (ok and fmt(v) or ('ERR:' .. tostring(v)))

  return table.concat(out, ' ')
end

local function global_bool(name)
  local get_global = DBH.Game and DBH.Game.GetGlobalBool
  if type(get_global) ~= 'function' then return 'no-api' end
  local ok, v = pcall(get_global, name)
  if not ok then return 'ERR:' .. tostring(v) end
  return fmt(v)
end

local function deviance_text()
  local score = 'no-vars'
  local rel = DBH.Game and DBH.Game.Relations
  if type(rel) == 'table' and type(rel.GetRelation) == 'function' then
    local ok, v = pcall(rel.GetRelation, 'deviance')
    score = ok and fmt(v) or ('ERR:' .. tostring(v))
  elseif type(DBH.Game) == 'table' and type(DBH.Game.Vars) == 'table'
      and type(DBH.Game.Vars.GetFloat) == 'function' then
    local ok, v = pcall(DBH.Game.Vars.GetFloat,
      '07695043-4041-4776-9e8b-150918b91ce9', 'GO_15d77ed32e94a855')
    score = ok and fmt(v) or ('ERR:' .. tostring(v))
  end
  return 'deviance=' .. score .. ' isDeviant=' .. global_bool('bIsDeviant')
end

local last_lang, last_dev = nil, nil
local tick = 0

say('LANG probe: loaded; polling every ' .. INTERVAL .. ' frames')

DBH.OnFrame(function(frame)
  tick = tick + 1
  if tick % INTERVAL ~= 0 then return end

  local lang = lang_text()
  if lang ~= last_lang then
    last_lang = lang
    say('LANG frame=' .. tostring(frame) .. ' ' .. lang)
  end

  local dev = deviance_text()
  if dev ~= last_dev then
    last_dev = dev
    say('LANG frame=' .. tostring(frame) .. ' ' .. dev)
  end
end)
