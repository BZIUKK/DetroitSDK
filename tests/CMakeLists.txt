# Unit tests for the engine-independent parts of DBHook.
#
# These compile the real production translation units (config, event bus,
# sequence rules, game-state snapshots, log, process helpers) rather than a
# reimplementation, so a regression in those modules fails the build. Nothing
# here touches the game process: no hooks are installed and no VM is created.

add_executable(dbh_tests
  test_main.cpp
  test_event_bus.cpp
  test_config.cpp
  test_seq_patch.cpp
  test_lua_chunk.cpp
  test_script_trace.cpp
  test_game_state.cpp
  test_provider.cpp
  test_process_util.cpp
  test_version_db.cpp
  test_guard.cpp
  test_mod_message.cpp
  test_ui_subst.cpp
  test_ui_events.cpp
  test_seq_events.cpp
  test_nav_query.cpp
  stubs.cpp
  ../src/DBHook/src/event/event_bus.cpp
  ../src/DBHook/src/event/seq_patch.cpp
  ../src/DBHook/src/event/script_trace.cpp
  ../src/DBHook/src/core/config.cpp
  ../src/DBHook/src/core/cppcall_diag.cpp
  ../src/DBHook/src/core/cppcall_owner.cpp
  ../src/DBHook/src/core/game_state.cpp
  ../src/DBHook/src/core/provider.cpp
  ../src/DBHook/src/core/log.cpp
  ../src/DBHook/src/core/process_util.cpp
  ../src/DBHook/src/guard/guard.cpp
  ../src/DBHook/src/plugin/mod_message.cpp
  ../src/DBHook/src/event/ui_subst.cpp
  ../src/DBHook/src/event/ui_events.cpp
  ../src/DBHook/src/event/seq_events.cpp
  ../src/DBHook/src/nav/nav_query.cpp
)

target_include_directories(dbh_tests PRIVATE
  ../src/DBHook/include
  ../src/DBHook/src
  ../src/DBHook/src/core
  ../src/DBHook/src/event
  ../src/DBHook/src/guard
  ../src/DBHook/src/lua
  ../src/DBHook/src/audio
  ../src/DBHook/src/runtime
  ../src/DBHook/src/plugin
  ../src/DBHook/src/nav
  ../src/DBHSDK/include
)

if(TARGET DBHSDK)
  target_link_libraries(dbh_tests PRIVATE DBHSDK)
else()
  message(FATAL_ERROR "dbh_tests requires the DBHSDK target.")
endif()

target_link_libraries(dbh_tests PRIVATE user32)
target_compile_definitions(dbh_tests PRIVATE WIN32_LEAN_AND_MEAN UNICODE _UNICODE)

set_target_properties(dbh_tests PROPERTIES
  CXX_STANDARD 17
  CXX_STANDARD_REQUIRED ON
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  # Match DBHook: guard.cpp's frame unwinder needs the frame pointer and the
  # non-volatile registers left alone. test_guard.cpp exercises the real
  # recovery path, so building the file the same way is required, not just
  # useful for keeping the two binaries comparable.
  set_source_files_properties(../src/DBHook/src/guard/guard.cpp PROPERTIES COMPILE_OPTIONS
    "-fno-omit-frame-pointer;-ffixed-rbx;-ffixed-rsi;-ffixed-rdi;-ffixed-r12;-ffixed-r13;-ffixed-r14;-ffixed-r15;-mgeneral-regs-only")
endif()

if(MINGW)
  target_link_options(dbh_tests PRIVATE -static -static-libgcc -static-libstdc++)
endif()

add_test(NAME dbh_tests COMMAND dbh_tests)
