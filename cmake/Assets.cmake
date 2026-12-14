# Assets.cmake — runtime asset staging for Aura3D.
#
#   aura_copy_assets(TARGET)
#       Stages resources/, the engine's compiled shaders and the app settings*.json next to TARGET's binary.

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

    # The engine's shaders are in the library already. These loose copies are what a debug build watches, so that an
    # edit under engine/shaders followed by `cmake --build . --target ${TARGET}_shader_files` shows in the running app.
    if(TARGET Aura3D_shaders)
        add_custom_target(${TARGET}_shader_files
            COMMAND "${CMAKE_COMMAND}" -E make_directory "$<TARGET_FILE_DIR:${TARGET}>/resources/shaders"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                    "$<TARGET_PROPERTY:Aura3D_shaders,AURA_SHADER_FILES>"
                    "$<TARGET_FILE_DIR:${TARGET}>/resources/shaders"
            COMMENT "Staging the engine's shaders for ${TARGET}"
            COMMAND_EXPAND_LISTS
            VERBATIM
        )
        add_dependencies(${TARGET}_shader_files Aura3D_shaders)
        add_dependencies(${TARGET} ${TARGET}_shader_files)
    endif()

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
