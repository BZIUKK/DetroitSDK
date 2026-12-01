# DBHPluginFaultTest.dll — opt-in live test for the plugin-module crash guard.
#
# Not staged by the release workflow and not built unless
# DBH_BUILD_FAULT_TEST_PLUGIN=ON. It deliberately faults inside a frame callback.

add_library(DBHPluginFaultTest SHARED
  src/fault_plugin.cpp
)

target_include_directories(DBHPluginFaultTest PRIVATE
  "${CMAKE_SOURCE_DIR}/src/DBHook/include"
)

target_compile_definitions(DBHPluginFaultTest PRIVATE
  WIN32_LEAN_AND_MEAN
  UNICODE
  _UNICODE
)

if(MINGW)
  target_link_options(DBHPluginFaultTest PRIVATE -static -static-libgcc -static-libstdc++)
endif()

set_target_properties(DBHPluginFaultTest PROPERTIES PREFIX "")
