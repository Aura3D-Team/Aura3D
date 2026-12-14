# Shaders.cmake — WGSL in, one C++ header out: the only shader language of the engine and of the apps on it.
#
# WebGPU takes WGSL as it is. Vulkan takes SPIR-V, so each file is also translated at build time by naga, the compiler
# inside wgpu: both backends then read one source through one front end.
#   WGSL:  https://www.w3.org/TR/WGSL/
#   naga:  https://github.com/gfx-rs/wgpu/tree/trunk/naga
#
# Installed with the package, so the same function serves an app that uses Aura3D.
#
#   aura_add_shaders(TARGET [HEADER <path>] [NAMESPACE <ns>] [BACKENDS VULKAN|WEBGPU...] FILES <a.wgsl>...)
#       Gives TARGET a header, "<TARGET>Shaders.h" unless HEADER names another, with one constexpr aura3d::Shader per
#       file, called like it: glow.wgsl is `glow`. BACKENDS defaults to what Aura3D was built with; a Shader's other
#       half is then empty.
#
#       WGSL has no #include, so a line of its own saying
#           // #include "noise.wgsl"
#       is replaced by that file, looked for beside the one that names it; a second mention adds nothing. To every
#       other tool it is a comment.
#
#       The finished files stay in <build>/shaders/<TARGET>, one .wgsl and one .spv each, for aura3d::ShaderFile.
#
#   naga is looked for on PATH and in cargo's bin directory; without one, cargo builds AURA_NAGA_VERSION into the build
#   tree the first time a shader needs it. Set AURA_NAGA_EXECUTABLE to use another.

include_guard(GLOBAL)

set(AURA_NAGA_VERSION "31.0.1")
set(_AURA_SHADER_SCRIPTS "${CMAKE_CURRENT_LIST_DIR}")

# Sets OUT to the naga to run and OUT_DEPENDS to what a command running it depends on.
function(_aura_find_naga OUT OUT_DEPENDS)
    # A cached path outlives an uninstall, so it is looked up again once it no longer exists.
    if(AURA_NAGA_EXECUTABLE AND NOT EXISTS "${AURA_NAGA_EXECUTABLE}")
        unset(AURA_NAGA_EXECUTABLE CACHE)
    endif()
    # Host tools even when cross-compiling, hence NO_CMAKE_FIND_ROOT_PATH.
    find_program(AURA_NAGA_EXECUTABLE NAMES naga HINTS "$ENV{CARGO_HOME}/bin" "$ENV{HOME}/.cargo/bin"
        "$ENV{USERPROFILE}/.cargo/bin" NO_CMAKE_FIND_ROOT_PATH DOC "WGSL -> SPIR-V compiler (cargo install naga-cli)")
    if(AURA_NAGA_EXECUTABLE)
        get_property(_checked GLOBAL PROPERTY _AURA_NAGA_CHECKED)
        if(NOT _checked STREQUAL AURA_NAGA_EXECUTABLE)
            execute_process(COMMAND "${AURA_NAGA_EXECUTABLE}" --version OUTPUT_VARIABLE _version ERROR_QUIET
                OUTPUT_STRIP_TRAILING_WHITESPACE)
            # `var<immediate>` and binding arrays as the engine writes them are recent.
            string(REGEX MATCH "[0-9]+\\.[0-9.]+" _version "${_version}")
            if(_version VERSION_LESS AURA_NAGA_VERSION)
                message(FATAL_ERROR "${AURA_NAGA_EXECUTABLE} is naga ${_version}; Aura3D's shaders need "
                    "${AURA_NAGA_VERSION}. Update it with\n"
                    "    cargo install naga-cli --version ${AURA_NAGA_VERSION} --locked\n"
                    "or pass -DAURA_NAGA_EXECUTABLE=<path>.")
            endif()
            message(STATUS "Aura3D: shaders compiled by naga ${_version} (${AURA_NAGA_EXECUTABLE})")
            set_property(GLOBAL PROPERTY _AURA_NAGA_CHECKED "${AURA_NAGA_EXECUTABLE}")
        endif()
        set(${OUT} "${AURA_NAGA_EXECUTABLE}" PARENT_SCOPE)
        set(${OUT_DEPENDS} "" PARENT_SCOPE)
        return()
    endif()

    set(_root "${CMAKE_BINARY_DIR}/naga-${AURA_NAGA_VERSION}")
    set(_naga "${_root}/bin/naga")
    if(CMAKE_HOST_WIN32)
        string(APPEND _naga ".exe")
    endif()
    if(NOT TARGET aura3d_naga)
        find_program(AURA_CARGO_EXECUTABLE NAMES cargo HINTS "$ENV{CARGO_HOME}/bin" "$ENV{HOME}/.cargo/bin"
            "$ENV{USERPROFILE}/.cargo/bin" NO_CMAKE_FIND_ROOT_PATH DOC "Builds naga when there is none")
        if(NOT AURA_CARGO_EXECUTABLE)
            message(FATAL_ERROR
                "The Vulkan backend's shaders are compiled at build time by naga, which is not installed, and there is "
                "no cargo to build it with. Either install Rust (https://rustup.rs) and configure again, or pass "
                "-DAURA_NAGA_EXECUTABLE=<path>, or build without Vulkan: -DAURA_ENABLE_VULKAN=OFF.")
        endif()
        message(STATUS "Aura3D: no naga found; cargo builds naga-cli ${AURA_NAGA_VERSION} with the first shader")
        # Apart from the cross compiler's settings: naga runs on this machine.
        # https://doc.rust-lang.org/cargo/commands/cargo-install.html
        add_custom_command(
            OUTPUT "${_naga}"
            COMMAND "${CMAKE_COMMAND}" -E env --unset=CC --unset=CXX --unset=CFLAGS --unset=CXXFLAGS --unset=RUSTFLAGS
                    --unset=CARGO_BUILD_TARGET "${AURA_CARGO_EXECUTABLE}" install naga-cli
                    --version ${AURA_NAGA_VERSION} --locked --root "${_root}"
            COMMENT "Building naga-cli ${AURA_NAGA_VERSION} (WGSL -> SPIR-V)"
            USES_TERMINAL
            VERBATIM)
        # One target runs the rule, so shaders of several targets do not start it at once.
        add_custom_target(aura3d_naga DEPENDS "${_naga}")
    endif()
    set(${OUT} "${_naga}" PARENT_SCOPE)
    set(${OUT_DEPENDS} aura3d_naga PARENT_SCOPE)
