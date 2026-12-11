# EmbedShaderHeader.cmake — script mode (cmake -P) behind aura_embed_shaders().
#
#   -DKIND=spirv|wgsl  -DOUTPUT=<header>  "-DINPUTS=<file;...>"
#
# Symbols are the input file names with '.' -> '_': vk_batch.vert.spv -> vk_batch_vert
# (+ _len), wgpu_batch.wgsl -> wgpu_batch_wgsl.

cmake_minimum_required(VERSION 3.25)

# MSVC rejects a single string literal longer than this.
set(_max_literal 16000)

function(_aura_symbol path out)
    get_filename_component(name "${path}" NAME)
    string(REGEX REPLACE "\\.spv$" "" name "${name}")
    string(MAKE_C_IDENTIFIER "${name}" name)
    set(${out} "${name}" PARENT_SCOPE)
endfunction()

function(_aura_raw_string symbol content delimiter out)
    string(LENGTH "${content}" length)
    if(length GREATER _max_literal)
        message(FATAL_ERROR "${symbol}: ${length} bytes exceeds one string literal; split the source.")
    endif()
    string(FIND "${content}" ")${delimiter}\"" clash)
    if(NOT clash EQUAL -1)
        message(FATAL_ERROR "${symbol}: source contains the raw-string delimiter ')${delimiter}\"'.")
    endif()
    set(${out} "inline constexpr const char ${symbol}[] = R\"${delimiter}(${content})${delimiter}\";\n" PARENT_SCOPE)
endfunction()

function(_aura_byte_array symbol file out)
    file(READ "${file}" hex HEX)
    string(LENGTH "${hex}" digits)
    if(digits EQUAL 0)
        message(FATAL_ERROR "${symbol}: ${file} is empty.")
    endif()
    # Sixteen bytes per line keeps the generated header readable when debugging.
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," bytes "${hex}")
    string(REPEAT "0x..," 16 line)
    string(REGEX REPLACE "(${line})" "\\1\n    " bytes "${bytes}")
    string(CONCAT array "alignas(4) inline constexpr unsigned char ${symbol}[] = {\n    ${bytes}};\n"
                        "inline constexpr unsigned int ${symbol}_len = sizeof(${symbol});\n\n")
    set(${out} "${array}" PARENT_SCOPE)
endfunction()

set(header "// Generated from resources/shaders by cmake/EmbedShaderHeader.cmake. Do not edit.\n\n#pragma once\n\n")

if(KIND STREQUAL "spirv")
    string(APPEND header "namespace aura3d::vk\n{\n\n")
    foreach(input IN LISTS INPUTS)
        _aura_symbol("${input}" symbol)
        _aura_byte_array(${symbol} "${input}" array)
        string(APPEND header "${array}")
    endforeach()
    string(APPEND header "} // namespace aura3d::vk\n")
elseif(KIND STREQUAL "wgsl")
    string(APPEND header "namespace aura3d::webgpu\n{\n\n")
    foreach(input IN LISTS INPUTS)
        _aura_symbol("${input}" symbol)
        file(READ "${input}" source)
        string(REPLACE "\r\n" "\n" source "${source}")
        _aura_raw_string(${symbol} "${source}" aura_wgsl line)
        string(APPEND header "${line}\n")
    endforeach()
    string(APPEND header "} // namespace aura3d::webgpu\n")
else()
    message(FATAL_ERROR "EmbedShaderHeader.cmake: unknown KIND '${KIND}'.")
endif()

# Rewritten only on change, so an unrelated shader edit does not rebuild every includer.
set(staged "${OUTPUT}.tmp")
file(WRITE "${staged}" "${header}")
file(COPY_FILE "${staged}" "${OUTPUT}" ONLY_IF_DIFFERENT)
file(REMOVE "${staged}")
