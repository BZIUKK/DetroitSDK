# Builds as DXGI_Helper.dll — a drop-in proxy for the game's own helper.
add_library(DBHProxy SHARED
  src/dxgi_helper_proxy.cpp
)

target_compile_definitions(DBHProxy PRIVATE
  WIN32_LEAN_AND_MEAN
  UNICODE
  _UNICODE
)

if(MINGW)
  target_link_options(DBHProxy PRIVATE -static -static-libgcc -static-libstdc++)
endif()

set_target_properties(DBHProxy PROPERTIES
  PREFIX ""
  OUTPUT_NAME "DXGI_Helper"
)
