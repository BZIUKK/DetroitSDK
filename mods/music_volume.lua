-- music_volume.lua - post every known music-stop / state-none event.
-- The event list is generated from the BigFile COM_SOUND_EVENT metadata:
-- names containing Music plus None/Stop/Mute/Silence/FadeOut/Off (55 events,
-- 33 banks). Posting an event from an unloaded bank is a no-op, so one list
-- covers every chapter without per-scene mapping.
local say = DBH.Log

local EVENTS = {
  {1817, 27, "Stop_C02_INGAME_MUSIC"},
  {11018, 27, "C02_Music_SetState_None"},
  {1973, 234, "Stop_C06_INGAME_MUSIC"},
  {2132, 53, "M05_Music_SetState_None"},
  {13077, 459, "Stop_DT_MENU_PGW_BACKGROUND_LP"},
  {247, 3, "Music_Set_State_None"},
  {7242, 337, "Stop_K01_Music_D_PH_Shop_02"},
  {8099, 31, "Stop_K01_sAlice_Agd_MusicGame_Lp"},
  {9690, 31, "Stop_K01_PH_MUSIC_INTRO_KARA_PS"},
  {16156, 31, "K01_Music_SetState_MusicBox_Box_Stop"},
  {16350, 31, "Stop_01K_MusicBox_Box_LP"},
  {13379, 74, "M01_Music_SetState_Part_1_None"},
  {13644, 32, "M01_Music_SetState_Part_2_None"},
  {12826, 26, "K02_Music_SetState_None"},
  {8277, 26, "Stop_K02_Music_PH_Kara_WakeUp"},
  {4444, 205, "Stop_03C_Music_Walkman_Hank"},
  {14768, 25, "M03_Music_Set_State_None"},
  {16389, 33, "K03_Music_Set_State_None"},
  {1850, 33, "Stop_Music_Intro_PH_Moment_Of_Release_A"},
  {1853, 33, "Stop_Music_OutLavo_PH_Determined_B"},
  {11323, 34, "C04_Music_SetState_None"},
  {1930, 197, "C5_Music_SetState_None"},
  {16306, 148, "K05_Music_Set_State_None"},
  {1969, 234, "C06_Music_Set_State_None"},
  {21111, 234, "Stop_C06_INGAME_MUSIC_AMANDA_RUSSIAN_V2"},
  {15041, 41, "DT_06C_HPF_Music_TrackGame_GP_Mute_CrimeScene"},
  {1883, 41, "Stop_C06_Music_Club"},
  {1935, 39, "M06_PH_Music_SetState_None"},
  {13680, 351, "M06_Music_SetState_TimeToDecide_None"},
  {17752, 39, "M06_Music_SetState_Main_None"},
  {7888, 210, "Stop_K07_Car_Music_SPENCER_BAREFIELD_Soul_Steppin_Lp"},
  {16410, 210, "K07_Music_Set_State_None"},
  {2637, 210, "Stop_07K__Music_PH_Chase"},
  {15157, 66, "M07_Music_SetState_None"},
  {2649, 66, "M07_PH_Music_SetState_NONE"},
  {11841, 51, "Stop_DT_08C_Music_Car"},
  {11843, 51, "C08_Music_SetState_None"},
  {2210, 60, "M08_Music_PH_SetState_None"},
  {18958, 52, "C09_Music_Set_State_None_Final"},
  {21120, 52, "Stop_C09_INGAME_MUSIC_AMANDA"},
  {21408, 52, "STOP_C09_INGAME_MUSIC"},
  {16445, 58, "M10_Music_Set_State_None"},
  {2417, 374, "M10_Music_PH_SetState_None"},
  {14354, 56, "Stop_C11_Music_3D_Pool"},
  {21237, 56, "C11_Music_Set_State_None"},
  {2386, 56, "Stop_C11_Music_PH_Choice_Pulse_Lp"},
  {18982, 166, "C12_Music_Set_State_None"},
  {21270, 166, "Stop_C12_INGAME_MUSIC_AMANDA"},
  {20150, 418, "A02_Music_SetState_None"},
  {21145, 418, "A02_Music_Stop_Trigger_Kara_Outro_Stress"},
  {19979, 217, "A03_Music_SetState_None"},
  {20029, 267, "A04_Music_Setstate_None"},
  {20031, 267, "A04_Music_Trigger_Stop_Kara_The_Camp_FastStrings_GP_Loop"},
  {8928, 257, "Stop_04A_WarHorror_MusicPH_PartSilentium"},
  {21447, 507, "Stop_DT_END_CREDITS_2_SONG"},
}

local FIRST_POST = 3000
local POST_EVERY = 60
local objs = nil
local next_post = 0
local cycles = 0

local function build()
  local out, errs, first_err = {}, 0, nil
  for _, e in ipairs(EVENTS) do
    local ok, obj = pcall(NewOS, "", 1023, e[1])
    if ok and obj ~= nil then
      out[#out + 1] = { obj = obj, id = e[1], name = e[3] }
    else
      errs = errs + 1
      if first_err == nil then first_err = "id=" .. e[1] .. " " .. tostring(obj) end
    end
  end
  say("MV7: built " .. #out .. "/" .. #EVENTS .. " event objects, errs=" .. errs ..
      (first_err and (" first=" .. first_err) or ""))
  return out
end

local function post_all(S)
  local okn, errn, first = 0, 0, nil
  for _, e in ipairs(objs) do
    local ok, res = pcall(function() return S:PostEvent_OnAddress(e.obj) end)
    if ok then
      okn = okn + 1
    else
      errn = errn + 1
      if first == nil then first = e.name .. ": " .. tostring(res) end
    end
  end
  return okn, errn, first
end

DBH.OnFrame(function(frame)
  if frame < FIRST_POST then return end
  local S = (type(QDT) == "table") and QDT.COM_SOUND_MANAGER or nil
  if S == nil then return end
  if objs == nil then objs = build() end
  if frame < next_post then return end
  next_post = frame + POST_EVERY
  cycles = cycles + 1
  local okn, errn, first = post_all(S)
  if cycles <= 30 or errn > 0 or cycles % 30 == 0 then
    say("MV7: cycle=" .. cycles .. " frame=" .. frame ..
        " ok=" .. okn .. " err=" .. errn ..
        (first and (" first_err=" .. first) or ""))
  end
end)
