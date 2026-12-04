# Offline tools that need the version database compiled in (C++).

add_executable(verify_anchors
  verify_anchors.cpp
  recon_named_anchors.cpp
)

if(TARGET DBHSDK)
  target_link_libraries(verify_anchors PRIVATE DBHSDK)
else()
  message(FATAL_ERROR "verify_anchors requires the DBHSDK target.")
endif()

set_target_properties(verify_anchors PROPERTIES
  CXX_STANDARD 17
  CXX_STANDARD_REQUIRED ON
)

if(MINGW)
  # Run outside the MinGW shell: no libgcc/libstdc++/libwinpthread runtime DLLs.
  target_link_options(verify_anchors PRIVATE -static -static-libgcc -static-libstdc++)
endif()