endfunction()

function(aura_add_shaders TARGET)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "HEADER;NAMESPACE" "BACKENDS;FILES")
    if(NOT ARG_FILES OR ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "aura_add_shaders(${TARGET}): expected [HEADER h] [NAMESPACE n] [BACKENDS b...] FILES f...")
    endif()
    if(NOT ARG_HEADER)
        set(ARG_HEADER "${TARGET}Shaders.h")
    endif()
    if(NOT ARG_BACKENDS)
        get_target_property(_definitions Aura3D::Aura3D INTERFACE_COMPILE_DEFINITIONS)
        if("AURA_HAS_VULKAN" IN_LIST _definitions)
            list(APPEND ARG_BACKENDS VULKAN)
        endif()
        if("AURA_HAS_WEBGPU" IN_LIST _definitions)
            list(APPEND ARG_BACKENDS WEBGPU)
        endif()
    endif()

    set(_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders/${TARGET}")
    set(_include "${CMAKE_CURRENT_BINARY_DIR}/generated/include")
    set(_header "${_include}/${ARG_HEADER}")
    if("VULKAN" IN_LIST ARG_BACKENDS)
        _aura_find_naga(_naga _naga_depends)
    endif()

    set(_inputs "")
    set(_outputs "")
    foreach(_file IN LISTS ARG_FILES)
        cmake_path(ABSOLUTE_PATH _file BASE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" NORMALIZE)
        cmake_path(GET _file STEM LAST_ONLY _name)
        set(_wgsl "${_directory}/${_name}.wgsl")
        add_custom_command(
            OUTPUT "${_wgsl}"
            COMMAND "${CMAKE_COMMAND}" "-DINPUT=${_file}" "-DOUTPUT=${_wgsl}" -P
                    "${_AURA_SHADER_SCRIPTS}/ShaderIncludes.cmake"
            DEPENDS "${_file}" "${_AURA_SHADER_SCRIPTS}/ShaderIncludes.cmake"
            DEPFILE "${_wgsl}.d"
            COMMENT ""
            VERBATIM)
        list(APPEND _inputs "${_wgsl}")
        list(APPEND _outputs "${_wgsl}")
        if("VULKAN" IN_LIST ARG_BACKENDS)
            # keep-coordinate-space: naga would otherwise flip y, which the viewport does for every shader alike.
            # The capabilities are the two the engine's own shaders use past the standard.
            set(_spirv "${_directory}/${_name}.spv")
            add_custom_command(
                OUTPUT "${_spirv}"
                COMMAND "${_naga}" "${_wgsl}" "${_spirv}" --keep-coordinate-space --spirv-version 1.6
                        --capabilities immediates,texture_and_sampler_binding_array
                DEPENDS "${_wgsl}" ${_naga_depends}
                COMMENT "Compiling ${_name}.wgsl to SPIR-V"
                VERBATIM)
            list(APPEND _outputs "${_spirv}")
        endif()
    endforeach()

    add_custom_command(
        OUTPUT "${_header}"
        COMMAND "${CMAKE_COMMAND}" "-DINPUTS=${_inputs}" "-DOUTPUT=${_header}" "-DNAMESPACE=${ARG_NAMESPACE}"
                "-DBACKENDS=${ARG_BACKENDS}" -P "${_AURA_SHADER_SCRIPTS}/ShaderHeader.cmake"
        DEPENDS ${_outputs} "${_AURA_SHADER_SCRIPTS}/ShaderHeader.cmake"
        COMMENT "Embedding shaders: ${ARG_HEADER}"
        VERBATIM)

    # A target of its own, for another target that includes the header, or stages the files, to depend on.
    if(NOT TARGET ${TARGET}_shaders)
        add_custom_target(${TARGET}_shaders)
        add_dependencies(${TARGET} ${TARGET}_shaders)
        target_include_directories(${TARGET} PRIVATE "${_include}")
    endif()
    set_property(TARGET ${TARGET}_shaders APPEND PROPERTY SOURCES "${_header}")
    set_property(TARGET ${TARGET}_shaders APPEND PROPERTY AURA_SHADER_FILES ${_outputs})
endfunction()
