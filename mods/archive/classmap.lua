-- DBH mod: map engine singleton addresses to their script class names.
--
-- Pass 3 proved the mapping is real: the CppCall census receiver 0x859006A0 is
-- exactly QDScript.GAME_ENGINE_SERVICE[""], and 0x83461B10 is
-- QDScript.GC_SCRIPT_CONTEXT[""]. Every QDScript class carries its singleton
-- under the key "", so we can name any engine object address the census ever
-- printed - and stay version-independent, since this resolves at runtime.
--
-- Read-only. Bounded.

local say = DBH.Log

local function addrOf(v)
  if type(v) ~= "userdata" then return nil end
  local h = tostring(v):match("(%x+)$")
  if h == nil then return nil end
  h = h:upper()
  if #h < 16 then h = string.rep("0", 16 - #h) .. h end
  return h
end

local function countKeys(t)
  local n = 0
  for _ in pairs(t) do n = n + 1 end
  return n
end

local function main()
  say("CM: === class map begin ===")
  if type(QDScript) ~= "table" then say("CM: no QDScript"); return end

  local byAddr, singles, total = {}, 0, 0
  for name, c in pairs(QDScript) do
    total = total + 1
    if type(c) == "table" then
      local a = addrOf(c[""])
      if a ~= nil then
        singles = singles + 1
        if byAddr[a] == nil then byAddr[a] = name end
      end
    end
  end
  say("CM: classes=" .. total .. " withSingleton=" .. singles ..
      " distinctAddrs=" .. countKeys(byAddr))

  -- Resolve the receivers our CppCall census actually observed.
  if type(QDR) == "table" then
    say("CM: QDR.GameManager=" .. tostring(addrOf(QDR.GameManager)))
    say("CM: QDR.FX=" .. tostring(addrOf(QDR.FX)))
    say("CM: QDR.__goCpt=" .. tostring(addrOf(QDR.__goCpt)))
  end
  for _, a in ipairs({
    "0000000083460490", "0000000083460760", "0000000083461B10",
    "00000000859006A0", "0000000080268D70", "00000000834796C0",
    "00000000834699A0", "0000000085AA0020", "0000000083475340",
    "0000000083470750", "0000000083477500", "000000008346F0D0",
  }) do
    say("CM: resolve " .. a .. " -> " .. tostring(byAddr[a]))
  end

  -- Full map: address = CLASS, three per line.
  local addrs = {}
  for a in pairs(byAddr) do addrs[#addrs + 1] = a end
  table.sort(addrs)
  local line, n = "", 0
  for i = 1, #addrs do
    local a = addrs[i]
    line = line .. a .. "=" .. tostring(byAddr[a]) .. "  "
    n = n + 1
    if (#line > 360) or (n == 3) then
      say("CM: MAP " .. line)
      line, n = "", 0
    end
  end
  if line ~= "" then say("CM: MAP " .. line) end

  say("CM: === class map end ===")
end

local ok, err = pcall(main)
if not ok then DBH.Log("CM: error: " .. tostring(err)) end
