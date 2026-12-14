# WgpuNative.cmake — the WebGPU implementation behind AURA_ENABLE_WEBGPU everywhere but the web.
#
# wgpu-native is Rust, so it is used as the static library its project releases for every platform, pinned by hash:
#   https://github.com/gfx-rs/wgpu-native/releases
#
# Building without a network, or with one's own build of it:
#   -DFETCHCONTENT_SOURCE_DIR_WGPU_NATIVE=<unpacked release>      (include/webgpu/*.h, lib/)
#   https://cmake.org/cmake/help/latest/module/FetchContent.html#variable:FETCHCONTENT_SOURCE_DIR_%3CuppercaseName%3E
#
# Provides wgpu_native::wgpu_native, and AURA_WGPU_LIBRARY for cmake/Install.cmake.

include(FetchContent)
include("${CMAKE_CURRENT_LIST_DIR}/WgpuNativeTarget.cmake")

# Taking a new version: copy the hashes ("digest") from
# https://api.github.com/repos/gfx-rs/wgpu-native/releases/tags/<version>
set(_wgpu_version v29.0.1.1)
set(_wgpu_sha256_android_aarch64       721741f1b05a20c1738166bedf7a5efb2ba4b382da689526d3fc33de22bdd573)
set(_wgpu_sha256_android_armv7         f9d76c77b3fda3f7121476884eb16ec067f7dada83276298a3cc8bf6a8403d60)
set(_wgpu_sha256_android_i686          593b94875bc4fcc1506ea0b6714dd12b96b7c852921caa63f45eb61517793312)
set(_wgpu_sha256_android_x86_64        ef16fc0644bf0e308a39ac4516742da8e22d8c201d3a542cc5baf533d272c491)
set(_wgpu_sha256_ios_aarch64           e36c9913b9e5095a530fa9121c50b16a4e3dd020e1eebf601f2f47ce24d56941)
set(_wgpu_sha256_ios_aarch64_simulator 750e706765bef3744313745194774d095c916fc21d2a0e7d4d7b0bc4d0c92789)
set(_wgpu_sha256_ios_x86_64_simulator  94f67e1b268e8dd31b8e59b32f211ac469f09ed7950fceee52bd84f0623da3d9)
set(_wgpu_sha256_linux_aarch64         015fcdf1dbae82e614a783cc38017e5399ae0927a889fe9b69c9b664bc61b47a)
set(_wgpu_sha256_linux_x86_64          95a4d90c071005a98d03eab348beaa6b07e16eb00d1dcdb9f8348f75eb97ec5a)
set(_wgpu_sha256_macos_aarch64         a5797a37b1adf720bcd5dcffb291edbbd5b7b14be0a3874c28e6393a655a7a3e)
set(_wgpu_sha256_macos_x86_64          8e2f7378548ddd0e2cf21e7d864dda46e953f0af724855a33778b85ead206d41)
set(_wgpu_sha256_windows_aarch64_msvc  4a876421a8c1e5fe72f849b3722214280fe485cb1c56f77f8b0c82414be5b29f)
set(_wgpu_sha256_windows_x86_64_msvc   7e67d7445c42aeb85e30f88930fd8d7d83ee769e3390aeb1ada75ebf3cf78132)
set(_wgpu_sha256_windows_x86_64_gnu    d471e3614733c1d4ddd61bfd19868356477d0d37bf531bf8c6cb64a7f579bd2a)

# The release's name for the target platform.
if(APPLE AND CMAKE_OSX_ARCHITECTURES)
    list(GET CMAKE_OSX_ARCHITECTURES 0 _wgpu_arch)
elseif(ANDROID)
    set(_wgpu_arch "${CMAKE_ANDROID_ARCH_ABI}")
else()
    set(_wgpu_arch "${CMAKE_SYSTEM_PROCESSOR}")
endif()
string(TOLOWER "${_wgpu_arch}" _wgpu_arch)
string(REGEX REPLACE "^(arm64|arm64-v8a)$" "aarch64" _wgpu_arch "${_wgpu_arch}")
string(REGEX REPLACE "^(amd64|x64)$" "x86_64" _wgpu_arch "${_wgpu_arch}")
string(REGEX REPLACE "^armeabi-v7a$" "armv7" _wgpu_arch "${_wgpu_arch}")
string(REGEX REPLACE "^x86$" "i686" _wgpu_arch "${_wgpu_arch}")

set(_wgpu_static_name libwgpu_native.a)
if(ANDROID)
    set(_wgpu_platform android-${_wgpu_arch})
elseif(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    set(_wgpu_platform ios-${_wgpu_arch})
    if(CMAKE_OSX_SYSROOT MATCHES "[Ss]imulator")
        string(APPEND _wgpu_platform -simulator)
    endif()
elseif(APPLE)
    set(_wgpu_platform macos-${_wgpu_arch})
elseif(WIN32 AND MINGW)
    set(_wgpu_platform windows-${_wgpu_arch}-gnu)
elseif(WIN32)
    set(_wgpu_platform windows-${_wgpu_arch}-msvc)
    set(_wgpu_static_name wgpu_native.lib)
else()
    set(_wgpu_platform linux-${_wgpu_arch})
endif()
string(REPLACE "-" "_" _wgpu_hash "_wgpu_sha256_${_wgpu_platform}")

if(FETCHCONTENT_SOURCE_DIR_WGPU_NATIVE)
    FetchContent_Declare(wgpu_native URL "unused")
elseif(DEFINED ${_wgpu_hash})
    FetchContent_Declare(wgpu_native
        URL "https://github.com/gfx-rs/wgpu-native/releases/download/${_wgpu_version}/wgpu-${_wgpu_platform}-release.zip"
        URL_HASH SHA256=${${_wgpu_hash}})
else()
    message(FATAL_ERROR
        "wgpu-native ${_wgpu_version} is not released for ${_wgpu_platform}. Build it and pass "
        "-DFETCHCONTENT_SOURCE_DIR_WGPU_NATIVE=<its directory>, or pass -DAURA_ENABLE_WEBGPU=OFF.")
endif()
FetchContent_MakeAvailable(wgpu_native)

set(AURA_WGPU_LIBRARY "${wgpu_native_SOURCE_DIR}/lib/${_wgpu_static_name}")
if(NOT EXISTS "${AURA_WGPU_LIBRARY}" OR NOT EXISTS "${wgpu_native_SOURCE_DIR}/include/webgpu/webgpu.h")
    message(FATAL_ERROR "${wgpu_native_SOURCE_DIR} is not an unpacked wgpu-native release: it needs "
                        "include/webgpu/webgpu.h and lib/${_wgpu_static_name}.")
endif()
aura3d_wgpu_native_target("${AURA_WGPU_LIBRARY}")
set(AURA_WGPU_INCLUDE_DIR "${wgpu_native_SOURCE_DIR}/include")
