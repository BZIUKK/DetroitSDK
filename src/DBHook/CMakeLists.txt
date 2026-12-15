# DBHook.dll — the injected hook spine.
#
# Builds the hook engine (MinHook), event bus, crash guard, version-keyed
# runtime resolver, Lua bridge and native plugin host. The three assembly thunks
# in thunks.S implement the mid-function / arity-agnostic detours; they need an
# x64 assembler, which the MinGW toolchain (gcc) provides.

set(DBHOOK_ASM_SOURCES)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  enable_language(ASM)
  set(DBHOOK_ASM_SOURCES src/asm/thunks.S)
endif()

add_library(DBHook SHARED
  src/core/dllmain.cpp
  src/core/config.cpp
  src/core/log.cpp
  src/core/process_util.cpp
  src/core/frame_watch.cpp
  src/runtime/runtime.cpp
  src/event/event_bus.cpp
  src/guard/guard.cpp
  src/core/hook_engine.cpp
  src/core/hooks.cpp
  src/core/cppcall_diag.cpp
  src/core/cppcall_owner.cpp
  src/core/game_state.cpp
  src/core/provider.cpp
  src/event/script_trace.cpp
  src/event/seq_patch.cpp
  src/event/ui_subst.cpp
  src/event/ui_events.cpp
  src/event/seq_events.cpp
  src/audio/audio.cpp
  src/lua/lua_bridge.cpp
  src/lua/lua_stack.cpp
  src/lua/lua_mem.cpp
  src/lua/lua_files.cpp
  src/lua/lua_nav.cpp
  src/nav/nav_query.cpp
  src/lua/perf.cpp
  src/plugin/plugin_host.cpp
  src/plugin/mod_message.cpp
  src/runtime/bootstrap.cpp
  ${DBHOOK_ASM_SOURCES}
)

# The DBH namespace and the per-mod sandbox are maintained as real Lua files so
# they can be syntax-checked, highlighted and diffed like any other source.
# tools/embed_lua.cmake turns them into raw-string constants at build time.
set(DBHOOK_LUA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/lua")
set(DBHOOK_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(DBHOOK_EMBED_LUA "${CMAKE_SOURCE_DIR}/tools/embed_lua.cmake")

function(dbh_embed_lua lua_file out_file symbol)
  add_custom_command(
    OUTPUT "${out_file}"
    COMMAND ${CMAKE_COMMAND}
            "-DINPUT=${lua_file}"
            "-DOUTPUT=${out_file}"
            "-DSYMBOL=${symbol}"
            -P "${DBHOOK_EMBED_LUA}"
    DEPENDS "${lua_file}" "${DBHOOK_EMBED_LUA}"
    COMMENT "Embedding ${lua_file}"
    VERBATIM)
endfunction()

dbh_embed_lua("${DBHOOK_LUA_DIR}/boot.lua" "${DBHOOK_GEN_DIR}/boot_lua.h" kBootSrc)
dbh_embed_lua("${DBHOOK_LUA_DIR}/mod_env.lua" "${DBHOOK_GEN_DIR}/mod_env_lua.h" kModEnvSrc)

add_custom_target(dbh_lua_sources
  DEPENDS "${DBHOOK_GEN_DIR}/boot_lua.h" "${DBHOOK_GEN_DIR}/mod_env_lua.h")
add_dependencies(DBHook dbh_lua_sources)

target_include_directories(DBHook PRIVATE
  "${DBHOOK_GEN_DIR}"
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
  src
  src/core
  src/guard
  src/audio
  src/lua
  src/event
  src/plugin
  src/runtime
  src/nav
  src/asm
)

if(TARGET DBHSDK)
  target_link_libraries(DBHook PRIVATE DBHSDK)
endif()

if(TARGET minhook)
  target_link_libraries(DBHook PRIVATE minhook)
else()
  message(FATAL_ERROR "DBHook requires the vendored MinHook target (third_party/minhook).")
endif()

target_compile_definitions(DBHook PRIVATE
  WIN32_LEAN_AND_MEAN
  UNICODE
  _UNICODE
)

# guard.cpp's fault recovery unwinds through the guarded frame's rbp and hands the
# caller's non-volatile registers back, so:
#   * -fno-omit-frame-pointer keeps the frame pointer the unwind walks through
#     (GuardRun verifies the layout at run time and disarms recovery without it);
#   * -ffixed-rbx/rsi/rdi/r12-r15 keep guard.cpp's own code from writing those
#     registers, so the pre-body capture in CaptureCallerRegisters still sees the
#     guarded function's caller's values rather than the guard's; and
#   * -mgeneral-regs-only does the same for the SSE half: it keeps guard.cpp off
#     xmm6-15 so the capture records the caller's values, which the handler then
#     restores on recovery (the xmm capture/restore is explicit; this flag alone
#     does not protect the guarded body, which lives in hooks.cpp and is not built
#     with it).
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  set_source_files_properties(src/guard/guard.cpp PROPERTIES COMPILE_OPTIONS
    "-fno-omit-frame-pointer;-ffixed-rbx;-ffixed-rsi;-ffixed-rdi;-ffixed-r12;-ffixed-r13;-ffixed-r14;-ffixed-r15;-mgeneral-regs-only")
endif()

if(MINGW)
  # Avoid a dependency on libgcc/libstdc++/libwinpthread runtime DLLs so
  # DBHook.dll can be dropped next to the game with no extra runtimes.
  target_link_options(DBHook PRIVATE -static -static-libgcc -static-libstdc++)
endif()
target_link_libraries(DBHook PRIVATE user32)

# Keep the module warning-clean by policy, not by convention.
if(MSVC)
  target_compile_options(DBHook PRIVATE /W4)
else()
  target_compile_options(DBHook PRIVATE -Wall -Wextra)
endif()

set_target_properties(DBHook PROPERTIES PREFIX "")
