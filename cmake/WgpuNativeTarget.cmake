#! The imported target wgpu_native::wgpu_native over one static library, with the system libraries it calls.
#!
#! Installed next to Aura3DConfig.cmake: Aura3D is a static library, so whoever links it links wgpu-native too and
#! rebuilds this target the way cmake/WgpuNative.cmake did.
function(aura3d_wgpu_native_target library)
    if(TARGET wgpu_native::wgpu_native)
        return()
    endif()
    if(ANDROID)
        set(_system android dl m)
    elseif(APPLE)
        set(_system "-framework Metal" "-framework QuartzCore" "-framework Foundation" "-framework CoreFoundation"
                    objc)
    elseif(WIN32)
        set(_system ws2_32 userenv ntdll)
    else()
        set(_system dl m pthread)
    endif()
    add_library(wgpu_native::wgpu_native UNKNOWN IMPORTED GLOBAL)
    set_target_properties(wgpu_native::wgpu_native PROPERTIES
        IMPORTED_LOCATION "${library}"
        INTERFACE_LINK_LIBRARIES "${_system}")
endfunction()
