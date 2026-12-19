# Converts a compiled .dxil (DXBC container) binary file into a C++20 header
# containing a constexpr std::array<std::uint8_t, N>.
# Usage: cmake -DINPUT_DXIL=in.dxil -DOUTPUT_HPP=out.hpp -DVAR_NAME=kRtCanaryDxil -P EmbedDxil.cmake

if(NOT DEFINED INPUT_DXIL OR NOT DEFINED OUTPUT_HPP OR NOT DEFINED VAR_NAME)
    message(FATAL_ERROR "EmbedDxil.cmake requires INPUT_DXIL, OUTPUT_HPP, and VAR_NAME")
endif()

file(READ "${INPUT_DXIL}" HEX_DATA HEX)
string(LENGTH "${HEX_DATA}" HEX_LEN)

math(EXPR BYTE_LEN "${HEX_LEN} / 2")
if(BYTE_LEN LESS 4)
    message(FATAL_ERROR "DXIL binary '${INPUT_DXIL}' is too small (${BYTE_LEN} bytes)")
endif()

# Verify DXBC container magic ('DXBC' = 0x44 0x58 0x42 0x43)
string(SUBSTRING "${HEX_DATA}" 0 8 MAGIC_HEX)
string(TOLOWER "${MAGIC_HEX}" MAGIC_HEX_LOWER)
if(NOT MAGIC_HEX_LOWER STREQUAL "44584243")
    message(FATAL_ERROR "DXIL binary '${INPUT_DXIL}' does not start with DXBC magic (got 0x${MAGIC_HEX})")
endif()

string(REGEX REPLACE "([0-9a-fA-F][0-9a-fA-F])" "0x\\1u," BYTES_CSV "${HEX_DATA}")
string(REGEX REPLACE "((0x[0-9a-fA-F][0-9a-fA-F]u,){16})" "    \\1\n" BYTES_FORMATTED "${BYTES_CSV}")

set(OUT_CONTENT "// Auto-generated from ${INPUT_DXIL} — do not edit.\n")
string(APPEND OUT_CONTENT "#pragma once\n")
string(APPEND OUT_CONTENT "#include <array>\n")
string(APPEND OUT_CONTENT "#include <cstdint>\n\n")
string(APPEND OUT_CONTENT "namespace gsr::shaders {\n\n")
string(APPEND OUT_CONTENT "inline constexpr std::array<std::uint8_t, ${BYTE_LEN}> ${VAR_NAME} = {\n")
string(APPEND OUT_CONTENT "${BYTES_FORMATTED}\n")
string(APPEND OUT_CONTENT "};\n\n} // namespace gsr::shaders\n")

file(WRITE "${OUTPUT_HPP}" "${OUT_CONTENT}")
