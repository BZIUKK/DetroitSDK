-- mods/freecam.lua - detached developer free camera for Detroit: Become Human.
--
-- F5 detaches the camera from the gameplay camera and leaves it where it was.
-- The player keeps full control of the character, so keyboard flying plus
-- gamepad walking works with no input hook.
--
-- How it works (re-validated on every enable, never assumed):
--   * the retail build ships the developer free camera, but a constant-zero dev
--     flag makes the camera update restore the gameplay camera every frame.
--     Patching that one byte is what lets the free camera hold.
--   * the 4204 CAMERA_DIRECTOR owns a "FreeCam" node at +0x1F0. Enabling it
--     (+0x304), giving it full weight (+0x300) and telling it to keep its own
--     state (+0x321) makes the 0x70-byte camera state at +0x198 authoritative.
--     The 16 matrix floats and an optional FOV override (+0x40) are handled
--     here; clip planes, the depth-of-field descriptor pointer (+0x58) and the
--     remaining refcounted modifier pointer (+0x60) stay as the engine
--     captured them.
--   * the state is a row-vector affine matrix: rows 0..2 are the camera axes and
--     row 3 (floats 13,14,15) is the camera position. FUN_1409c41d0 clears the
--     fourth *column* (floats 4,8,12) every frame, so translation has to live in
--     row 3, added to the captured position.
--   * controller at node+0x80 must stay intact: its vtable+0x220 call is the
--     renderer submit bridge.
--
-- Binds live in mods/freecam.cfg (created on first run). F10 re-reads it.
-- Z/X adjust the freecam FOV while active and save it to fov in the cfg, so
-- the next F5 enable restores it.
--
-- mode = 'world'  (default): yaw/pitch rotation plus world-space movement
-- mode = 'simple' (debug): captured basis, position only

local TAG = 'FREECAM'
local CFG_NAME = 'freecam.cfg'

local log, flush = DBH.Log, DBH.LogFlush
local M = DBH.Mem
local I = DBH.Input

local RVA_DIR_VT = 0x1E55D60
local RVA_DEV_FLAG = 0x2A192B0
local CAL_MS = 1200 -- ms each self-test step is held
local LOG_MS = 2000 -- ms between periodic state lines
local SCAN_WINDOW = 0x800000 -- 8 MB fallback search around the wrapper
-- FOV float inside the 0x70-byte camera state at node+0x198 (offset 0x40).
local FOV_OFFSET = 0x1D8
local FOV_MIN, FOV_MAX = 10.0, 150.0
local PITCH_LIMIT = math.rad(85)

local DEV_FLAG = (M.At and M.At(RVA_DEV_FLAG)) or M.Add(M.Base(), RVA_DEV_FLAG)

local DEFAULTS = {
  toggle = 'F5',
  reload = 'F10',
  forward = 'NUMPAD8',
  back = 'NUMPAD2',
  left = 'NUMPAD4',
  right = 'NUMPAD6',
  up = 'NUMPAD9',
  down = 'NUMPAD3',
  yaw_left = 'Q',
  yaw_right = 'E',
  pitch_up = 'R',
  pitch_down = 'F',
  fast_key = 'LSHIFT',
  speed = 10.0,
  fast_speed = 30.0,
  turn_speed = 90.0,
  calibrate = false,
  mode = 'world',
  freeze = 'F4',
  fov = 0.0,
  fov_step = 5.0,
  fov_down = 'Z',
  fov_up = 'X',
}

local HEADER = [[
# freecam.cfg - Detroit: Become Human detached free camera
#
# Edit any value, then press F10 in game to reload.
#
# Key names: F1..F12, NUMPAD0..NUMPAD9, PAGEUP, PAGEDOWN, HOME, END, INSERT,
# DELETE, UP, DOWN, LEFT, RIGHT, SPACE, TAB, SHIFT, LSHIFT, CTRL, ALT,
# MOUSE1..MOUSE5, one letter A..Z, or a raw virtual-key number.
#
# speed       units per second of flight
# fast_speed  units per second with fast_key held
# turn_speed  degrees per second on the yaw/pitch keys
# calibrate   yes or no: short labelled self-test on enable
# mode        world (yaw/pitch + world movement) or simple (fixed basis, position only)
# fov         freecam FOV in degrees; 0 keeps the engine's captured FOV
#             (fov_down / fov_up adjust it in game and save the new value here)
# fov_step    degrees per fov_down / fov_up press
#
# NumLock ON + Shift makes Windows report the numpad as navigation keys.
# Fly with NumLock off, or use the arrow/Home/PageUp/PageDown keys instead.
]]

