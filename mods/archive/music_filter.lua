-- music_filter.lua - mute music only, leave SFX/dialogue/ambience/UI intact.
--
-- Why this hook: every shipped Lua sound post goes through a COM controller
-- and calls SetSoundEvent(event) before Post().  PostEvent_OnAddress is not
-- used by any BigFile script (0/18,258 chunks contain that string).
--
-- We wrap QDR.Luna._create_template_instance / _get_template_instance, then
-- wrap the instance's _get_or_create_controller_com_instance.  The controller
-- returned to __init_controller_instance__ is patched before SetSoundEvent is
-- called.  SetSoundEvent is filtered by numeric event ID (GetID), with event
-- name lookup as a fallback; Post is skipped when the controller was marked
-- as carrying a music start.
--
-- Filter policy: block music starts/states, but never block stop/pause/
-- resume/None/End/Finished/Mute/FadeOut events, so the engine can always
-- release or transition music.  Generic "Mix" events are intentionally left
-- alone for the first test; add specific IDs only if a music layer leaks.

local say = DBH.Log
local VERSION = "MF3"

-- Numeric COM sound-event IDs classified as music by the extractor.  Event
-- objects returned by NewOS do not reliably expose a name to Lua, but they do
-- expose GetID(); blocking by ID is what actually catches chapter music.
local blocked_ids = {
  243, 244, 245, 246, 324, 701, 702, 704, 706, 707, 711, 1457, 1458, 1494, 1495, 1563,
  1583, 1584, 1585, 1781, 1798, 1799, 1807, 1812, 1814, 1867, 1868, 1881, 1924, 1925, 1926, 1927,
  1931, 1932, 1933, 1967, 1968, 1972, 2113, 2128, 2130, 2136, 2137, 2181, 2184, 2190, 2209, 2212,
  2214, 2352, 2363, 2448, 2450, 2644, 2645, 2646, 2647, 2650, 2651, 2652, 2653, 2672, 2769, 2862,
  3572, 4443, 5131, 6175, 6180, 6181, 6182, 6206, 6209, 6216, 6217, 6242, 6487, 6856, 6857, 6858,
  6859, 6860, 6952, 7069, 7070, 7241, 7643, 7644, 8096, 9758, 9760, 9807, 9849, 9850, 9980, 10021,
  10064, 10065, 10075, 10076, 10078, 10079, 10080, 10081, 10082, 10083, 10084, 10085, 10100, 10101, 10102, 10103,
  10171, 10172, 10190, 10191, 10216, 10217, 10530, 10899, 10999, 11000, 11001, 11308, 11309, 11311, 11417, 11418,
  11419, 11420, 11421, 11745, 11746, 11747, 11748, 11749, 11837, 11842, 11844, 11845, 11848, 12117, 12165, 12202,
  12203, 12204, 12205, 12206, 12207, 12208, 12209, 12220, 12221, 12222, 12223, 12225, 12226, 12725, 12726, 12727,
  12728, 12729, 12730, 12731, 12732, 12762, 12763, 12764, 12765, 12789, 12888, 12889, 13211, 13212, 13213, 13214,
  13215, 13216, 13217, 13218, 13231, 13232, 13373, 13374, 13375, 13376, 13377, 13378, 13388, 13412, 13413, 13416,
  13501, 13642, 13643, 13645, 13646, 13647, 13648, 13649, 13650, 13651, 13652, 13675, 13676, 13677, 13678, 13679,
  13839, 13841, 14353, 14594, 14761, 14762, 14763, 14764, 14765, 14766, 14767, 14769, 14770, 14854, 14858, 14859,
  14860, 14861, 14900, 14901, 14902, 14903, 14904, 14906, 14907, 14909, 14910, 14911, 14912, 14913, 14914, 14974,
  14976, 14977, 14978, 14980, 14982, 14983, 14984, 14985, 14986, 14987, 15004, 15147, 15148, 15149, 15150, 15151,
  15152, 15153, 15154, 15155, 15156, 15158, 15159, 15160, 15161, 15162, 15163, 15164, 15165, 15166, 16149, 16150,
  16151, 16152, 16153, 16296, 16297, 16298, 16299, 16300, 16301, 16302, 16303, 16304, 16305, 16307, 16308, 16309,
  16349, 16372, 16373, 16374, 16376, 16377, 16378, 16379, 16380, 16406, 16407, 16408, 16409, 16411, 16412, 16413,
  16414, 16416, 16417, 16434, 16435, 16436, 16437, 16439, 16440, 16441, 16442, 16444, 16548, 16549, 16550, 16551,
  16552, 16560, 16660, 17746, 17747, 17748, 17749, 17750, 17751, 17753, 17754, 17755, 17959, 17960, 17961, 18007,
  18008, 18009, 18011, 18012, 18013, 18014, 18911, 18912, 18913, 18914, 18915, 18916, 18917, 18918, 18919, 18949,
  18950, 18951, 18952, 18954, 18955, 18956, 18957, 18959, 18960, 18961, 18962, 18980, 18981, 18983, 19659, 19660,
  19661, 19662, 19663, 19664, 19676, 19677, 19678, 19755, 19763, 19817, 19818, 19819, 19820, 19821, 19822, 19823,
  19824, 19825, 19851, 19958, 19959, 19960, 19961, 19962, 19963, 19964, 19965, 19966, 19967, 19968, 19969, 19970,
  19971, 19972, 19973, 19974, 19975, 19976, 19977, 19978, 19980, 19981, 19982, 20027, 20028, 20030, 20032, 20055,
  20062, 20063, 20146, 20147, 20148, 20149, 20151, 20230, 20231, 20232, 20233, 20234, 20235, 20236, 20237, 20238,
  20239, 20240, 20245, 20246, 20247, 20248, 20275, 20315, 20316, 20317, 20318, 20319, 20320, 20321, 20322, 20334,
  20335, 20336, 20353, 20354, 20355, 20356, 20369, 20372, 20373, 20374, 20375, 20376, 20377, 20378, 20379, 20380,
  20381, 20409, 20410, 20411, 20412, 20413, 20414, 20461, 20462, 20518, 20519, 20520, 20522, 20523, 20524, 20525,
  20526, 20527, 20559, 20560, 20561, 20562, 20563, 20572, 20593, 20594, 20754, 20755, 20761, 20762, 20763, 20764,
  20765, 20780, 20781, 20782, 20783, 20784, 20785, 20786, 20839, 20842, 20853, 20854, 20883, 20884, 20885, 20886,
  20887, 20909, 20910, 20933, 20934, 20935, 20936, 20937, 20938, 20939, 20940, 20941, 20942, 21007, 21008, 21009,
  21013, 21014, 21020, 21021, 21022, 21030, 21037, 21038, 21039, 21040, 21041, 21042, 21043, 21052, 21053, 21054,
  21055, 21057, 21070, 21072, 21073, 21074, 21076, 21077, 21078, 21079, 21080, 21110, 21119, 21143, 21144, 21172,
  21173, 21174, 21184, 21202, 21213, 21214, 21229, 21235, 21236, 21241, 21242, 21244, 21245, 21269, 21283, 21337,
  21338, 21339, 21341, 21343, 21344, 21368, 21369, 21370, 21416, 21417, 21436, 21439, 21442, 21445, 21446, 21477,
  21478, 21479, 21480,
}
local music_ids = {}
for i = 1, #blocked_ids do music_ids[blocked_ids[i]] = true end
-- Main-menu background loop: Play_DT_MENU_PGW_BACKGROUND_LP.  Its name has
-- no music-ish word, so the name classifier missed it; the stop
-- (13077) is deliberately left out so the engine can still release it.
music_ids[13076] = true
local event_music = setmetatable({}, { __mode = "k" })

