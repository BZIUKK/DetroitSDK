# Embed a Lua source file as a C++ raw-string constant.
#
# Usage:
#   cmake -DINPUT=path\to\source.lua -DOUTPUT=path\to\generated.h \
#         -DSYMBOL=kSomeSrc -P tools/embed_lua.cmake
#
# The generated header is a plain `inline constexpr char SYMBOL[]` with a
# raw-string literal, so the Lua source keeps its formatting and comments and
# needs no escaping. The delimiter is fixed and checked: a source containing
# `)DBHLUA"` would terminate the literal early.

foreach(var INPUT OUTPUT SYMBOL)
  if(NOT DEFINED ${var} OR "${${var}}" STREQUAL "")
    message(FATAL_ERROR "embed_lua.cmake: ${var} is not set")
  endif()
endforeach()

file(READ "${INPUT}" content)
if(NOT content MATCHES "\n$")
  string(APPEND content "\n")
endif()
if(content MATCHES "\\)DBHLUA\"")
  message(FATAL_ERROR "embed_lua.cmake: ${INPUT} contains the raw-string delimiter )DBHLUA\"")
endif()

get_filename_component(out_dir "${OUTPUT}" DIRECTORY)
file(MAKE_DIRECTORY "${out_dir}")
get_filename_component(input_name "${INPUT}" NAME)
file(WRITE "${OUTPUT}"
  "// Generated from ${input_name} by tools/embed_lua.cmake. Do not edit.\n"
  "#pragma once\n"
  "inline constexpr char ${SYMBOL}[] = R\"DBHLUA(\n"
  "${content}"
  ")DBHLUA\";\n")