local cfg = {}
local turn_rad = 0
local BOUND = {}
-- Twin/owner resolution is fixed for a given config: cache it so held() does
-- not run string.upper() and I.Twin() ten times a frame. Cleared on reload.
local held_cache = {}
local KEY_FIELDS = {
  'toggle', 'reload', 'freeze', 'forward', 'back', 'left', 'right', 'up',
  'down', 'yaw_left', 'yaw_right', 'pitch_up', 'pitch_down', 'fast_key',
  'fov_down', 'fov_up',
}

local function finite_number(v)
  return type(v) == 'number' and v == v and v ~= math.huge and v ~= -math.huge
end

local function sanitize_cfg()
  local function fix_number(field, min, exclusive)
    local v = cfg[field]
    local ok = finite_number(v) and
      ((exclusive and v > min) or ((not exclusive) and v >= min))
    if not ok then
      log(string.format('%s cfg %s invalid (%s), using %s', TAG, field,
        tostring(v), tostring(DEFAULTS[field])))
      cfg[field] = DEFAULTS[field]
    end
  end
  fix_number('speed', 0, true)
  fix_number('fast_speed', 0, true)
  fix_number('turn_speed', 0, false)
  fix_number('fov_step', 0, true)
  if not finite_number(cfg.fov) or cfg.fov < 0 then
    log(string.format('%s cfg fov invalid (%s), using %s', TAG,
      tostring(cfg.fov), tostring(DEFAULTS.fov)))
    cfg.fov = DEFAULTS.fov
  elseif cfg.fov > 0 then
    if cfg.fov < FOV_MIN then
      log(string.format('%s cfg fov %.1f clamped to %.1f', TAG, cfg.fov, FOV_MIN))
      cfg.fov = FOV_MIN
    elseif cfg.fov > FOV_MAX then
      log(string.format('%s cfg fov %.1f clamped to %.1f', TAG, cfg.fov, FOV_MAX))
      cfg.fov = FOV_MAX
    end
  end
  if cfg.mode ~= 'world' and cfg.mode ~= 'simple' then
    log(string.format('%s cfg mode invalid (%s), using %s', TAG,
      tostring(cfg.mode), DEFAULTS.mode))
    cfg.mode = DEFAULTS.mode
  end
  if type(cfg.calibrate) ~= 'boolean' then
    log(TAG .. ' cfg calibrate invalid, using ' .. tostring(DEFAULTS.calibrate))
    cfg.calibrate = DEFAULTS.calibrate
  end
  local seen = {}
  for _, field in ipairs(KEY_FIELDS) do
    local v = cfg[field]
    if type(v) ~= 'string' then
      log(string.format('%s cfg %s is not a key, using %s', TAG, field,
        tostring(DEFAULTS[field])))
      v = DEFAULTS[field]
      cfg[field] = v
    end
    if v ~= '' then
      local k = v:upper()
      if seen[k] then
        log(string.format('%s cfg %s duplicates %s (%s); unbinding %s', TAG,
          field, seen[k], v, field))
        cfg[field] = ''
      else
        seen[k] = field
      end
    end
  end
end

local function rebuild_bound()
  BOUND = {}
  held_cache = {}
  for _, field in ipairs(KEY_FIELDS) do
    local v = cfg[field]
    if type(v) == 'string' and v ~= '' then BOUND[v:upper()] = field end
  end
end

local function load_cfg()
  local existed, used, seen
  cfg, existed, used, seen = DBH.Config.Load(CFG_NAME, DEFAULTS, HEADER)
  sanitize_cfg()
  turn_rad = math.rad(cfg.turn_speed)
  rebuild_bound()
  log(string.format('%s cfg %s (%s of %s keys)', TAG,
    existed and 'loaded' or 'created', tostring(used or 0), tostring(seen or 0)))
end

local function save_cfg()
  local save = DBH.Config and DBH.Config.Save
  if not save then return false end
  local ok, res = pcall(save, CFG_NAME, cfg, HEADER)
  if not ok or not res then
    log(string.format('%s cfg save failed (%s)', TAG, tostring(res)))
    return false
  end
  return true
end