local blocked = setmetatable({}, { __mode = "k" })
local seen = setmetatable({}, { __mode = "k" })
local blocked_count = 0
local sm_blocked_count = 0
local patch_count = 0
local fail_count = 0
local installed = false
local install_tries = 0
local sm_patched = false

local function log(msg)
  pcall(say, "MF: " .. tostring(msg))
end

-- Chapter scripts build sound events with the global C constructor
-- NewOS("", component, event_id).  Mark those objects so SetSoundEvent can
-- recognize music even if the COM object does not expose its ID back to Lua.
local newos_wrapped = false
local function wrap_newos()
  if newos_wrapped then return true end
  local ok, orig = pcall(function() return _G.NewOS end)
  if not ok or type(orig) ~= "function" then return false end
  _G.NewOS = function(...)
    local _, _, c = ...
    local evt = orig(...)
    local n = tonumber(c)
    if n ~= nil and music_ids[n] and evt ~= nil then
      event_music[evt] = true
    end
    return evt
  end
  newos_wrapped = true
  return true
end

local function event_name(evt)
  if evt == nil then return nil end
  local getters = {
    function() return evt:GetEventName() end,
    function() return evt.GetEventName(evt) end,
    function() return evt:GetName() end,
    function() return evt.GetName(evt) end,
  }
  for i = 1, #getters do
    local ok, name = pcall(getters[i])
    if ok and type(name) == "string" and name ~= "" then return name end
  end
  return nil
