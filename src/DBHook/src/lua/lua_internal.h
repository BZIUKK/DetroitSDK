#pragma once

// Internal interface shared by the Lua bridge translation units.
//
// The game embeds Lua 5.1 with a 4-byte lua_Number and no luaL_* helpers in the
// version database, so the bridge speaks to the VM through a handful of
// resolved API pointers plus direct TValue writes (see lua_abi.h). Those
// primitives live in lua_stack.cpp; DBH.Mem and DBH.File live in their own
// units and are declared here so LuaDbhApi can stay in lua_bridge.cpp.

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>

#include "lua_abi.h"

namespace dbh {

// --- Resolved Lua 5.1 C API (defined in lua_stack.cpp) ----------------------
using LuaTolStringFn = const char* (*)(void* L, int idx, std::size_t* len);
using LuaPushCClosureFn = void (*)(void* L, void* fn, int n);
using LuaLoadFn = int (*)(void* L, void* reader, void* data, const char* chunkname);
using LuaPCallFn = int (*)(void* L, int nargs, int nresults, int errfunc);
using LuaPushLStringFn = void (*)(void* L, const char* s, std::size_t len);

extern LuaTolStringFn g_tolstring;
extern LuaPushCClosureFn g_pushcclosure;
extern LuaLoadFn g_load;
extern LuaPCallFn g_pcall;
extern LuaPushLStringFn g_pushlstring;

// The DLL handle, used to resolve <game>\mods. Set by LuaBridgeInit.
extern HMODULE g_self;

// --- Stack helpers (lua_stack.cpp) -----------------------------------------
int LuaGetTop(void* L);
void LuaSetTop(void* L, int idx);
bool LuaHasStackRoom(void* L, int n);
bool LuaPushLightUserdata(void* L, std::uintptr_t p);
bool LuaPushNil(void* L);
bool LuaPushBool(void* L, bool v);
bool LuaPushString(void* L, const std::string& s);
bool LuaPushString(void* L, const char* s, std::size_t n);
bool LuaPushNumber(void* L, float v);
bool LuaPushFunction(void* L, void* fn);
bool LuaPushPtrOrNil(void* L, std::uintptr_t p);
bool LuaArgPtr(void* L, int idx, std::uintptr_t& out);
bool LuaArgNum(void* L, int idx, float& out);
int LuaArgCount(void* L);
std::uintptr_t ParseHex(const char* s);
const char* TopError(void* L);
int LoadChunk(void* L, const char* src, std::size_t len, const char* name);

// --- DBH.File path helpers (lua_files.cpp) ---------------------------------
// Also used by DBH.Scripts.Replace, which resolves a path in the same folder.
const std::wstring& ModsDirPath();
bool ModFileName(const char* name, std::wstring& out);

// --- DBH.Mem closures (lua_mem.cpp) ----------------------------------------
int LuaMemBaseImpl(void* L);
int LuaMemPtr(void* L);
int LuaMemAdd(void* L);
int LuaMemDiff(void* L);
int LuaMemInModule(void* L);
int LuaMemValid(void* L);
int LuaMemAt(void* L);
int LuaMemReadU64At(void* L);
int LuaMemReadF32At(void* L);
int LuaMemScanQword(void* L);
int LuaMemReadU8(void* L);
int LuaMemReadU32(void* L);
int LuaMemReadU64(void* L);
int LuaMemReadF32(void* L);
int LuaMemReadF32s(void* L);
int LuaNavFindPath(void* L);
int LuaNavPoint(void* L);
int LuaNavAvailable(void* L);
int LuaMemWriteU8(void* L);
int LuaMemWriteU32(void* L);
int LuaMemWriteF32(void* L);
int LuaMemWriteF32s(void* L);
int LuaMemFindVtable(void* L);

// --- DBH.File closures (lua_files.cpp) -------------------------------------
int LuaFileRead(void* L);
int LuaFileWrite(void* L);
int LuaFileExists(void* L);
int LuaFileDelete(void* L);

}  // namespace dbh