-- A bind also accepts its Windows numpad/navigation twin, unless that twin is
-- bound to a different action: one physical key must never fire two of them.
local function held(name)
  if type(name) ~= 'string' then return false end
  if I.IsKeyDown(name) then return true end
  local c = held_cache[name]
  if c == nil then
    local alt = I.Twin(name)
    local mine = name:upper()
    -- A bind also accepts its Windows twin unless that twin is bound to a
    -- different action: one physical key must never fire two of them.
    local usable = alt ~= nil and (BOUND[alt] == nil or BOUND[alt] == BOUND[mine])
    c = { alt = alt, usable = usable }
    held_cache[name] = c
  end
  if not c.usable then return false end
  return I.IsKeyDown(c.alt)
end

-- ---------------------------------------------------------------- discovery

local function u32(p, off)
  return M.ReadU32(M.Add(p, off))
end

local function valid_director(cand)
  if not cand or not M.Valid(cand, 0x320) then return nil end
  local node = M.ReadU64At(cand, 0x1F0)
  if not node or not M.Valid(node, 0x328) then return nil end
  local inside = M.Diff(node, cand)
  if inside and inside > 0 and inside < 0x1620 then return nil end
  local parent = M.ReadU64At(node, 0x70)
  local prod = M.ReadU64At(cand, 0x1E8)
  if not parent or not prod or M.Diff(parent, prod) ~= 0 then return nil end
  local b1 = u32(cand, 0x1B0)
  if b1 ~= 1 and b1 ~= 0 then return nil end
  return node
end

local function scan_level(root, depth)
  if depth <= 0 then return nil end
  for off = 0, 0x100, 8 do
    local p = M.ReadU64At(root, off)
    if p then
      local node = valid_director(p)
      if node then return p, node end
      if depth > 1 then
        local d, n = scan_level(p, depth - 1)
        if d then return d, n end
      end
    end
  end
  return nil
end

local fc_dir = nil

local function resolve_view()
  local svc = QDScript.GC_VARIABLE_CONTAINER['']
  local root = QDScript.GO_4d4a19cbbd3d106e['']
  local ok, view = pcall(CppCall, svc, 'GetVariableComInstance',
    '3980c151-6b07-4f42-b70e-70c1e167a021', root)
  if not ok or not view then return nil end
  local okd, dir = pcall(function() return view:GetCameraDirector(1) end)
  if not okd or not dir then return nil end
  return view, dir
end

local function discover()
  local cached = fc_dir
  if cached then
    local node = valid_director(cached)
    if node then return cached, node, 'cached' end
    fc_dir = nil
  end

  local view, dir = resolve_view()
  if not view then return nil end
  local w = M.Ptr(dir)
  if not w then return nil end
  local payload = M.ReadU64At(w, 0x30)
  if payload then
    local node = valid_director(payload)
    if node then
      fc_dir = payload
      return payload, node, 'payload'
    end
    local d, n = scan_level(payload, 2)
    if d then
      fc_dir = d
      return d, n, 'payload+'
    end
    -- Last resort: a bounded search for the director vtable in the heap region
    -- around the wrapper, so a layout change costs one bounded pass instead of
    -- the whole address space.
    if M.ScanQword and M.At then
      local vt = M.At(RVA_DIR_VT)
      local hit = vt and M.ScanQword(M.Add(payload, -SCAN_WINDOW / 2), SCAN_WINDOW, vt)
      if hit then
        node = valid_director(hit)
        if node then
          fc_dir = hit
          return hit, node, 'scan'
        end
      end
    end
  end
  log(TAG .. ' director not found')
  return nil
end

-- ---------------------------------------------------------------- state math

local active = false
local node
local R0 = {} -- captured 16 floats from node+0x198
local yaw, pitch = 0, 0
local t = { 0, 0, 0 }
local calib_next, calib_phase = 0, 99
local frozen = false
local next_validate = 0
-- Director/dev fields captured on enable, so disable restores what was there
-- instead of assuming the engine's defaults.
local orig_300, orig_304, orig_321, orig_dev
-- FOV override (degrees), captured on enable and restored on disable.
local orig_fov, fov_deg
-- Cached addrs for the per-frame reads/writes; cleared on disable.
local STATE_ADDR, FOV_ADDR
local rows_dirty = true
local log_ms = 0

