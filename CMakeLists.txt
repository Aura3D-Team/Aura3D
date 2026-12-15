cmake_minimum_required(VERSION 4.3.3)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" AURA3D_VERSION_STRING LIMIT_COUNT 1)
string(STRIP "${AURA3D_VERSION_STRING}" AURA3D_VERSION_STRING)
# VERSION is Semantic Versioning, which may carry a pre-release part (1.0.0-rc.1); CMake's versions are numbers only, so
# project() gets the numbers and AURA3D_VERSION_STRING keeps the whole. https://semver.org/#spec-item-9
string(REGEX MATCH "^[0-9]+\\.[0-9]+\\.[0-9]+" AURA3D_VERSION "${AURA3D_VERSION_STRING}")
if(NOT AURA3D_VERSION)
    message(FATAL_ERROR "VERSION must start with MAJOR.MINOR.PATCH, not '${AURA3D_VERSION_STRING}'")
endif()
string(REPLACE "${AURA3D_VERSION}" "" AURA3D_PRERELEASE "${AURA3D_VERSION_STRING}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

project(Aura3D
    VERSION ${AURA3D_VERSION}
    DESCRIPTION "Aura3D Multi Backend Engine"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# No C++ modules here. Scanning for them costs time, and Emscripten's scanner does not see the headers of a port
# (webgpu.h). https://cmake.org/cmake/help/latest/manual/cmake-cxxmodules.7.html#scanning-control
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

include(GNUInstallDirs)

# NOTE: option() is option(<var> "<help>" [initial-value]). Passing the value
# where the help string belongs silently defaults the option to OFF, which
# previously disabled every renderer backend.
option(AURA_BUILD_SANDBOX   "Build the Sandbox demo application"   ON)
option(AURA_INSTALL_SANDBOX "Install the Sandbox demo application" OFF)
option(AURA_BUILD_ORGLOGO   "Build the OrgLogo demo application"   ON)
option(AURA_BUILD_UIDEMO    "Build the AuraUI widget-toolkit demo"  ON)
option(AURA_BUILD_TESTS     "Build the automated test suite"       OFF)

option(AURA_ENABLE_VULKAN "Compile the Vulkan backend"            ON)
option(AURA_ENABLE_WEBGPU "Compile the WebGPU backend (wgpu-native, or the browser's)" ON)
option(AURA_ENABLE_CPU    "Compile the software (CPU) backend"    ON)

option(AURA_ENABLE_UI     "Compile the retained AuraUI toolkit"   ON)

option(AURA_ENABLE_LTO      "Enable link-time optimization"       ON)

# OFF by default: a program built for distribution must not contain instructions its users' CPUs may lack, and
# -march=native on a newer machine ends in SIGILL on an older one. The linux-release preset turns it on for
# machine-local builds; AURA_CPU_LEVEL is the portable alternative.
option(AURA_NATIVE_OPTIMIZE "Tune codegen for the host CPU"       OFF)
# x86-64 microarchitecture level (x86-64-v2, x86-64-v3, ...); ignored with AURA_NATIVE_OPTIMIZE and on other
# architectures. Empty keeps the compiler's baseline.
set(AURA_CPU_LEVEL "" CACHE STRING "x86-64 microarchitecture level for Release builds (e.g. x86-64-v2)")

# Linux, GCC: ship libstdc++ and libgcc inside the program, so it does not need a newer GLIBCXX than the user's
# system has. PUBLIC link options, i.e. every executable that links Aura3D gets it. It does not lower the glibc
# floor: build in an old-glibc environment for that (ci/dist/Dockerfile).
option(AURA_STATIC_RUNTIME "Link libstdc++ and libgcc statically (Linux, GCC)" OFF)
# Comma-separated -fsanitize= list (thread, or address,undefined), for the linux-tsan / linux-asan presets. Empty: none.
set(AURA_SANITIZE "" CACHE STRING "Sanitizers to build with: thread, or address,undefined")
# Fuzz targets for the file loaders (tests/fuzz). With Clang they are libFuzzer binaries; with any other compiler they
# replay seeds and mutations of them, and CTest runs them briefly. Meant for a sanitizer build (linux-asan).
option(AURA_BUILD_FUZZERS "Build the loaders' fuzz targets" OFF)
# Linux: open libvulkan with dlopen() instead of linking it, so a machine without a Vulkan loader falls back to
# another backend instead of failing to start. Ignored on every other platform.
option(AURA_VULKAN_DYNAMIC_LOADER "Open libvulkan at run time (Linux, Android)" ON)

# Reports the CPU time drawMeshes() spends recording, averaged over 240 frames.
# OFF by default: it is a profiling aid, not something a normal run should pay
# a steady_clock read per frame for
option(AURA_PROFILE_DRAW_RECORDING "Instrument and log drawMeshes() recording time" OFF)

# Per-phase frame timing (wait/acquire/record/submit/present) from the render
# loop itself. OFF by default -- it costs two clock reads per phase per frame,
# which is material at several thousand FPS. See FrameProfiler.h: with this
# off the scopes expand to nothing, so there is no counter and no branch left
# in the build.
option(AURA_PROFILE_FRAME "Instrument and log per-phase frame timing" OFF)

# Benchmark/debug mode: CPU and GPU allocation tracking, per-frame sample
# capture and a JSON metrics report, for pipeline performance tests and for
# answering "did this change regress" in dev builds.
#
# OFF by default, and more emphatically so than the two profiling switches
# above: it replaces the global operator new/delete pair with a counting one,
# which is not something a shipping build should carry. Implies
# AURA_PROFILE_FRAME below -- the report's per-phase breakdown *is*
# FrameProfiler's output, so enabling one without the other would produce a
# report with an empty timing section.
option(AURA_ENABLE_DEBUG_MODE "Enable CPU/GPU allocation tracking and benchmark report generation" OFF)

# WASM (Emscripten) output. Only meaningful for the Sandbox target when
# EMSCRIPTEN; see apps/Sandbox/CMakeLists.txt for how these are consumed.
option(AURA_WASM_ASYNCIFY "Enable Emscripten Asyncify (needed if the app ever blocks synchronously; costs size/speed)" OFF)
set(AURA_WASM_OUTPUT_NAME "Aura3D" CACHE STRING "Base filename (no extension) for the WASM Sandbox build's pkg/ output")

include(cmake/PlatformSuffix.cmake)
aura3d_platform_suffix(AURA_PLATFORM_SUFFIX)
message(STATUS "Aura3D: installing as Aura3D_${AURA_PLATFORM_SUFFIX}")

include(cmake/Platform.cmake)
include(cmake/Dependencies.cmake)
include(cmake/Assets.cmake)
include(cmake/Shaders.cmake)

################################################################################
# Engine library
################################################################################

file(GLOB_RECURSE AURA_ENGINE_PRIVATE_SOURCES
    CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/src/*.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/src/*.c
)

file(GLOB_RECURSE AURA_ENGINE_ALL_HEADERS
    CONFIGURE_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/include/*.hpp
    ${CMAKE_CURRENT_SOURCE_DIR}/engine/include/*.h
)

# A game only ever touches aura3d::IRenderer (obtained from Engine or
# RendererFactory) plus the backend-agnostic Core/Renderer/Utils API never
# a concrete GpuRenderer/CPURenderer or the classes behind it (VulkanBackend,
# WebGpuBackend, VkDeviceManager, WgpuDevice, ...). Those per-backend directories are
# therefore split into their own, non-installed file set below: still compiled
# and still visible to IDEs, just never copied by `cmake --install`.
#
# WebGPU's exclusion carries extra weight: its headers include webgpu.h, which is
# a PRIVATE include directory. Installing them would hand a consumer headers it
# has no include path for.
set(AURA_ENGINE_BACKEND_DIR_REGEX "/engine/include/aura/Renderer/(Gpu|Vulkan|WebGPU|Software)/")

set(AURA_ENGINE_PUBLIC_HEADERS ${AURA_ENGINE_ALL_HEADERS})
list(FILTER AURA_ENGINE_PUBLIC_HEADERS EXCLUDE REGEX "${AURA_ENGINE_BACKEND_DIR_REGEX}")

set(AURA_ENGINE_BACKEND_HEADERS ${AURA_ENGINE_ALL_HEADERS})
list(FILTER AURA_ENGINE_BACKEND_HEADERS INCLUDE REGEX "${AURA_ENGINE_BACKEND_DIR_REGEX}")

# Backends are selected at configure time: drop the sources of any backend that
# is switched off so their API headers are never required.
if(NOT AURA_ENABLE_VULKAN)
    list(FILTER AURA_ENGINE_PRIVATE_SOURCES  EXCLUDE REGEX "/engine/src/Renderer/Vulkan/")
    list(FILTER AURA_ENGINE_BACKEND_HEADERS  EXCLUDE REGEX "/engine/include/aura/Renderer/Vulkan/")
endif()

if(NOT AURA_ENABLE_WEBGPU)
    list(FILTER AURA_ENGINE_PRIVATE_SOURCES  EXCLUDE REGEX "/engine/src/Renderer/WebGPU/")
    list(FILTER AURA_ENGINE_BACKEND_HEADERS  EXCLUDE REGEX "/engine/include/aura/Renderer/WebGPU/")
endif()

# What the two GPU backends share: with neither, nothing uses it.
if(NOT AURA_ENABLE_VULKAN AND NOT AURA_ENABLE_WEBGPU)
    list(FILTER AURA_ENGINE_PRIVATE_SOURCES  EXCLUDE REGEX "/engine/src/Renderer/Gpu/")
    list(FILTER AURA_ENGINE_BACKEND_HEADERS  EXCLUDE REGEX "/engine/include/aura/Renderer/Gpu/")
endif()

if(NOT AURA_ENABLE_CPU)
    list(FILTER AURA_ENGINE_PRIVATE_SOURCES  EXCLUDE REGEX "/engine/src/Renderer/Software/")
    list(FILTER AURA_ENGINE_BACKEND_HEADERS  EXCLUDE REGEX "/engine/include/aura/Renderer/Software/")
endif()

# The UI is a consumer of the renderer rather than a backend, so its headers are
# public and drop out of AURA_ENGINE_PUBLIC_HEADERS rather than the backend set.
if(NOT AURA_ENABLE_UI)
    list(FILTER AURA_ENGINE_PRIVATE_SOURCES EXCLUDE REGEX "/engine/src/UI/")
    list(FILTER AURA_ENGINE_PUBLIC_HEADERS  EXCLUDE REGEX "/engine/include/aura/UI/")
endif()

add_library(Aura3D STATIC)

add_library(Aura3D::Aura3D ALIAS Aura3D)

# One flat lib directory holds every platform's build, so the ABI tag is in the
# filename: libaura3d_linux_x86_64.a, libaura3d_wasm32.a, ... Lowercase to match
# ink/wma's own libink_*/libwma_* -- the target name (Aura3D::Aura3D) and the
# CMake package (find_package(Aura3D)) are unaffected; only the archive on disk
# changes case.
set_target_properties(Aura3D PROPERTIES OUTPUT_NAME "aura3d_${AURA_PLATFORM_SUFFIX}")

target_sources(Aura3D
    PRIVATE
    ${AURA_ENGINE_PRIVATE_SOURCES}
    PUBLIC
        FILE_SET public_headers
        TYPE HEADERS
        BASE_DIRS engine/include
        FILES ${AURA_ENGINE_PUBLIC_HEADERS}
    PRIVATE
        FILE_SET backend_headers
        TYPE HEADERS
        BASE_DIRS engine/include
        FILES ${AURA_ENGINE_BACKEND_HEADERS}
)

target_include_directories(Aura3D
    PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/engine/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
    # Third-party loaders: stb_image and tinyobjloader are header-only,
    # stb_vorbis is compiled below.
    ${CMAKE_CURRENT_SOURCE_DIR}/vendor/stb
    ${CMAKE_CURRENT_SOURCE_DIR}/vendor/tinyobj
)

################################################################################
# Ogg Vorbis decoding
#
# stb_vorbis is the one vendored stb library upstream ships as a .c rather than
# a header, so it is compiled as its own translation unit instead of being
# pulled into a #define ..._IMPLEMENTATION TU.
# AudioClipLoader.cpp includes it with STB_VORBIS_HEADER_ONLY for the
# declarations alone.
#
# The two defines are PRIVATE on the target rather than set in either file so
# that the compiled TU and the header-only include cannot disagree about which
# API exists:
#   NO_STDIO       - the engine reads the file itself (see readEntireFile), so
#                    only the in-memory entry point is ever called. Also keeps
#                    fopen out of the WASM and Android builds.
#   NO_PUSHDATA_API- the pull API is the one AudioClipLoader uses.
################################################################################

target_sources(Aura3D PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/vendor/stb/stb_vorbis.c)

target_compile_definitions(Aura3D PRIVATE
    STB_VORBIS_NO_STDIO
    STB_VORBIS_NO_PUSHDATA_API
)

# From VERSION, so aura.h cannot drift from it.
target_compile_definitions(Aura3D PUBLIC
    AURA_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    AURA_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    AURA_VERSION_PATCH=${PROJECT_VERSION_PATCH}
    AURA_VERSION_PRERELEASE="${AURA3D_PRERELEASE}"
)

# stb_vorbis is third-party C that does not build warning-clean under the
# engine's own flags; its warnings are not actionable here and would drown the
# ones that are.
set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/vendor/stb/stb_vorbis.c
    PROPERTIES COMPILE_OPTIONS
        "$<$<NOT:$<C_COMPILER_ID:MSVC>>:-w>$<$<C_COMPILER_ID:MSVC>:/w>"
)

target_link_libraries(Aura3D
    PUBLIC
    ink::ink
    wma::wma
    Threads::Threads
    glm::glm
)

if(EMSCRIPTEN)
    # Emscripten compiles with exceptions disabled by default,
    # which turns that internal catch into a fatal abort instead of a
    # graceful fallback. Actually emit and support C++ exception unwinding
    target_compile_options(Aura3D PUBLIC "-fexceptions")
    target_link_options(Aura3D PUBLIC "-fexceptions")

    # ink carries -pthread (see its src/CMakeLists.txt), so JobSystem's
    # ink::ThreadPool is real threads here. It is built lazily on the first
    # dispatch() -- on the main thread, which in a browser cannot block while a
    # worker spins up: a Worker only starts once the main thread returns to the
    # event loop, and dispatch() blocks on its band futures immediately after.
    # Pre-spawning the pool at startup is what keeps that first dispatch() from
    # deadlocking. Sized from the same navigator.hardwareConcurrency that
    # std::thread::hardware_concurrency() reports, and JobSystem only ever asks
    # for workerCount() - 1, so the pool is never exhausted.
    target_link_options(Aura3D PUBLIC
        "-sPTHREAD_POOL_SIZE=navigator.hardwareConcurrency")
endif()

################################################################################
# Backend wiring
#
# AURA_HAS_* drive RendererFactory's compile-time backend switch and must stay
# in sync with the source filtering above.
################################################################################

if(AURA_ENABLE_VULKAN)
    target_compile_definitions(Aura3D PUBLIC AURA_HAS_VULKAN)
    # Android as well: its libvulkan exports what the NDK's API level knows, which at the levels supported here stops
    # short of the Vulkan 1.2 and 1.3 entry points the backend calls (vkCmdBeginRendering, vkQueueSubmit2...).
    if(AURA_VULKAN_DYNAMIC_LOADER AND CMAKE_SYSTEM_NAME MATCHES "^(Linux|Android)$")
        # VK_NO_PROTOTYPES: the entry points are the pointers in VkLoader.h, so a call missing from VkSymbols.inc
        # fails to compile rather than quietly pulling libvulkan back in. PRIVATE: consumers of the public headers
        # keep the prototypes, and link nothing they do not call.
        target_compile_definitions(Aura3D PRIVATE AURA_VULKAN_DYNAMIC_LOADER VK_NO_PROTOTYPES)
        target_link_libraries(Aura3D PUBLIC Vulkan::Headers ${CMAKE_DL_LIBS})
    else()
        target_link_libraries(Aura3D PUBLIC Vulkan::Vulkan)
    endif()
    target_include_directories(Aura3D PUBLIC $<BUILD_INTERFACE:${AURA_VMA_INCLUDE_DIR}>)
endif()

if(AURA_ENABLE_WEBGPU)
    target_compile_definitions(Aura3D PUBLIC AURA_HAS_WEBGPU)
    if(EMSCRIPTEN)
        # webgpu.h and the glue to the browser's WebGPU, which Emscripten fetches itself. A port has to be named at the
        # final link as well, so that part is PUBLIC.
        # https://emscripten.org/docs/compiling/Building-Projects.html#emscripten-ports
        target_compile_options(Aura3D PRIVATE "--use-port=emdawnwebgpu")
        target_link_options(Aura3D PUBLIC "--use-port=emdawnwebgpu")
    else()
        target_include_directories(Aura3D PRIVATE "${AURA_WGPU_INCLUDE_DIR}")
        target_link_libraries(Aura3D PUBLIC wgpu_native::wgpu_native)
    endif()
endif()

if(AURA_ENABLE_CPU)
    target_compile_definitions(Aura3D PUBLIC AURA_HAS_CPU)
endif()

# The engine's own shaders: one WGSL source in engine/shaders, and per GPU backend a root file that includes it.
if(AURA_ENABLE_VULKAN)
    aura_add_shaders(Aura3D
        HEADER aura/Renderer/Vulkan/VkAura/VulkanShaders.h
        NAMESPACE aura3d::vk
        BACKENDS VULKAN
        FILES engine/shaders/scene_vulkan.wgsl engine/shaders/batch_vulkan.wgsl)
endif()
if(AURA_ENABLE_WEBGPU)
    aura_add_shaders(Aura3D
        HEADER aura/Renderer/WebGPU/WgpuAura/WebGpuShaders.h
        NAMESPACE aura3d::webgpu
        BACKENDS WEBGPU
        FILES engine/shaders/scene_webgpu.wgsl engine/shaders/batch_webgpu.wgsl engine/shaders/mipmap.wgsl)
endif()

# PUBLIC so an application can guard its UI code on the same switch that decided
# whether the module is in the library at all.
if(AURA_ENABLE_UI)
    target_compile_definitions(Aura3D PUBLIC AURA_HAS_UI)
endif()

# PUBLIC for the same reason as AURA_PROFILE_FRAME below: DebugMode.h and
# AllocationTracker.h are public headers whose class layouts do not change with
# the switch, but Engine::debugMode() returns null without it, and the global
# operator new/delete hooks only exist with it. A consumer that disagreed with
# the library about the macro would read a null subsystem as a bug.
#
# The `set()` (a normal variable shadowing the cache entry) is what makes debug
# mode imply frame profiling: it is read by the if() immediately below, and
# leaves the user's own -DAURA_PROFILE_FRAME cache value untouched.
if(AURA_ENABLE_DEBUG_MODE)
    target_compile_definitions(Aura3D PUBLIC AURA_ENABLE_DEBUG_MODE)
    set(AURA_PROFILE_FRAME ON)
    message(STATUS "Aura3D: debug/benchmark mode ON (implies AURA_PROFILE_FRAME)")
endif()

# PUBLIC: FrameProfiler.h is a public header, so the macro must agree between
# the library's own translation units and any consumer that includes it
if(AURA_PROFILE_FRAME)
    target_compile_definitions(Aura3D PUBLIC AURA_PROFILE_FRAME)
endif()

################################################################################
# Optimization
################################################################################

if(AURA_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT AURA_IPO_SUPPORTED OUTPUT AURA_IPO_ERROR)
    if(AURA_IPO_SUPPORTED)
        set_property(TARGET Aura3D PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
    else()
        message(STATUS "Aura3D: LTO unavailable (${AURA_IPO_ERROR})")
    endif()
endif()

if(AURA_NATIVE_OPTIMIZE AND NOT EMSCRIPTEN AND NOT ANDROID)
    include(CheckCXXCompilerFlag)
    check_cxx_compiler_flag("-march=native" AURA_HAS_MARCH_NATIVE)
    if(AURA_HAS_MARCH_NATIVE)
        target_compile_options(Aura3D PRIVATE -march=native)
    endif()
elseif(AURA_CPU_LEVEL AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$" AND NOT EMSCRIPTEN AND NOT ANDROID)
    target_compile_options(Aura3D PRIVATE $<$<CONFIG:Release>:-march=${AURA_CPU_LEVEL}>)
endif()

if(AURA_STATIC_RUNTIME AND CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    target_link_options(Aura3D PUBLIC -static-libstdc++ -static-libgcc)
endif()

################################################################################
# Sanitizers
################################################################################

# PUBLIC: the runtime must be linked into every executable that links Aura3D, and a race between the engine and the
# app's own threads is only seen when both are instrumented. "thread" cannot be combined with "address".
# https://gcc.gnu.org/onlinedocs/gcc/Instrumentation-Options.html#index-fsanitize_003dthread
# https://clang.llvm.org/docs/ThreadSanitizer.html
if(AURA_SANITIZE)
    if(EMSCRIPTEN OR ANDROID OR MSVC)
        message(FATAL_ERROR "AURA_SANITIZE is for desktop GCC/Clang builds")
    endif()
    if(AURA_SANITIZE MATCHES "thread" AND AURA_SANITIZE MATCHES "address")
        message(FATAL_ERROR "AURA_SANITIZE: thread and address cannot be combined")
    endif()
    if(AURA_STATIC_RUNTIME)
        message(FATAL_ERROR "AURA_SANITIZE needs the shared runtime: turn AURA_STATIC_RUNTIME off")
    endif()
    target_compile_options(Aura3D PUBLIC -fsanitize=${AURA_SANITIZE} -fno-omit-frame-pointer)
    target_link_options(Aura3D PUBLIC -fsanitize=${AURA_SANITIZE})
endif()

################################################################################
# Docs
################################################################################

# Not a build input: lists docs/ in the IDE project tree.
file(GLOB AURA3D_DOC_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/docs/*.md")
add_custom_target(aura3d_docs SOURCES ${AURA3D_DOC_FILES} README.md CHANGELOG.md)

################################################################################
# Sandbox
################################################################################

if(AURA_BUILD_SANDBOX)
    add_subdirectory(apps/Sandbox)
    # A desktop Vulkan benchmark: run() must return to write its report.
    if(AURA_ENABLE_VULKAN AND NOT EMSCRIPTEN AND NOT ANDROID AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
        add_subdirectory(apps/Bench)
    endif()
endif()

if(AURA_BUILD_ORGLOGO)
    add_subdirectory(apps/OrgLogo)
endif()

# The AuraUI demo is the widget toolkit's worked example, so it is only
# meaningful with the UI compiled in.
if(AURA_BUILD_UIDEMO AND AURA_ENABLE_UI)
    add_subdirectory(apps/AuraUIDemo)
endif()


################################################################################
# Tests
################################################################################

if(AURA_BUILD_TESTS OR AURA_BUILD_FUZZERS)
    enable_testing()
endif()
if(AURA_BUILD_TESTS)
    add_subdirectory(tests)
endif()
if(AURA_BUILD_FUZZERS)
    add_subdirectory(tests/fuzz)
endif()

include(cmake/Install.cmake)