end

local function event_id(evt)
  if evt == nil then return nil end
  local getters = {
    function() return evt:GetID() end,
    function() return evt.GetID(evt) end,
    function() return evt:GetEventID() end,
    function() return evt.GetEventID(evt) end,
  }
  for i = 1, #getters do
    local ok, id = pcall(getters[i])
    if ok and id ~= nil then
      local n = tonumber(id)
      if n ~= nil then return n end
    end
  end
  return nil
end

local function is_music_start(name)
  if type(name) ~= "string" then return false end
  local n = string.lower(name)

  -- Never suppress a release/transition/volume event.
  if string.find(n, "^stop_") or string.find(n, "^pause_") or string.find(n, "^resume_") then
    return false
  end
  if string.find(n, "_pause_", 1, true) or string.find(n, "_resume", 1, true) then return false end
  if string.find(n, "_stop_", 1, true) or string.match(n, "_stop$") then return false end
  if string.find(n, "_none_", 1, true) or string.match(n, "_none$") then return false end
  if string.match(n, "_end$") or string.find(n, "_finished", 1, true) then return false end
  if string.find(n, "_mute", 1, true) then return false end
  if string.find(n, "_silence", 1, true) then return false end
  if string.find(n, "_fadeout", 1, true) or string.find(n, "_fade_out", 1, true) then return false end
  if string.match(n, "_off$") then return false end
  if string.find(n, "set_volume_music", 1, true) then return false end
  if string.find(n, "amb_3d_music", 1, true) then return false end
  if string.match(n, "^evt_sd_") then return false end

  -- Names that contain a music-ish word but are really SFX, voice control,
  -- ambience, or a scene-state name.  Keep these out: the target is music.
  if string.find(n, "foley", 1, true) then return false end
  if string.find(n, "chair", 1, true) then return false end
  if string.find(n, "door", 1, true) then return false end
  if string.find(n, "voice_volume", 1, true) then return false end
  if string.find(n, "contition", 1, true) then return false end
  if string.find(n, "hitpiano", 1, true) then return false end
  if string.find(n, "piano_set", 1, true) or string.find(n, "pianos", 1, true) then return false end
  if string.find(n, "except_music", 1, true) then return false end
  if string.find(n, "amb", 1, true) and not string.find(n, "music", 1, true) then
    return false
  end
  if (string.find(n, "helico", 1, true) or string.find(n, "bullet", 1, true))
      and not string.find(n, "music", 1, true) then
    return false
  end

  local terms = {
    "music", "song", "soundtrack", "score",
    "guitar", "firedrum", "march",
    "choir", "vocal", "melody", "theme", "orchestra", "synth",
    "piano", "cello", "violin", "drum", "bass",
  }
  for i = 1, #terms do
    if string.find(n, terms[i], 1, true) then return true end
  end
  return false
end

local set_wrappers = setmetatable({}, { __mode = "k" })
local post_wrappers = setmetatable({}, { __mode = "k" })
local set_wrapper_set = setmetatable({}, { __mode = "k" })
local post_wrapper_set = setmetatable({}, { __mode = "k" })

