// Tool-only home for the Phase-4 recon named anchors.
//
// These ~83 rows (40 engine C functions registered into Lua _G plus the 43
// GAME_ENGINE_SERVICE CppCall targets) are the binary<->Lua cross-reference
// verified by tools/verify_anchors. Nothing in DBHook reads them, so they are
// compiled into the verification tool alone instead of shipping their ~10 KB of
// signature rodata inside DBHook.dll.

#include "dbhsdk/version_db.h"

#include <cstddef>

namespace dbhsdk {
namespace {

// --- Phase 4 recon: named Lua-surface anchors (docs/script-model.md
// §3.5) -------------------------------------------------------
// Recovered clean-room from this build: the 40 engine C functions that
// FUN_140544860 / FUN_140702d50 register into Lua `_G` (docs/
// lua-api-surface.md §1) and the 43 GAME_ENGINE_SERVICE methods that
// FUN_140490a10 publishes to Luna's `CppCall` (§4). Signatures below are
// the shortest exact prefix at each RVA that occurs exactly once in the
// image (verified by tools/verify_anchors via tools/aob_lab.py).
constexpr NamedAnchor kNamedAnchors[] = {
    // --- The 40 engine C functions registered into Lua _G ---
    // (docs/lua-api-surface.md §1; FUN_140544860 and FUN_140702d50).
    {"AddBreakpoint", {0x5490D0,
           "48 8B C4 57 48 83 EC 60 48 C7 40 B8 FE FF FF FF 48 89 58 10 48 89 70 18 48 "
           "8B F9",
           0}},
    {"AddDynAction", {0x549610,
           "48 8B C4 41 56 48 83 EC 60 48 C7 40 B8 FE FF FF FF 48 89 58 08 48 89 68 10 "
           "48 89 70 18 48 89 78 20 48 8B F9 48 89 48 C0 0F 57 C0 F3 0F 7F 40 C8 33 DB "
           "48 89 58 D8 83 CE FF 89 70 E0 89 70 E8 89 58 EC 39 1D 64",
           0}},
    {"AddDynAttribute", {0x548D10,
           "48 8B C4 55 41 56 41 57 48 8D 6C 24 90 48 81 EC 70 01 00 00 48 C7 45 C0 FE "
           "FF FF FF 48 89 58 08 48 89 70 10 48 89 78 18 48",
           0}},
    {"AddDynEvent", {0x549750,
           "48 8B C4 41 56 48 83 EC 60 48 C7 40 B8 FE FF FF FF 48 89 58 08 48 89 68 10 "
           "48 89 70 18 48 89 78 20 48 8B F9 48 89 48 C0 0F 57 C0 F3 0F 7F 40 C8 33 DB "
           "48 89 58 D8 83 CE FF 89 70 E0 89 70 E8 89 58 EC 39 1D 24",
           0}},
    {"AddDynEventParam", {0x549890,
           "48 8B C4 41 54 41 56 41 57 48 81 EC E0 00 00 00 48 C7 40",
           0}},
    {"bitmask", {0x547170,
           "48 8B C4 57 48 81 EC B0 00 00 00 48 C7 40 98 FE FF FF FF 48 89 58 08 48 89 "
           "70 10 48 8B F1",
           0}},
    {"CppCall", {0x549E90,
           "48 8B D1 48 8B 0D DE AA 4C 02 48 85 C9 0F 85 8D",
           0}},
    {"CreateController", {0x5460C0,
           "48 89 5C 24 08 57 48 83 EC 20 45 33 C0 48 8B D9",
           0}},
    {"CreateDynCommunicator", {0x548BD0,
           "48 8B C4 57 48 81 EC 80 00 00 00 48 C7 40 B8 FE FF FF FF 48 89 58 08 48 89 "
           "68 10 48 89 70 18 48",
           0}},
    {"DestroyController", {0x546440,
           "40 53 48 83 EC 20 45 33 C0 83 CA FF 48 8B D9 E8",
           0}},
    {"ErrorHandler", {0x131250,
           "33 C0 C3 CC CC CC CC CC CC CC CC CC CC CC CC CC B8 88",
           0}},
    {"ForceBreak", {0x131250,
           "33 C0 C3 CC CC CC CC CC CC CC CC CC CC CC CC CC B8 88",
           0}},
    {"GetBreakpointCount", {0x549240,
           "48 8B C4 57 48 83 EC 60 48 C7 40 B8 FE FF FF FF 48 89 58 08 48 8B F9 48 89 "
           "48 C0 0F 57 C0 F3 0F 7F 40 C8 33 DB 48 89 58 D8 C7 40 E0 FF FF FF FF C7 40 "
           "E8 FF FF FF FF 89 58 EC 39 1D 3C",
           0}},
    {"GetBreakpointInfo", {0x549410,
           "48 8B C4 57 48 81 EC C0 00 00 00 48 C7 40 E8 FE",
           0}},
    {"GetDbIdFromTypeAndName", {0x5456B0,
           "48 8B C4 55 57 41 54 41 56 41 57 48 8D 68 A1 48 81 EC 00 01 00 00 48 C7 45 "
           "87",
           0}},
    {"GetDbTypeFromName", {0x545570,
           "48 8B C4 57 48 81 EC B0 00 00 00 48 C7 40 98 FE FF FF FF 48 89 58 08 48 89 "
           "68 10 48 89 70 18 48 8B E9 48 8B",
           0}},
    {"GetFunc", {0x5458B0,
           "48 8B C4 56 57 41 54 41 56 41 57 48 81 EC C0 00 00 00 48 C7 44 24 50",
           0}},
    {"GetGameManager", {0x7C74E0,
           "40 55 53 56 57 41 56 48 8D 6C 24 C9 48 81 EC B0 00 00 00 48 C7 45 B7 FE FF "
           "FF FF 0F 29 B4 24 A0 00 00 00 48 8B F1",
           0}},
    {"GetLuaMem", {0x547010,
           "48 8B C4 53 48 83 EC 60 48 C7 40 B8 FE FF FF FF 48 8B D9 48 89 48 C0 0F 57 "
           "C0 F3 0F 7F 40 C8 48 C7 40 D8 00 00 00 00 C7 40 E0 FF FF FF FF C7 40 E8 FF "
           "FF FF FF C7 40 EC 00 00 00 00 83 3D 69",
           0}},
    {"GetRegMetatable", {0x548440,
           "48 8B C4 57 48 81 EC B0 00 00 00 48 C7 40 98 FE FF FF FF 48 89 58 08 48 89 "
           "68 10 48 89 70 18 48 8B E9 48 89",
           0}},
    {"GetSimpleTypeBuffer", {0x548590,
           "48 8B C4 57 48 81 EC B0 00 00 00 48 C7 40 98 FE FF FF FF 48 89 58 08 48 89 "
           "70 10 48 8B F9 48",
           0}},
    {"HasHandle", {0x546C80,
           "48 89 5C 24 08 48 89 74 24 10 57 48 83 EC 20 BA 01 00 00 00 48 8B F9",
           0}},
    {"InvokeFXEvent", {0x217D30,
           "48 8B C4 55 56 57 41 54 41 55 41 56 41 57 48 8D A8 08 FF FF FF 48 81 EC C0 "
           "01 00 00 48 C7 45 D0",
           0}},
    {"IsCompatible", {0x545DF0,
           "48 89 5C 24 08 57 48 83 EC 20 BA FE FF FF FF 48",
           0}},
    {"NewOS", {0x545E60,
           "48 8B C4 57 41 54 41 55 41 56 41 57 48 81 EC 80 00 00 00 48 C7 44 24 20 FE "
           "FF FF FF 48 89 58 10 48 89 68 18 48 89 70 20 4C 8B F1",
           0}},
    {"NewSimpleType", {0x547850,
           "48 89 5C 24 08 57 48 83 EC 30 45 33 C0 48 8B F9",
           0}},
    {"NewSimpleTypeFromBuffer", {0x5486B0,
           "48 89 6C 24 08 48 89 74 24 18 57 48 83 EC 20 4C",
           0}},
    {"QDT_Error", {0x547280,
           "48 8B C4 57 48 81 EC B0 00 00 00 48 C7 40 98 FE FF FF FF 48 89 58 08 48 8B",
           0}},
    {"QDT_Warning", {0x547280,
           "48 8B C4 57 48 81 EC B0 00 00 00 48 C7 40 98 FE FF FF FF 48 89 58 08 48 8B",
           0}},
    {"ReadBufferFromFile", {0x547FF0,
           "40 55 53 56 57 41 54 41 56 41 57 48 8D AC 24 60 FF FF FF 48 81 EC A0 01 00 "
           "00 48 C7 45 40",
           0}},
    {"RegisterDynCommunicator", {0x549A60,
           "48 8B C4 57 48 83 EC 60 48 C7 40 B8 FE FF FF FF 48 89 58 08 48 8B F9 48 8B",
           0}},
    {"RemoveBreakpoint", {0x549300,
           "48 8B C4 53 48 83 EC 60 48 C7 40 B8 FE FF FF FF 48 8B D9 48 89 48 C0 0F 57 "
           "C0 F3 0F 7F 40 C8 48 C7 40 D8 00 00 00 00 C7 40 E0 FF FF FF FF C7 40 E8 FF "
           "FF FF FF C7 40 EC 00 00 00 00 83 3D 79",
           0}},
    {"Retrieve", {0x546880,
           "40 56 48 83 EC 30 48 89 6C 24 50 BA FE FF FF FF",
           0}},
    {"RetrieveByName", {0x546A10,
           "48 8B C4 56 57 41 54 41 56 41 57 48 81 EC 80 00 00 00 48 C7 44 24 20 FE FF "
           "FF FF 48 89 58 10 48 89 68 18 48 8B F9",
           0}},
    {"SendEvent", {0x549C30,
           "40 55 56 57 41 56 41 57 48 8D 6C 24 C9 48 81 EC D0 00 00 00 48 C7 45 C7 FE "
           "FF FF FF 48 89 9C 24 10 01 00 00 48 8B F1 48",
           0}},
    {"SetForceBreakOnAssert", {0x131250,
           "33 C0 C3 CC CC CC CC CC CC CC CC CC CC CC CC CC B8 88",
           0}},
    {"SetUserDataMetatable", {0x548570,
           "48 83 EC 28 BA FE FF FF FF E8 72 BD 16 00 33 C0",
           0}},
    {"TryNewOS", {0x546600,
           "40 55 56 57 41 54 41 55 41 56 41 57 48 81 EC 90 00 00 00 48 C7 44 24 30 FE "
           "FF FF FF 48 89 9C 24 E0",
           0}},
    {"UnRegisterDynCommunicator", {0x549B50,
           "48 8B C4 57 48 83 EC 60 48 C7 40 B8 FE FF FF FF 48 89 58 08 48 8B F9 48 89 "
           "48 C0 0F 57 C0 F3 0F 7F 40 C8 33 DB 48 89 58 D8 C7 40 E0 FF FF FF FF C7 40 "
           "E8 FF FF FF FF 89 58 EC 39 1D 2C",
           0}},
    {"WriteBufferToFile", {0x547D90,
           "48 8B C4 55 57 41 56 48 8D 68 A1 48 81 EC 00 01 00 00 48 C7 45 37",
           0}},

    // --- GAME_ENGINE_SERVICE methods (Luna CppCall target table) ---
    // (FUN_140490a10; docs/lua-api-surface.md §4).
    {"GES.ActivateObject", {0x45D5E0,
           "E9 9B 9E 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.DeactivateObject", {0x45D5F0,
           "E9 CB 9F 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.IsObjectActivated", {0x45D600,
           "E9 FB A0 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.CreateObjectInstance", {0x45D610,
           "E9 4B A2 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.CreateObjectInstanceEx", {0x45D620,
           "E9 6B A4 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.DestroyObject", {0x45D630,
           "E9 3B A6 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.DestroyAllObjects", {0x45D640,
           "48 83 EC 28 48 8B 0D 95 68 6E 02 E8 00 68 00 00",
           0}},
    {"GES.RegisterObject", {0x45D660,
           "E9 BB A6 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.UnregisterObject", {0x45D670,
           "E9 EB A7 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.IsObjectRegistered", {0x45D680,
           "E9 1B A9 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.SetObjectMapping", {0x45D690,
           "E9 6B AA 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.ClearObjectMapping", {0x45D6A0,
           "E9 FB AB 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.ClearObjectMappings", {0x45D6B0,
           "48 83 EC 28 48 8B 0D 25 68 6E 02 E8 20 61 00 00",
           0}},
    {"GES.GetObjectFromComInstance", {0x45D6D0,
           "E9 9B AC 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.TestObject", {0x45D6E0,
           "E9 7B AD 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.GetObjectToTest", {0x45D6F0,
           "48 89 5C 24 10 57 48 83 EC 20 48 8D B9 28 01 00",
           0}},
    {"GES.RegisterScriptEventOverride", {0x45D750,
           "E9 7B AE 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.UnregisterScriptEventOverride", {0x45D760,
           "E9 AB AF 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.UnregisterScriptEventOverrides", {0x45D770,
           "E9 CB B0 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.AddGlobalVariableBool", {0x45D780,
           "48 89 5C 24 08 57 48 83 EC 20 48 8B 42 48 48 8B 5A 40 0F",
           0}},
    {"GES.AddGlobalVariableInt", {0x45D7F0,
           "48 89 5C 24 08 57 48 83 EC 20 48 8B 42 48 48 8B 5A 40 F3",
           0}},
    {"GES.AddGlobalVariableFloat", {0x45D860,
           "40 53 48 83 EC 30 48 8B 42 48 48 8B 5A 40 0F 29",
           0}},
    {"GES.AddGlobalVariableString", {0x45D8E0,
           "E9 FB AF 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.AddGlobalVariableComInstance", {0x45D8F0,
           "E9 6B B0 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.AddGlobalVariableGameObject", {0x45D900,
           "E9 EB B0 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.AddGlobalVariableVector4", {0x45D910,
           "48 89 5C 24 08 57 48 83 EC 20 48 8B 7A 40 48 8B",
           0}},
    {"GES.RemoveGlobalVariable", {0x45D980,
           "40 53 48 83 EC 20 48 8B 52 40 48 83 C2 10 E8 8D",
           0}},
    {"GES.HasGlobalVariable", {0x45D9D0,
           "40 53 48 83 EC 20 48 8B 52 40 49 8B D8 48 83 C2",
           0}},
    {"GES.GetGlobalVariableBool", {0x45DA10,
           "48 89 5C 24 08 57 48 83 EC 20 48 8B 52 40 49 8B F8 48 83 C2 10 E8 F6",
           0}},
    {"GES.GetGlobalVariableInt", {0x45DA70,
           "48 89 5C 24 08 57 48 83 EC 20 48 8B 52 40 49 8B F8 48 83 C2 10 E8 96 BE",
           0}},
    {"GES.GetGlobalVariableFloat", {0x45DAE0,
           "48 89 5C 24 08 57 48 83 EC 20 48 8B 52 40 49 8B F8 48 83 C2 10 E8 26",
           0}},
    {"GES.GetGlobalVariableString", {0x45DB40,
           "E9 CB AF 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.GetGlobalVariableComInstance", {0x45DB50,
           "E9 BB B0 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.GetGlobalVariableGameObject", {0x45DB60,
           "E9 8B B2 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.GetGlobalVariableVector4", {0x45DB70,
           "48 89 5C 24 08 57 48 83 EC 30 48 8B 52 40 49 8B F8 48 83 C2 10 E8 96",
           0}},
    {"GES.SetGlobalVariableBool", {0x45DBE0,
           "40 53 48 83 EC 20 48 8B DA 48 8B 52 40 48 83 C2 10 E8 2A",
           0}},
    {"GES.SetGlobalVariableInt", {0x45DC30,
           "40 53 48 83 EC 20 48 8B DA 48 8B 52 40 48 83 C2 10 E8 DA",
           0}},
    {"GES.SetGlobalVariableFloat", {0x45DC80,
           "40 53 48 83 EC 20 48 8B DA 48 8B 52 40 48 83 C2 10 E8 8A",
           0}},
    {"GES.SetGlobalVariableString", {0x45DCD0,
           "40 53 48 83 EC 20 48 8B DA 48 8B 52 40 48 83 C2 10 E8 3A BC",
           0}},
    {"GES.SetGlobalVariableComInstance", {0x45DD20,
           "E9 DB B2 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.SetGlobalVariableGameObject", {0x45DD30,
           "E9 AB B4 02 00 CC CC CC CC CC CC CC CC CC CC CC",
           0}},
    {"GES.SetGlobalVariableVector4", {0x45DD40,
           "40 53 48 83 EC 20 48 8B DA 48 8B 52 40 48 83 C2 10 E8 CA",
           0}},
    {"GES.GetGameDeltaTime", {0x45DD90,
           "48 83 EC 28 48 8B 05 45 94 5B 02 48 8D 54 24 48",
           0}},
};

}  // namespace

const NamedAnchor* ReconNamedAnchors(std::size_t& count) {
  count = sizeof(kNamedAnchors) / sizeof(kNamedAnchors[0]);
  return kNamedAnchors;
}

}  // namespace dbhsdk