add_executable(RedixelFpsBench main.cpp)
target_link_libraries(RedixelFpsBench PRIVATE Aura3D::Aura3D)
aura_copy_assets(RedixelFpsBench)