local function wrap_set(orig)
  if type(orig) ~= "function" then return orig end
  if set_wrapper_set[orig] then return orig end
  local cached = set_wrappers[orig]
  if cached then return cached end
  local w = function(self, evt)
    local id = event_id(evt)
    local name = event_name(evt)
    local music = event_music[evt] == true
    if not music and id ~= nil and music_ids[id] then
      music = true
    end
    if not music then
      music = is_music_start(name)
    end

    if music then
      blocked[self] = true
      blocked_count = blocked_count + 1
      if blocked_count <= 40 or blocked_count % 100 == 0 then
        log("blocked #" .. blocked_count .. " id=" .. tostring(id) ..
            " " .. tostring(name))
      end
    else
      blocked[self] = false
    end
    -- Let the controller hold a valid event; Post is what actually starts
    -- playback, and wrap_post suppresses that for music.
    return orig(self, evt)
  end
  set_wrappers[orig] = w
  set_wrapper_set[w] = true
  return w
end

local function wrap_post(orig)
  if type(orig) ~= "function" then return orig end
  if post_wrapper_set[orig] then return orig end
  local cached = post_wrappers[orig]
  if cached then return cached end
  local w = function(self, ...)
    if blocked[self] then return end
    return orig(self, ...)
  end
  post_wrappers[orig] = w
  post_wrapper_set[w] = true
  return w
end

-- QDT.COM_SOUND_MANAGER is the second audio path.  Menu/global scripts call
-- PostEvent_OnSoundComponent directly instead of going through a sound
-- controller, so the SetSoundEvent/Post hook above never sees that music.
-- Wrap PostEvent_* and drop only calls that carry a known music event; every
-- other event (SFX, dialogue, ambience, UI) still reaches the engine.
local SM_METHODS = {
  "PostEvent_OnSoundComponent",
  "PostEvent_OnAddress",
  "PostEvent_OnGameObject",
  "PostEvent_OnComponent",
  "PostEvent_OnScriptEntity",
  "PostEvent",
}
local SM_METHOD_SET = {}
for i = 1, #SM_METHODS do SM_METHOD_SET[SM_METHODS[i]] = true end

local sm_wrappers = setmetatable({}, { __mode = "k" })
local sm_wrapper_set = setmetatable({}, { __mode = "k" })

local function sm_music_id(evt)
  if evt == nil then return nil end
  if type(evt) == "number" then
    if music_ids[evt] then return evt end
    return nil
  end
  if event_music[evt] == true then
    return event_id(evt) or -1
  end
  local id = event_id(evt)
  if id ~= nil and music_ids[id] then
    -- Require a real sound-event object, not an unrelated COM object whose
    -- numeric ID happens to collide with a music event.
    if event_name(evt) ~= nil then return id end
  end
  return nil
end

local function any_music_arg(...)
  local n = select("#", ...)
  for i = 1, n do
    local id = sm_music_id(select(i, ...))
    if id ~= nil then return id end
  end
  return nil
end

local function wrap_sm_method(method, orig)
  if type(orig) ~= "function" then return orig end
  if sm_wrapper_set[orig] then return orig end
  local cached = sm_wrappers[orig]
  if cached then return cached end
  local w = function(self, ...)
    local id = any_music_arg(...)
    if id ~= nil then
      sm_blocked_count = sm_blocked_count + 1
      if sm_blocked_count <= 40 or sm_blocked_count % 100 == 0 then
        log("blocked SM " .. tostring(method) .. " id=" .. tostring(id))
      end
      return
    end
    return orig(self, ...)
  end
  sm_wrappers[orig] = w
  sm_wrapper_set[w] = true
  return w
end

local function patch_sm_table(holder)
  if type(holder) ~= "table" then return false end
  local changed = false
  for i = 1, #SM_METHODS do
    local name = SM_METHODS[i]
    if type(holder[name]) == "function" then
      local ok = pcall(function() holder[name] = wrap_sm_method(name, holder[name]) end)
      changed = changed or ok
    end
  end
  if changed then
    pcall(function() holder._dbh_mf_sm_patched = true end)
  end
  return changed
end

local function patch_sm_metatable(mt)
  if type(mt) ~= "table" then return false end
  if mt._dbh_mf_sm_patched then return true end
  local idx = mt.__index
  local changed = false
  if type(idx) == "table" then
    changed = patch_sm_table(idx) or changed
    changed = patch_sm_table(mt) or changed
  elseif type(idx) == "function" then
    local old = idx
    local ok = pcall(function()
      mt.__index = function(t, k)
        local v = old(t, k)
        if SM_METHOD_SET[k] and type(v) == "function" then
          return wrap_sm_method(k, v)
        end
        return v
      end
    end)
    changed = ok
  else
    changed = patch_sm_table(mt) or changed
  end
  if changed then
    pcall(function() mt._dbh_mf_sm_patched = true end)
    log("patched COM_SOUND_MANAGER metatable idx=" .. type(idx))
  end
  return changed
