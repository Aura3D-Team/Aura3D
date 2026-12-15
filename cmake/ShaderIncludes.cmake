# ShaderIncludes.cmake — script mode (cmake -P) behind aura_add_shaders(): one WGSL file with its includes in place.
#
#   -DINPUT=<file.wgsl>  -DOUTPUT=<file.wgsl>
#
# Writes OUTPUT.d beside it, the files it read in make's syntax, so editing an included one rebuilds its users:
# https://cmake.org/cmake/help/latest/command/add_custom_command.html#depfile

cmake_minimum_required(VERSION 3.25)

set(_seen "")
function(_aura_expand file out)
    if(NOT EXISTS "${file}")
        message(FATAL_ERROR "${INPUT}: cannot find the included ${file}")
    endif()
    list(APPEND _seen "${file}")
    cmake_path(GET file PARENT_PATH directory)
    file(READ "${file}" source)
    string(REPLACE "\r\n" "\n" source "\n${source}")
    while(source MATCHES "\n// #include \"([^\"\n]+)\"[^\n]*")
        set(line "${CMAKE_MATCH_0}")
        cmake_path(ABSOLUTE_PATH CMAKE_MATCH_1 BASE_DIRECTORY "${directory}" NORMALIZE OUTPUT_VARIABLE included)
        set(text "")
        if(NOT included IN_LIST _seen)
            _aura_expand("${included}" text)
            string(STRIP "${text}" text)
            string(PREPEND text "\n")
        endif()
        string(FIND "${source}" "${line}" at)
        string(LENGTH "${line}" length)
        math(EXPR after "${at} + ${length}")
        string(SUBSTRING "${source}" 0 ${at} before)
        string(SUBSTRING "${source}" ${after} -1 rest)
        set(source "${before}${text}${rest}")
    endwhile()
    set(_seen "${_seen}" PARENT_SCOPE)
    set(${out} "${source}" PARENT_SCOPE)
endfunction()

_aura_expand("${INPUT}" _text)
string(STRIP "${_text}" _text)
file(WRITE "${OUTPUT}" "${_text}\n")

list(TRANSFORM _seen REPLACE " " "\\\\ ")
list(JOIN _seen " " _seen)
string(REPLACE " " "\\ " _target "${OUTPUT}")
file(WRITE "${OUTPUT}.d" "${_target}: ${_seen}\n")
