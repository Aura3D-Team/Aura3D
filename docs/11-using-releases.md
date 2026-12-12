# 11. Using a Release

This covers the other side of [10-platform-builds.md](10-platform-builds.md):
not building Aura3D itself, but consuming the prebuilt archives attached to a
[GitHub Release](https://github.com/Aura3D-Team/Aura3D/releases) in your own
project. If you're contributing to Aura3D itself, skip to
[Development environment](#development-environment) below instead.

Each release ships five archives — one per platform, from
`.github/workflows/release.yml`:

| Archive | Contents | What it is |
|---|---|---|
| `aura3d-vX.Y.Z-linux-x86_64.tar.gz` | `lib/libaura3d_linux_x86_64.a`, `lib/libwgpu_native_linux_x86_64.a`, `include/aura/*.h`, `lib/cmake/Aura3D/*` | A library to link into your own app |
| `aura3d-vX.Y.Z-windows-x86_64.zip` | `lib/aura3d_windows_amd64.lib`, `lib/libwgpu_native_windows_amd64.lib`, `include/aura/*.h`, `lib/cmake/Aura3D/*` | The Windows/MSVC equivalent of the Linux archive above |
| `aura3d-vX.Y.Z-macos-arm64.tar.gz` | `lib/libaura3d_macos_arm64.a`, `lib/libwgpu_native_macos_arm64.a`, `include/aura/*.h`, `lib/cmake/Aura3D/*` | The Apple Silicon equivalent |
| `aura3d-vX.Y.Z-android-arm64-v8a.tar.gz` | `lib/libaura3d_android_arm64_v8a.a`, `lib/libwgpu_native_android_arm64_v8a.a`, `include/aura/*.h`, `lib/cmake/Aura3D/*`, `examples/aura3d-sandbox-debug.apk` | A library to embed in your own Android app, plus a ready-to-install debug build of the Sandbox demo |
| `aura3d-vX.Y.Z-wasm.tar.gz` | `lib/libaura3d_wasm32.a`, `include/aura/*.h`, `lib/cmake/Aura3D/*`, `index.html`, `pkg/{Aura3D.js,Aura3D.wasm,settings.json,resources/}` | A library to link into your own Emscripten app, plus the compiled **Sandbox demo** ready to run in a browser |

On Linux, Windows, macOS, and Android, the platform-tagged `libaura3d_*.a`/`aura3d_*.lib` already has
`libwma`/`libink`'s object code merged into it (see the release workflow's
"Merge wma/ink into a self-contained static library" step) — you
don't need to separately obtain those two. `libwgpu_native_*` is
[wgpu-native](https://github.com/gfx-rs/wgpu-native), the WebGPU backend's
implementation; the CMake package links it for you. Vulkan stays an external
system dependency, since a driver isn't something you'd bundle.

## Linux

**Prerequisites to build against it**: a C++23 compiler, CMake, and the Vulkan
SDK (or `libvulkan-dev`). You do **not**
need `libwma`/`libink` installed separately; they're already inside the `.a`.

```bash
tar xzf aura3d-vX.Y.Z-linux-x86_64.tar.gz
```

```cmake
find_package(Aura3D REQUIRED PATHS /path/to/aura3d-linux-x86_64)
add_executable(MyGame main.cpp)
target_link_libraries(MyGame PRIVATE Aura3D::Aura3D)
```

The archive is built on glibc 2.27 for `x86-64-v2` CPUs with a static C++ runtime, and
links `libdl` and nothing else of the system. The static-runtime link flags travel in
the CMake package, so your app gets the same.

**To run** an app built this way (or a prebuilt binary someone hands you) the machine
needs glibc 2.27 or newer, and whatever display and GPU stack it already has: Aura3D
opens X11, Wayland, ALSA and Vulkan at run time. A missing Vulkan loader falls back to
WebGPU over Mesa's OpenGL, then to the software renderer; nothing fails before `main()`.

## Windows

**Prerequisites to build against it**: an MSVC C++23 toolchain (Visual Studio
2022 17.10+ or the Build Tools equivalent) and CMake. Same as Linux, you do
**not** need `libwma`/`libink` installed separately — they're already inside
`aura3d_windows_amd64.lib`.

```powershell
Expand-Archive aura3d-vX.Y.Z-windows-x86_64.zip -DestinationPath .
```

```cmake
find_package(Aura3D REQUIRED PATHS /path/to/aura3d-windows-x86_64)
add_executable(MyGame main.cpp)
target_link_libraries(MyGame PRIVATE Aura3D::Aura3D)
```

`Aura3D::Aura3D` (like the rest of the archive) was built with
`vulkan-headers`/`vulkan-loader` and `sdl3`/`glfw3` from vcpkg's
`x64-windows-static` triplet — matching your own app's runtime library
(`/MT` vs `/MD`) avoids a mismatched-CRT link error; the simplest way to get
that automatically is configuring your app with the same
`-DVCPKG_TARGET_TRIPLET=x64-windows-static` and vcpkg toolchain file.

**To run**: the machine needs a working Vulkan 1.3 driver + loader, or Direct3D 12
for the WebGPU backend it falls back to — ordinary GPU driver requirements,
nothing Aura3D-specific.

## Android

**Prerequisites**: the Android NDK (27+) and Gradle/CMake, same as building
Aura3D itself. The archive carries the same CMake package as the Linux and
Windows ones, so it is consumed the same way:

```cmake
find_package(Aura3D REQUIRED PATHS /path/to/aura3d-android-arm64-v8a)
add_library(mygame SHARED main.cpp)
target_link_libraries(mygame PRIVATE Aura3D::Aura3D)
```

`Aura3D::Aura3D` pulls in the Vulkan headers itself and opens Android's
`libvulkan.so` at run time, as on Linux: the NDK's stub exports no Vulkan 1.3
entry points at the API levels supported. The library ships with the OS on
Vulkan-capable devices, so nothing needs bundling. glm
does have to be reachable: it is header-only and appears in Aura3D's public
headers, so the config looks for `glm/glm.hpp` outside the NDK sysroot and any
host copy will do.

Match `ANDROID_STL=c++_shared` and `ANDROID_PLATFORM=android-29` (or newer)
in your own app's CMake configuration — this is what the released `.a` was
built with, and a mismatch here is an ABI break, not a warning.

**To run**: any device/emulator with Vulkan support (Android's Vulkan is
part of the OS image, not something a user installs separately). One older than
Vulkan 1.3 runs the WebGPU backend instead.

**Trying it without building anything first**: `examples/aura3d-sandbox-debug.apk`
is a debug build of the Sandbox demo, signed with Android's default debug
keystore, so it installs with no signing setup on your end:

```bash
adb install -r examples/aura3d-sandbox-debug.apk
adb shell am start -n com.aura3d.sandbox/.MainActivity
```

Useful for confirming Aura3D actually renders on your device before writing
any code against the library, and for reading its logs (see
[10-platform-builds.md](10-platform-builds.md#android)'s "Reading logs"
section) if it doesn't.

## WebAssembly

The WASM archive carries two things: a linkable `libaura3d_wasm32.a` built for
Emscripten (see [below](#building-your-own-wasm-app)), and the compiled
Sandbox demo — `apps/Sandbox/CMakeLists.txt` is what Emscripten compiles to
`pkg/Aura3D.js`/`.wasm`. To run the demo:

```bash
tar xzf aura3d-vX.Y.Z-wasm.tar.gz
cd aura3d-wasm
# serve this directory on localhost with the two headers below
```

then open it in a browser [with WebGPU](https://caniuse.com/webgpu). A browser
offers WebGPU only to pages from `https://` or `localhost`, and the server must
send the [COOP/COEP headers](10-platform-builds.md#the-server-must-send-coopcoep-headers),
which `python3 -m http.server` does not.

### Building your own WASM app

To build your own WASM app against Aura3D rather than run the bundled demo,
the archive's `lib/`, `include/` and `lib/cmake/Aura3D/` are consumed the same
way every other platform's are — configure with `emcmake` so the package
resolves against the Emscripten toolchain:

```cmake
find_package(Aura3D REQUIRED PATHS /path/to/aura3d-wasm)
add_executable(mygame main.cpp)
target_link_libraries(mygame PRIVATE Aura3D::Aura3D)
```

`libink`/`libwma` must be built with Emscripten and on `CMAKE_PREFIX_PATH`
too — they are `find_dependency()`d, not bundled. WebGPU needs no package; it
is a port Emscripten fetches. Your page has to
[hand the module a GPU device](10-platform-builds.md#the-page-must-request-the-gpu-device).

## Development environment

If you're building Aura3D itself (not just consuming a release), the
`arthurrl/vulkan-dev:lts` container used by CI and the release workflow —
with the Vulkan SDK, Emscripten, and Android NDK all preinstalled — is built
from [Aura3D-Team/qt_dev](https://github.com/Aura3D-Team/qt_dev):

```bash
git clone https://github.com/Aura3D-Team/qt_dev
cd qt_dev
python3 build_run.py --build --base --retry 2 --image_tag="base"
python3 build_run.py --build --retry 2 --image_tag="lts"
python3 build_run.py --run --image_tag="lts"
```

Inside the running container, `libink`/`libwma` are already built and
installed for every platform Aura3D targets, so
[01-getting-started.md](01-getting-started.md) works immediately with no
further setup.

Windows has no equivalent container — there's no Linux-container escape
hatch for an MSVC toolchain — so `libink`/`libwma` are built from source
with vcpkg on every Windows CI/release run instead; see
[10-platform-builds.md#windows](10-platform-builds.md#windows) for the same
steps done locally.