-- Persistent scratch: no table is allocated per frame.
local ROW = { { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 } }
local OUT = { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }
-- Built once so the status line can use a numeric movement bitmask.
local MOVE_LABEL = {}
for mask = 0, 63 do
  local s = ''
  if mask % 2 >= 1 then s = s .. 'F' end
  if mask % 4 >= 2 then s = s .. 'B' end
  if mask % 8 >= 4 then s = s .. 'R' end
  if mask % 16 >= 8 then s = s .. 'L' end
  if mask % 32 >= 16 then s = s .. 'U' end
  if mask % 64 >= 32 then s = s .. 'D' end
  MOVE_LABEL[mask] = s ~= '' and s or '-'
end

local function now_ms()
  local f = DBH.Perf and DBH.Perf.GetTimeMs
  if f then
    local v = f()
    if type(v) == 'number' then return v end
  end
  return (DBH.GetFrame() or 0) * (1000 / 60)
end

-- Frame length measured by the bridge (DBH.Perf), fallback 1/60, clamped so a
-- loading hitch cannot teleport the camera.
local function frame_dt()
  if frozen then return 1 / 60 end
  local ms = DBH.Perf and DBH.Perf.GetFrameTimeMs and DBH.Perf.GetFrameTimeMs()
  if type(ms) ~= 'number' or ms <= 0 then return 1 / 60 end
  if ms < 1 then ms = 1 elseif ms > 250 then ms = 250 end
  return ms / 1000
end

-- ROW = Rx(pitch) * R0 * Ry(yaw): yaw around world Y first, then pitch
-- around the camera's right axis. Keeping pitch on the left means R/F stay
-- look up/down regardless of the heading captured on enable.
local function update_rows()
  local cy, sy = math.cos(yaw), math.sin(yaw)
  local cp, sp = math.cos(pitch), math.sin(pitch)
  -- B = R0 * Ry(yaw)
  for i = 0, 2 do
    local o = i * 4 + 1
    local x, y, z = R0[o], R0[o + 1], R0[o + 2]
    local row = ROW[i + 1]
    row[1] = x * cy - z * sy
    row[2] = y
    row[3] = x * sy + z * cy
  end
  -- ROW = Rx(pitch) * B; row 0 is the right axis and stays fixed.
  local up, back = ROW[2], ROW[3]
  local u1, u2, u3 = up[1], up[2], up[3]
  local b1, b2, b3 = back[1], back[2], back[3]
  up[1] = cp * u1 - sp * b1
  up[2] = cp * u2 - sp * b2
  up[3] = cp * u3 - sp * b3
  back[1] = sp * u1 + cp * b1
  back[2] = sp * u2 + cp * b2
  back[3] = sp * u3 + cp * b3
end

local function apply_dir(row, step)
  t[1] = t[1] + row[1] * step
  t[2] = t[2] + row[2] * step
  t[3] = t[3] + row[3] * step
end

-- Write ROW (axes) plus the captured position shifted by t (row 3).
local function write_state()
  for i = 0, 2 do
    local o = i * 4 + 1
    local row = ROW[i + 1]
    OUT[o], OUT[o + 1], OUT[o + 2], OUT[o + 3] = row[1], row[2], row[3], 0
  end
  OUT[13] = R0[13] + t[1]
  OUT[14] = R0[14] + t[2]
  OUT[15] = R0[15] + t[3]
  OUT[16] = R0[16]
  local ok = M.WriteMat4(STATE_ADDR, OUT)
  if ok and fov_deg ~= nil and orig_fov ~= nil then
    ok = M.WriteF32(FOV_ADDR, math.rad(fov_deg))
  end
  return ok
end

-- Position (row 3) and the fourth column, for verification. ReadF32s returns
-- its floats as multiple values, so bind them directly instead of building a
-- throwaway table every frame.
local function read_translation()
  local f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12, f13, f14, f15, f16 =
    M.ReadF32s(STATE_ADDR, 16)
  if f1 == nil then return nil end
  return f13, f14, f15, f4, f8, f12
end

local function clamp_fov(v)
  if v < FOV_MIN then return FOV_MIN end
  if v > FOV_MAX then return FOV_MAX end
  return v
end

local function restore_fov(reason)
  if orig_fov == nil or fov_deg == nil or not FOV_ADDR then return true end
  local ok = M.WriteF32(FOV_ADDR, orig_fov)
  if ok then
    fov_deg = nil
    log(string.format('%s fov restored %.1f (%s)', TAG, math.deg(orig_fov),
      tostring(reason)))
  else
    log(string.format('%s fov restore failed (%s)', TAG, tostring(reason)))
  end
  if flush then flush() end
  return ok
