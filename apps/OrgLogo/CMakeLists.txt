# OrgLogo — procedurally generated, animated organization logo for the Aura3D engine.

add_executable(OrgLogo
    main.cpp
    LogoAssets.cpp
    StarField.cpp
)

target_link_libraries(OrgLogo
    PRIVATE
    Aura3D::Aura3D
)

# settings.json, resources/ and the engine's shaders, next to the binary.
aura_copy_assets(OrgLogo)
