# EmbedShaders.cmake — the built-in shaders, compiled into the engine at build time.
#
#   aura_embed_shaders(TARGET)
#       Generates the header each enabled backend includes, under
#       <build>/generated/include, from resources/shaders/{vulkan,webgpu}:
#         aura/Renderer/Vulkan/VkAura/EmbeddedSpirv.h  SPIR-V via AURA_GLSL_COMPILER
#         aura/Renderer/WebGPU/WgpuAura/EmbeddedWgsl.h WGSL source: the one form every browser and wgpu take
#       Editing or adding a shader regenerates its header on the next build;
#       nothing generated is committed.

set(_AURA_EMBED_SCRIPT "${CMAKE_CURRENT_LIST_DIR}/EmbedShaderHeader.cmake")

# Registers one generated header; INPUTS is what the script embeds.
function(_aura_embed_header KIND HEADER)
    cmake_parse_arguments(PARSE_ARGV 2 ARG "" "" "INPUTS")
    add_custom_command(
        OUTPUT  "${HEADER}"
        COMMAND "${CMAKE_COMMAND}" -DKIND=${KIND} "-DOUTPUT=${HEADER}" "-DINPUTS=${ARG_INPUTS}"
                -P "${_AURA_EMBED_SCRIPT}"
        DEPENDS ${ARG_INPUTS} "${_AURA_EMBED_SCRIPT}"
        COMMENT "Embedding ${KIND} shaders"
        VERBATIM
    )
    # Owned by the utility target alone; listing an output in two targets can duplicate its rule.
    set_property(TARGET aura3d_embedded_shaders APPEND PROPERTY SOURCES "${HEADER}")
endfunction()

function(aura_embed_shaders TARGET)
    set(_shaders "${PROJECT_SOURCE_DIR}/resources/shaders")
    # What the Vulkan shaders #include.
    file(GLOB _common CONFIGURE_DEPENDS "${_shaders}/common/*.glsl")
    set(_include "${CMAKE_CURRENT_BINARY_DIR}/generated/include")
    set(_renderer "${_include}/aura/Renderer")

    # Something for test targets to order themselves after; they include the headers too.
    add_custom_target(aura3d_embedded_shaders)
    add_dependencies(${TARGET} aura3d_embedded_shaders)
    target_include_directories(${TARGET} PUBLIC $<BUILD_INTERFACE:${_include}>)

    if(AURA_ENABLE_VULKAN)
        if(NOT AURA_GLSL_COMPILER)
            message(FATAL_ERROR
                "The Vulkan backend compiles its shaders at build time and needs glslc or glslangValidator. "
                "Install the Vulkan SDK (or shaderc/glslang), set AURA_GLSL_COMPILER, or pass "
                "-DAURA_ENABLE_VULKAN=OFF.")
        endif()

        file(GLOB _vulkan CONFIGURE_DEPENDS "${_shaders}/vulkan/*.vert" "${_shaders}/vulkan/*.frag")
        set(_spirv "")
        foreach(_shader IN LISTS _vulkan)
            get_filename_component(_name "${_shader}" NAME)
            set(_module "${CMAKE_CURRENT_BINARY_DIR}/generated/spirv/${_name}.spv")
            if(AURA_GLSL_COMPILER MATCHES "glslang")
                set(_compile "${AURA_GLSL_COMPILER}" -V "-I${_shaders}/common" "${_shader}" -o "${_module}")
            else()
                set(_compile "${AURA_GLSL_COMPILER}" "-I${_shaders}/common" "${_shader}" -o "${_module}")
            endif()
            add_custom_command(
                OUTPUT  "${_module}"
                COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated/spirv"
                COMMAND ${_compile}
                DEPENDS "${_shader}" ${_common}
                COMMENT "Compiling SPIR-V: ${_name}"
                VERBATIM
            )
            list(APPEND _spirv "${_module}")
        endforeach()
        _aura_embed_header(spirv "${_renderer}/Vulkan/VkAura/EmbeddedSpirv.h" INPUTS ${_spirv})
    endif()

    if(AURA_ENABLE_WEBGPU)
        file(GLOB _wgsl CONFIGURE_DEPENDS "${_shaders}/webgpu/*.wgsl")
        _aura_embed_header(wgsl "${_renderer}/WebGPU/WgpuAura/EmbeddedWgsl.h" INPUTS ${_wgsl})
    endif()
endfunction()