end

local function adjust_fov(delta)
  if orig_fov == nil then return end
  local cur = fov_deg
  if cur == nil then cur = clamp_fov(math.deg(orig_fov)) end
  local next_fov = clamp_fov(cur + delta * cfg.fov_step)
  if next_fov == fov_deg then return end
  fov_deg = next_fov
  cfg.fov = next_fov
  save_cfg()
  log(string.format('%s fov=%.1f', TAG, fov_deg))
  if flush then flush() end
end

local function handle_effect_keys()
  if cfg.fov_down ~= '' and I.WasPressed(cfg.fov_down) then
    adjust_fov(-1)
  end
  if cfg.fov_up ~= '' and I.WasPressed(cfg.fov_up) then
    adjust_fov(1)
  end
end

-- ---------------------------------------------------------------- enable/off

-- F4 freeze and teardown share this path so hot reload/removal or a scene
-- boundary never strands the game paused.
local function set_frozen(want, reason)
  if frozen == want then return true end
  local ok, res = pcall(function()
    local GO_PAUSE = QDScript and QDScript.GO_b31ecf7d661f93b0 and QDScript.GO_b31ecf7d661f93b0['']
    if not GO_PAUSE then return nil end
    local ci = CppCall(GO_PAUSE, 'GetCI')
    if not ci then return nil end
    if want then
      ci:PauseGame()
      local tel = (QDScript and QDScript.GS_TELEMETRY and QDScript.GS_TELEMETRY['']) or nil
      if tel then CppCall(tel, 'PauseStart') end
      return 'pause'
    else
      ci:ResumeGame()
      local tel = (QDScript and QDScript.GS_TELEMETRY and QDScript.GS_TELEMETRY['']) or nil
      if tel then CppCall(tel, 'PauseEnd') end
      return 'resume'
    end
  end)
  local success = ok and res ~= nil
  if success then frozen = want end
  log(string.format('%s freeze=%s ok=%s res=%s%s', TAG, tostring(frozen),
    tostring(success), tostring(res),
    reason and (' (' .. tostring(reason) .. ')') or ''))
  if flush then flush() end
  return success
end

local function disable(reason, keep_frozen)
  if not active and not frozen then return end
  local target = node
  local restored = true
  if active then
    active = false
    if node then
      if orig_304 ~= nil then
        restored = M.WriteU8(M.Add(node, 0x304), orig_304) and restored
      end
      if orig_300 ~= nil then
        restored = M.WriteF32(M.Add(node, 0x300), orig_300) and restored
      end
      if orig_321 ~= nil then
        restored = M.WriteU8(M.Add(node, 0x321), orig_321) and restored
      end
      if orig_fov ~= nil and fov_deg ~= nil then
        restored = restore_fov(reason) and restored
      end
    end
    if orig_dev ~= nil then
      restored = M.WriteU8(DEV_FLAG, orig_dev) and restored
    end
    orig_300, orig_304, orig_321, orig_dev = nil, nil, nil, nil
    orig_fov, fov_deg = nil, nil
    STATE_ADDR, FOV_ADDR = nil, nil
    rows_dirty = true
    log_ms = 0
    calib_phase, calib_next = 99, 0
    next_validate = 0
    node = nil
    log(string.format('%s off (%s) node=%s restore=%s', TAG,
      tostring(reason), tostring(target), tostring(restored)))
  end
  if frozen and not keep_frozen then set_frozen(false, reason) end
  if flush then flush() end
end

