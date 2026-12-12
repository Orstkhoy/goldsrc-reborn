# Converts a compiled .spv binary file into a C++20 header containing a
# constexpr std::uint32_t array (little-endian SPIR-V words).
# Usage: cmake -DINPUT_SPV=in.spv -DOUTPUT_HPP=out.hpp -DVAR_NAME=kVertSpv -P EmbedSpv.cmake

if(NOT DEFINED INPUT_SPV OR NOT DEFINED OUTPUT_HPP OR NOT DEFINED VAR_NAME)
    message(FATAL_ERROR "EmbedSpv.cmake requires INPUT_SPV, OUTPUT_HPP, and VAR_NAME")
endif()

file(READ "${INPUT_SPV}" HEX_DATA HEX)
string(LENGTH "${HEX_DATA}" HEX_LEN)

math(EXPR BYTE_LEN "${HEX_LEN} / 2")
if(BYTE_LEN EQUAL 0)
    message(FATAL_ERROR "SPIR-V binary '${INPUT_SPV}' is empty (0 bytes)")
endif()
math(EXPR REM "${BYTE_LEN} % 4")
if(NOT REM EQUAL 0)
    message(FATAL_ERROR "SPIR-V binary '${INPUT_SPV}' size (${BYTE_LEN}) is not a multiple of 4 bytes")
endif()

math(EXPR WORD_COUNT "${BYTE_LEN} / 4")

set(OUT_CONTENT "// Auto-generated from ${INPUT_SPV} — do not edit.\n")
string(APPEND OUT_CONTENT "#pragma once\n")
string(APPEND OUT_CONTENT "#include <array>\n")
string(APPEND OUT_CONTENT "#include <cstdint>\n\n")
string(APPEND OUT_CONTENT "namespace gsr::shaders {\n\n")
string(APPEND OUT_CONTENT "inline constexpr std::array<std::uint32_t, ${WORD_COUNT}> ${VAR_NAME} = {\n")

set(IDX 0)
set(COL 0)
set(WORDS_BLOCK "")
while(IDX LESS HEX_LEN)
    string(SUBSTRING "${HEX_DATA}" ${IDX} 2 B0)
    math(EXPR IDX1 "${IDX} + 2")
    string(SUBSTRING "${HEX_DATA}" ${IDX1} 2 B1)
    math(EXPR IDX2 "${IDX} + 4")
    string(SUBSTRING "${HEX_DATA}" ${IDX2} 2 B2)
    math(EXPR IDX3 "${IDX} + 6")
    string(SUBSTRING "${HEX_DATA}" ${IDX3} 2 B3)

    if(COL EQUAL 0)
        string(APPEND WORDS_BLOCK "    ")
    endif()
    string(APPEND WORDS_BLOCK "0x${B3}${B2}${B1}${B0}u, ")
    math(EXPR COL "${COL} + 1")
    if(COL EQUAL 8)
        string(APPEND WORDS_BLOCK "\n")
        set(COL 0)
    endif()

    math(EXPR IDX "${IDX} + 8")
endwhile()

if(NOT COL EQUAL 0)
    string(APPEND WORDS_BLOCK "\n")
endif()

string(APPEND OUT_CONTENT "${WORDS_BLOCK}};\n\n} // namespace gsr::shaders\n")
file(WRITE "${OUTPUT_HPP}" "${OUT_CONTENT}")
