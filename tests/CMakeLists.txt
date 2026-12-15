# Aura3D automated test suite.
#
# Plain CTest executables with no external test framework (TestUtils.h),
# matching the engine's vendor-header-only dependency style. Each suite is
# a standalone binary that exits non-zero if any check failed.

set(AURA_TEST_ASSETS_DIR ${CMAKE_CURRENT_SOURCE_DIR}/assets)

# Unguarded, including the three debug-mode suites: AllocationTracker,
# BenchmarkStats and DebugMode are all compiled regardless of
# AURA_ENABLE_DEBUG_MODE (only the global allocation hooks and Engine's
# instance are gated), so these run in a default build too. The parts that
# genuinely need the hooks are skipped from inside test_allocation_tracker,
# which reports the skip rather than passing silently.
set(AURA_TEST_SUITES
    test_allocation_tracker
    test_asset_loader
    test_audio_clip_loader
    test_audio_engine
    test_audio_realtime
    test_benchmark_stats
    test_culling
    test_debug_mode_report
    test_font_atlas
    test_frame_contract
    test_golden
    test_gpu_renderer
    test_gltf
    test_handle_table
    test_image_loader
    test_mesh_loader
    test_renderer_factory
    test_runtime_safety
    test_settings
    test_shader_loader
    test_texture_sampling
)

if(AURA_ENABLE_CPU)
    list(APPEND AURA_TEST_SUITES test_cpu_raster) # links CPURenderer itself
endif()

# Guarded because AURA_ENABLE_UI=OFF leaves aura3d::ui out of the library
# entirely, and these are the only suites in the tree that link against it.
if(AURA_ENABLE_UI)
    list(APPEND AURA_TEST_SUITES
        test_aui_layout
        test_aui_clipboard
        test_aui_input
        test_aui_lifecycle
        test_aui_signal
        test_aui_text
        test_aui_paint
        test_aui_overlay
        test_aui_raster
        test_aui_window_decoration)
endif()

foreach(_aura_test_name IN LISTS AURA_TEST_SUITES)
    add_executable(${_aura_test_name} ${_aura_test_name}.cpp)

    target_link_libraries(${_aura_test_name} PRIVATE Aura3D::Aura3D)

    # An absolute, compile-time path straight into the source tree's
    # tests/assets/: avoids a configure-time file(COPY) of the golden assets
    # going stale relative to edits made without re-running cmake.
    target_compile_definitions(${_aura_test_name} PRIVATE
        AURA_TEST_ASSETS_DIR="${AURA_TEST_ASSETS_DIR}")

    add_test(NAME ${_aura_test_name} COMMAND ${_aura_test_name})
endforeach()

# Reads the window's own pixels back through Xlib, so only where X11 is there to link. It opens windows, so it only
# runs against a disposable X server named by AURA_TEST_DISPLAY (Xvfb) and reports skipped without one.
find_package(X11 QUIET)
if(AURA_ENABLE_UI AND X11_FOUND AND NOT CMAKE_CROSSCOMPILING AND NOT APPLE)
    add_executable(test_frame_conformance test_frame_conformance.cpp XlibWindow.cpp)
    target_link_libraries(test_frame_conformance PRIVATE Aura3D::Aura3D X11::X11)
    add_test(NAME test_frame_conformance COMMAND test_frame_conformance)
    # RESOURCE_LOCK: it reads its windows back from the X server, so no other test may open windows there meanwhile.
    # https://cmake.org/cmake/help/latest/prop_test/RESOURCE_LOCK.html
    set_tests_properties(test_frame_conformance PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77 RESOURCE_LOCK test_display)

    # The settings an engine applies while it runs; reads its window's title back through Xlib.
    add_executable(test_runtime_settings test_runtime_settings.cpp XlibWindow.cpp)
    target_link_libraries(test_runtime_settings PRIVATE Aura3D::Aura3D X11::X11)
    add_test(NAME test_runtime_settings COMMAND test_runtime_settings)
    set_tests_properties(test_runtime_settings PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77 RESOURCE_LOCK test_display)
endif()

# The GPU backends on a real device, under the API's own validation. Like test_frame_conformance it opens windows, so it
# runs only against AURA_TEST_DISPLAY (Xvfb) and reports skipped without one: there is no X server to name on Windows or
# macOS, where it would only skip.
if(NOT CMAKE_CROSSCOMPILING AND NOT WIN32 AND NOT APPLE AND (AURA_ENABLE_VULKAN OR AURA_ENABLE_WEBGPU))
    add_executable(test_gpu_backends test_gpu_backends.cpp)
    target_link_libraries(test_gpu_backends PRIVATE Aura3D::Aura3D)
    add_test(NAME test_gpu_backends COMMAND test_gpu_backends)
    set_tests_properties(test_gpu_backends PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77 RESOURCE_LOCK test_display)
endif()

# test_settings compares the committed schema and reference with what the engine generates.
target_compile_definitions(test_settings PRIVATE AURA_DOCS_DIR="${PROJECT_SOURCE_DIR}/docs")

if(NOT CMAKE_CROSSCOMPILING)
    # Rewrites docs/aura.schema.json and docs/settings-reference.md after a setting changes.
    add_executable(gen_settings_docs gen_settings_docs.cpp)
    target_link_libraries(gen_settings_docs PRIVATE Aura3D::Aura3D)
    add_custom_target(update-settings-docs
        COMMAND gen_settings_docs "${PROJECT_SOURCE_DIR}/docs"
        DEPENDS gen_settings_docs
        COMMENT "Regenerating the settings reference and schema"
        VERBATIM)
endif()

# The engine's own shaders as the library embeds them.
get_target_property(_aura_engine_dir Aura3D BINARY_DIR)
target_include_directories(test_shader_loader PRIVATE "${_aura_engine_dir}/generated/include")
if(TARGET Aura3D_shaders)
    add_dependencies(test_shader_loader Aura3D_shaders)
endif()

# Explicit benchmark executable; requires a display only when a backend is passed.
if(AURA_ENABLE_UI AND NOT CMAKE_CROSSCOMPILING)
    add_executable(benchmark_runtime benchmark_runtime.cpp)
    target_link_libraries(benchmark_runtime PRIVATE Aura3D::Aura3D)
    # The compute and pipeline checks' own shaders, through the same function an app uses.
    aura_add_shaders(benchmark_runtime
        HEADER BenchmarkShaders.h
        NAMESPACE test_shaders
        FILES shaders/depth.wgsl shaders/grid.wgsl shaders/invert.wgsl shaders/many.wgsl shaders/pipeline.wgsl
              shaders/shade.wgsl)
endif()