local function enable()
  local d, n, how = discover()
  if not d then
    log(TAG .. ' enable refused: director not found')
    return
  end
  -- ReadF32s returns its floats as multiple values; collect them in one table.
  local s = { M.ReadF32s(M.Add(n, 0x198), 16) }
  if s[1] == nil then
    log(TAG .. ' enable refused: state unreadable')
    return
  end
  -- Remember what enable is about to overwrite; disable/unload restore it.
  local o300 = M.ReadF32(M.Add(n, 0x300))
  local o304 = M.ReadU8(M.Add(n, 0x304))
  local o321 = M.ReadU8(M.Add(n, 0x321))
  local odev = M.ReadU8(DEV_FLAG)
  if o300 == nil or o304 == nil or o321 == nil or odev == nil then
    log(TAG .. ' enable refused: owner fields unreadable')
    return
  end
  local ofov = M.ReadF32(M.Add(n, FOV_OFFSET))
  if not finite_number(ofov) then ofov = nil end
  node = n
  STATE_ADDR = M.Add(node, 0x198)
  FOV_ADDR = M.Add(node, FOV_OFFSET)
  orig_300, orig_304, orig_321, orig_dev = o300, o304, o321, odev
  orig_fov = ofov
  if orig_fov ~= nil and cfg.fov > 0 then
    fov_deg = clamp_fov(cfg.fov)
  else
    fov_deg = nil
  end
  for i = 1, 16 do R0[i] = s[i] end
  yaw, pitch = 0, 0
  t[1], t[2], t[3] = 0, 0, 0
  rows_dirty = true
  log_ms = 0
  calib_phase, calib_next = 99, 0
  log(string.format('%s capture r0=(%.3f,%.3f,%.3f) r1=(%.3f,%.3f,%.3f) r2=(%.3f,%.3f,%.3f) p=(%.3f,%.3f,%.3f,%.3f)',
    TAG, R0[1], R0[2], R0[3], R0[5], R0[6], R0[7], R0[9], R0[10], R0[11],
    R0[13], R0[14], R0[15], R0[16]))

  active = true
  local ok = M.WriteU8(DEV_FLAG, 1)
  ok = M.WriteF32(M.Add(node, 0x300), 1.0) and ok
  ok = M.WriteU8(M.Add(node, 0x321), 1) and ok
  ok = M.WriteU8(M.Add(node, 0x304), 1) and ok
  if not ok then
    log(TAG .. ' enable failed: write refused')
    disable('enable write failed')
    return
  end
  next_validate = (DBH.GetFrame() or 0) + 60

  local numlock = I.NumLock and I.NumLock() or false
  log(string.format('%s on (%s) mode=%s speed=%.1f turn=%.0f dt=%.1fms numlock=%s',
    TAG, how, cfg.mode, cfg.speed, cfg.turn_speed, frame_dt() * 1000,
    numlock and 'on' or 'off'))
  if numlock then
    log(TAG .. ' hint: NumLock is on, so Shift turns the numpad into arrow keys')
  end
  if orig_fov == nil then
    log(TAG .. ' FOV field unreadable; FOV control off')
  elseif fov_deg ~= nil then
    log(string.format('%s fov target=%.1f (engine %.1f)', TAG, fov_deg,
      math.deg(orig_fov)))
  end
  if flush then flush() end

  if cfg.calibrate then
    calib_phase = 0
    calib_next = now_ms() + CAL_MS
  end
end

-- ------------------------------------------------------------------- update

local function calibrate(now)
  if calib_phase > 4 then
    t[1], t[2], t[3] = 0, 0, 0
    yaw, pitch = 0, 0
    calib_phase = 99
    return
  end
  local amp = 10.0
  if calib_phase == 0 then
    log(TAG .. ' CAL t.x=+' .. amp)
    t[1], t[2], t[3] = amp, 0, 0
  end
  if calib_phase == 1 then
    log(TAG .. ' CAL t.y=+' .. amp)
    t[1], t[2], t[3] = 0, amp, 0
  end
  if calib_phase == 2 then
    log(TAG .. ' CAL t.z=+' .. amp)
    t[1], t[2], t[3] = 0, 0, amp
  end
  if calib_phase == 3 then
    log(TAG .. ' CAL yaw=+30')
    t[1], t[2], t[3] = 0, 0, 0
    yaw = math.rad(30)
  end
  if calib_phase == 4 then
    log(TAG .. ' CAL reset')
    t[1], t[2], t[3] = 0, 0, 0
    yaw, pitch = 0, 0
  end
  calib_phase = calib_phase + 1
  calib_next = now + CAL_MS
  if flush then flush() end
end

local function fmt2(x) return x and string.format('%.2f', x) or 'nil' end

