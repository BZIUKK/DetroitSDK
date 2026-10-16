add_library(DBHSDK STATIC
  src/dbhsdk.cpp
  src/version_db.cpp
  src/sha256.cpp
  src/aob.cpp
)

target_include_directories(DBHSDK PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_compile_features(DBHSDK PUBLIC cxx_std_17)