end

local function patch_sound_manager()
  if sm_patched then return true end
  local ok, sm = pcall(function() return QDT and QDT.COM_SOUND_MANAGER end)
  if not ok or sm == nil then return false end
  local t = type(sm)
  if t ~= "table" and t ~= "userdata" then return false end

  local marker_ok, marker = pcall(function() return sm._dbh_mf_sm_patched end)
  if marker_ok and marker == true then
    sm_patched = true
    return true
  end

  -- Direct table methods first.  For userdata this normally fails and we
  -- fall through to the metatable.
  local changed = patch_sm_table(sm)
  marker_ok, marker = pcall(function() return sm._dbh_mf_sm_patched end)
  if changed and marker_ok and marker == true then
    sm_patched = true
    log("patched COM_SOUND_MANAGER object (" .. t .. ")")
    return true
  end

  local mt = nil
  if type(debug) == "table" and type(debug.getmetatable) == "function" then
    local mt_ok
    mt_ok, mt = pcall(debug.getmetatable, sm)
  end
  if mt == nil then
    local mt_ok
    mt_ok, mt = pcall(getmetatable, sm)
  end
  if type(mt) == "table" and patch_sm_metatable(mt) then
    sm_patched = true
  end
  return sm_patched
end

local function patch_table_methods(t)
  if type(t) ~= "table" then return false end
  local changed = false
  if type(t.SetSoundEvent) == "function" then
    local ok = pcall(function() t.SetSoundEvent = wrap_set(t.SetSoundEvent) end)
    changed = ok or changed
  end
  if type(t.Post) == "function" then
    local ok = pcall(function() t.Post = wrap_post(t.Post) end)
    changed = ok or changed
  end
  return changed
end

local function patch_metatable(mt, label)
  if type(mt) ~= "table" then return false end
  if mt._dbh_mf_patched then return true end

  local changed = false
  local idx = mt.__index
  if type(idx) == "table" then
    changed = patch_table_methods(idx) or changed
    -- Some COM metatables keep Post directly on the metatable while
    -- SetSoundEvent lives in the __index table; cover both layouts.
    changed = patch_table_methods(mt) or changed
  elseif type(idx) == "function" then
    local old = idx
    -- The lookup function may return a bound closure per controller, so
    -- resolve the original method per lookup instead of caching the first
    -- controller's function.
    local ok_set = pcall(function()
      mt.__index = function(t, k)
        if k == "SetSoundEvent" then
          local orig = old(t, k)
          if type(orig) == "function" then return wrap_set(orig) end
          return orig
        elseif k == "Post" then
          local orig = old(t, k)
          if type(orig) == "function" then return wrap_post(orig) end
          return orig
        end
        return old(t, k)
      end
    end)
    changed = ok_set
  else
    changed = patch_table_methods(mt) or changed
  end

  if changed then
    pcall(function() mt._dbh_mf_patched = true end)
    if label then log("patched " .. label .. " idx=" .. type(idx)) end
  end
  return changed
end

local function patch_controller(c)
  if c == nil then return false end
  if seen[c] then return true end
  seen[c] = true

  -- Preferred: per-object wrappers.  If c is a table this shadows the
  -- metatable methods; if c is userdata the pcall fails and we fall back.
  local ok = pcall(function()
    local s = c.SetSoundEvent
    local p = c.Post
    if type(s) ~= "function" or type(p) ~= "function" then
      error("controller methods missing")
    end
    c.SetSoundEvent = wrap_set(s)
    c.Post = wrap_post(p)
    c._dbh_mf_patched = true
  end)
  if ok then
    local marker_ok, marker = pcall(function() return c._dbh_mf_patched end)
    if marker_ok and marker == true then
      patch_count = patch_count + 1
      if patch_count <= 10 then log("patched controller object #" .. patch_count) end
      return true
    end
  end

  -- Fallback: patch the shared controller metatable.
  local mt = nil
  if type(debug) == "table" and type(debug.getmetatable) == "function" then
    local mt_ok
    mt_ok, mt = pcall(debug.getmetatable, c)
  end
  if mt == nil then
    local mt_ok
    mt_ok, mt = pcall(getmetatable, c)
  end
  if type(mt) ~= "table" then
    seen[c] = nil
    fail_count = fail_count + 1
    if fail_count <= 10 then log("controller has no table metatable") end
    return false
  end

  if patch_metatable(mt, "controller metatable") then
    patch_count = patch_count + 1
    return true
  end

  seen[c] = nil
  fail_count = fail_count + 1
  if fail_count <= 10 then log("controller methods not found") end
  return false