local function update()
  local frame = DBH.GetFrame() or 0
  if frame >= next_validate then
    next_validate = frame + 30
    local current = fc_dir and valid_director(fc_dir)
    if current ~= node then
      disable('stale node')
      fc_dir = nil
      return
    end
  end

  local dt = frame_dt()

  if calib_phase <= 4 then
    local now = now_ms()
    if now >= calib_next then calibrate(now) end
    update_rows()
    rows_dirty = false
    if not write_state() then disable('write failed') end
    return
  end

  if cfg.mode ~= 'simple' then
    local turn = turn_rad * dt
    local rotated = false
    if held(cfg.yaw_left) then yaw = yaw - turn rotated = true end
    if held(cfg.yaw_right) then yaw = yaw + turn rotated = true end
    if held(cfg.pitch_up) then pitch = pitch - turn rotated = true end
    if held(cfg.pitch_down) then pitch = pitch + turn rotated = true end
    if pitch > PITCH_LIMIT then pitch = PITCH_LIMIT
    elseif pitch < -PITCH_LIMIT then pitch = -PITCH_LIMIT end
    if rotated then rows_dirty = true end
  end

  if rows_dirty then
    update_rows()
    rows_dirty = false
  end

  local speed = cfg.speed
  if held(cfg.fast_key) then speed = cfg.fast_speed end
  local step = speed * dt
  local moving = 0
  -- Row 2 points away from the view direction in this row-vector convention,
  -- so "forward" subtracts it.
  if held(cfg.forward) then apply_dir(ROW[3], -step) moving = moving + 1 end
  if held(cfg.back) then apply_dir(ROW[3], step) moving = moving + 2 end
  if held(cfg.right) then apply_dir(ROW[1], step) moving = moving + 4 end
  if held(cfg.left) then apply_dir(ROW[1], -step) moving = moving + 8 end
  if held(cfg.up) then apply_dir(ROW[2], step) moving = moving + 16 end
  if held(cfg.down) then apply_dir(ROW[2], -step) moving = moving + 32 end

  -- Accumulate frame time instead of evaluating the formatted log arguments
  -- every frame. On a due frame, read at the top of the frame before the write:
  -- this is what the engine kept from the last write, so a mismatch against t
  -- is the interesting case.
  log_ms = log_ms + dt * 1000
  local logging = log_ms >= LOG_MS
  local px, py, pz, cx, cy, cz
  if logging then
    log_ms = log_ms - LOG_MS
    px, py, pz, cx, cy, cz = read_translation()
    if px == nil then
      disable('state unreadable')
      return
    end
  end

  if not write_state() then
    log(TAG .. ' write failed, disabling')
    disable('write failed')
    return
  end

  if logging then
    log(string.format(
      '%s yaw=%.0f pitch=%.0f fov=%.0f t=(%.2f,%.2f,%.2f) pos=(%s,%s,%s) col4=(%s,%s,%s) spd=%.0f dt=%.1fms keys=%s',
      TAG, math.deg(yaw), math.deg(pitch), fov_deg or -1,
      t[1], t[2], t[3],
      fmt2(px), fmt2(py), fmt2(pz), fmt2(cx), fmt2(cy), fmt2(cz),
      speed, dt * 1000, MOVE_LABEL[moving]))
    if flush then flush() end
  end
end

-- ---------------------------------------------------------------- lifecycle

-- Teardown the loader owns: hot reload and mods\disabled both drop this chunk
-- and every function in it, so undoing the patch has to live in DBH.OnUnload.
DBH.OnUnload(function()
  disable('unload')
  log(TAG .. ' unloaded, camera restored')
end)

load_cfg()

if DBH.Game and DBH.Game.OnEvent then
  DBH.Game.OnEvent(function(ev)
    if ev.type == 'scene_start' or ev.type == 'scene_end' then
      if active or frozen then disable(ev.type) end
      fc_dir = nil
      node = nil
    end
  end)
end

DBH.OnFrame(function()
  if DBH.IsBooting() then return end

  if I.WasPressed(cfg.reload) then
    load_cfg()
    if active then
      if orig_fov ~= nil then
        if cfg.fov > 0 then
          fov_deg = clamp_fov(cfg.fov)
          log(string.format('%s fov=%.1f (reload)', TAG, fov_deg))
        elseif fov_deg ~= nil then
          restore_fov('reload')
        end
      end
    end
    log(TAG .. ' cfg reloaded')
    if flush then flush() end
  end
  if I.WasPressed(cfg.toggle) then
    if active then disable('toggle', true) else enable() end
  end
  if I.WasPressed(cfg.freeze) then
    set_frozen(not frozen, 'toggle')
  end
  if active then
    handle_effect_keys()
    update()
  end
end)

log(TAG .. ' loaded; ' .. cfg.toggle .. ' toggles, ' .. cfg.reload .. ' reloads cfg, cfg ' .. CFG_NAME)
