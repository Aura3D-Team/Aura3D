# Assets.cmake — shader compilation and runtime asset staging for Aura3D.
#
# Provides:
#   aura_compile_shaders(TARGET INPUT_DIR OUTPUT_DIR)
#       Compiles every GLSL source in INPUT_DIR to SPIR-V in OUTPUT_DIR and
#       makes TARGET depend on the result.
#
#   aura_copy_assets(TARGET)
#       Stages resources/ and the app settings*.json next to TARGET's binary.

# A host tool even when cross-compiling, hence NO_CMAKE_FIND_ROOT_PATH. The NDK
# and vcpkg (shaderc/glslang ports) ship one outside PATH. A cached path
# outlives an SDK upgrade, so it is looked up again once it no longer exists.
if(AURA_GLSL_COMPILER AND NOT EXISTS "${AURA_GLSL_COMPILER}")
    unset(AURA_GLSL_COMPILER CACHE)
endif()
file(GLOB _aura_ndk_shader_tools LIST_DIRECTORIES true "${ANDROID_NDK}/shader-tools/*")
find_program(AURA_GLSL_COMPILER
    NAMES glslc glslangValidator glslang
    HINTS "$ENV{VULKAN_SDK}/bin" ${_aura_ndk_shader_tools}
          "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/shaderc"
          "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/shaderc"
          "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/glslang"
          "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/tools/glslang"
    NO_CMAKE_FIND_ROOT_PATH
    DOC "GLSL -> SPIR-V compiler for resources/shaders/vulkan"
)
unset(_aura_ndk_shader_tools)

# Compile all GLSL sources found in INPUT_DIR into SPIR-V (.spv) in OUTPUT_DIR.
#
# These are the loose copies an app can load at runtime; the engine's own
# modules are embedded by aura_embed_shaders() (cmake/EmbedShaders.cmake), so a
# missing compiler only skips this step.
function(aura_compile_shaders TARGET INPUT_DIR OUTPUT_DIR)
    if(NOT AURA_ENABLE_VULKAN)
        return() # only Vulkan reads SPIR-V
    endif()

    file(GLOB _aura_common_shaders CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/resources/shaders/common/*.glsl")
    file(GLOB _aura_shader_sources CONFIGURE_DEPENDS
        "${INPUT_DIR}/*.vert"
        "${INPUT_DIR}/*.frag"
        "${INPUT_DIR}/*.comp"
        "${INPUT_DIR}/*.geom"
    )

    if(NOT _aura_shader_sources)
        return()
    endif()

    if(NOT AURA_GLSL_COMPILER)
        message(WARNING
            "aura_compile_shaders: no glslc/glslangValidator found; "
            "skipping SPIR-V compilation for ${TARGET}.")
        return()
    endif()

    # Compile into a fixed build-tree directory rather than OUTPUT_DIR
    # directly: OUTPUT_DIR is typically derived from
    # $<TARGET_FILE_DIR:TARGET>, and add_custom_command's OUTPUT can't use a
    # generator expression that depends on TARGET itself — TARGET's link
    # step would depend (via ${TARGET}_shaders) on a command whose output
    # path depends on TARGET's own location, which CMake can't resolve
    # ("No target ..." at generate time). Stage into a plain path instead,
    # then copy next to the binary as a POST_BUILD step (generator
    # expressions on TARGET are fine there, same as aura_copy_assets below).
    set(_stage_dir "${CMAKE_CURRENT_BINARY_DIR}/spirv/${TARGET}")

    set(_aura_spv_outputs "")
    foreach(_shader IN LISTS _aura_shader_sources)
        get_filename_component(_shader_name "${_shader}" NAME)
        set(_spv "${_stage_dir}/${_shader_name}.spv")

        # The engine's shared #include files, as aura_embed_shaders() compiles them.
        set(_includes "-I${PROJECT_SOURCE_DIR}/resources/shaders/common")
        if(AURA_GLSL_COMPILER MATCHES "glslangValidator")
            set(_compile_cmd "${AURA_GLSL_COMPILER}" -V ${_includes} "${_shader}" -o "${_spv}")
        else()
            set(_compile_cmd "${AURA_GLSL_COMPILER}" ${_includes} "${_shader}" -o "${_spv}")
        endif()

        add_custom_command(
            OUTPUT  "${_spv}"
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${_stage_dir}"
            COMMAND ${_compile_cmd}
            DEPENDS "${_shader}" ${_aura_common_shaders}
            COMMENT "Compiling SPIR-V: ${_shader_name}"
            VERBATIM
        )
        list(APPEND _aura_spv_outputs "${_spv}")
    endforeach()

    # Staged by the shaders target itself, not after linking: a shader edit then reaches a running debug build's
    # hot reload without relinking the app, and unchanged files keep their timestamps.
    add_custom_target(${TARGET}_shaders
        COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different "${_stage_dir}" "${OUTPUT_DIR}"
        DEPENDS ${_aura_spv_outputs}
        COMMENT "Staging compiled SPIR-V for ${TARGET}"
        VERBATIM
    )
    add_dependencies(${TARGET} ${TARGET}_shaders)
endfunction()

# Stage runtime assets next to the target binary so the app can be run
# straight from the build tree.
function(aura_copy_assets TARGET)
    # Every build, changed files only, so shader hot reload sees edits and nothing else.
    add_custom_target(${TARGET}_resources
        COMMAND "${CMAKE_COMMAND}" -E copy_directory_if_different
                "${PROJECT_SOURCE_DIR}/resources"
                "$<TARGET_FILE_DIR:${TARGET}>/resources"
        COMMENT "Staging resources/ for ${TARGET}"
        VERBATIM
    )
    add_dependencies(${TARGET} ${TARGET}_resources)

    # settings.json, and any settings.<platform>.json beside it: the engine reads the one for the platform it runs on
    # over settings.json, so the others are staged and ignored.
    file(GLOB _settings CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/settings.json"
        "${CMAKE_CURRENT_SOURCE_DIR}/settings.*.json")

    foreach(_file IN LISTS _settings)
        get_filename_component(_name "${_file}" NAME)
        add_custom_command(TARGET ${TARGET} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "${_file}"
                    "$<TARGET_FILE_DIR:${TARGET}>/${_name}"
            COMMENT "Staging ${_name} for ${TARGET}"
            VERBATIM
        )
    endforeach()
endfunction()
