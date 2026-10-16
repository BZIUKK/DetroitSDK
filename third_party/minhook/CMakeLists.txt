# MinHook (BSD-2-Clause), vendored as a static library.
# https://github.com/TsudaKageyu/minhook  — see LICENSE.txt / AUTHORS.txt.
#
# Only the x64 path is wired up (the target game is x64). The HDE length
# disassembler is compiled from the vendored source; nothing links to the
# upstream CMake project or downloads at configure time.

add_library(minhook STATIC
  src/buffer.c
  src/hook.c
  src/trampoline.c
  src/hde/hde64.c
)

target_include_directories(minhook PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
set_target_properties(minhook PROPERTIES
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
)

if(MSVC)
  target_compile_options(minhook PRIVATE /W3)
else()
  target_compile_options(minhook PRIVATE -w)
endif()
