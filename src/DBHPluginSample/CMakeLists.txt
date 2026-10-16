# DBHPluginSample.dll — a sample native plugin for DBHook (Phase 3).
#
# It only depends on the C ABI header; it links no SDK and knows no engine
# address. Copy the built DLL into a `plugins\` folder next to DBHook.dll.

add_library(DBHPluginSample SHARED
  src/sample_plugin.cpp
)

target_include_directories(DBHPluginSample PRIVATE
  "${CMAKE_SOURCE_DIR}/src/DBHook/include"
)

target_compile_definitions(DBHPluginSample PRIVATE
  WIN32_LEAN_AND_MEAN
  UNICODE
  _UNICODE
)

if(MINGW)
  target_link_options(DBHPluginSample PRIVATE -static -static-libgcc -static-libstdc++)
endif()

set_target_properties(DBHPluginSample PROPERTIES PREFIX "")
