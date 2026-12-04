add_executable(DBHLauncher
  src/main.cpp
)

target_compile_definitions(DBHLauncher PRIVATE
  WIN32_LEAN_AND_MEAN
  UNICODE
  _UNICODE
)

if(MINGW)
  # wmain entry point + no external libgcc/libstdc++ runtime.
  target_link_options(DBHLauncher PRIVATE -municode -static -static-libgcc -static-libstdc++)
endif()