end

local function patch_instance(inst)
  if type(inst) ~= "table" then return inst end
  if inst._dbh_mf_instance then return inst end
  local orig = inst._get_or_create_controller_com_instance
  if type(orig) ~= "function" then return inst end
  inst._get_or_create_controller_com_instance = function(self, name)
    local c = orig(self, name)
    pcall(patch_controller, c)
    return c
  end
  inst._dbh_mf_instance = true
  return inst
end

local function patch_global_controller_mt()
  local ok, mt = pcall(function() return controllerMT end)
  if not ok or type(mt) ~= "table" then
    log("global controllerMT unavailable")
    return false
  end
  return patch_metatable(mt, "global controllerMT")
end

local function install()
  if installed then return true end
  install_tries = install_tries + 1
  wrap_newos()
  local sm_ok = patch_sound_manager()
  local Luna = QDR and QDR.Luna
  if type(Luna) ~= "table" then
    if install_tries <= 5 then log("QDR.Luna not ready (try " .. install_tries .. ")") end
    return false
  end

  local create = Luna._create_template_instance
  local get = Luna._get_template_instance
  if type(create) ~= "function" then
    if install_tries <= 5 then log("_create_template_instance missing") end
    return false
  end

  -- If the global controller metatable is already available, patch it
  -- before any new controller is created.  This is the broadest hook; the
  -- per-instance path below remains as a fallback.
  local global_mt_ok = patch_global_controller_mt()

  Luna._create_template_instance = function(uuid, context, game_object)
    local inst = create(uuid, context, game_object)
    return patch_instance(inst)
  end

  if type(get) == "function" then
    Luna._get_template_instance = function(uuid, context)
      local inst = get(uuid, context)
      return patch_instance(inst)
    end
  end

  -- Patch instances (and their already-created controllers) that existed
  -- before this mod was loaded.
  local existing = 0
  for _, tpl in pairs(QDR) do
    if type(tpl) == "table" and type(tpl.instances) == "table" then
      for _, inst in pairs(tpl.instances) do
        patch_instance(inst)
        existing = existing + 1
        if type(inst) == "table" and type(inst.controllers) == "table" then
          for _, ct in pairs(inst.controllers) do
            if type(ct) == "table" and ct._Instance ~= nil then
              pcall(patch_controller, ct._Instance)
            end
          end
        end
      end
    end
  end

  installed = true

  -- Also try the field spelling, in case the metatable is exposed there.
  local qdt_ok, cmt = pcall(function() return QDT and QDT.controllerMT end)
  if qdt_ok and type(cmt) == "table" then
    patch_metatable(cmt, "QDT.controllerMT")
  end

  log("installed " .. VERSION .. "; existing instances=" .. existing ..
      "; globalMT=" .. tostring(global_mt_ok) .. "; sm=" .. tostring(sm_ok))
  return true
end

-- Install immediately when possible; retry while the Luna table is not ready.
-- Chapter scripts load after this point.  Every entry point is pcall-guarded
-- so a hook failure logs instead of taking down the session.
local ok_init, init_err = pcall(install)
if not ok_init then log("install error: " .. tostring(init_err)) end
DBH.OnFrame(function(frame)
  if not installed then
    local ok_retry, err = pcall(install)
    if not ok_retry and install_tries <= 5 then
      log("install retry error: " .. tostring(err))
    end
    return
  end
  if not sm_patched then
    pcall(patch_sound_manager)
  end
  if type(frame) == "number" and frame > 0 and frame % 1800 == 0 then
    log("status frame=" .. frame .. " blocked=" .. blocked_count ..
        " sm_blocked=" .. sm_blocked_count ..
        " controllers=" .. patch_count .. " fails=" .. fail_count ..
        " sm=" .. tostring(sm_patched))
  end
end)
