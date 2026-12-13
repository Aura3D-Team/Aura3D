# Aura3D

A modular C++23 2D/3D rendering engine with three interchangeable graphics
backends — **Vulkan**, **WebGPU**, and a **CPU software rasterizer** — behind
one interface. Switch backends by editing `settings.json`; your game code
never changes.

Aura3D builds as a static library you link into your own executable. It owns
windowing, input, the render loop, and GPU resource management; you write
game logic on top of `aura3d::IRenderer` and the small set of helpers layered
over it (`Camera`, `Material`, `aura3d::ui`, ...).

---

## Why three backends

- **Vulkan** — the primary desktop/Android path, on Vulkan 1.3: dynamic
  rendering, timeline semaphores, synchronization2, one bindless texture table,
  commands recorded on every core.
- **WebGPU** — everywhere else: Metal on macOS and iOS, the browser's own
  WebGPU on the web, and Direct3D 12, Vulkan or OpenGL where a desktop or phone
  cannot run the Vulkan backend. Native builds use
  [wgpu-native](https://github.com/gfx-rs/wgpu-native), fetched by CMake.
- **CPU (software)** — a real triangle rasterizer (perspective-correct
  interpolation, depth testing, Gouraud shading) with no GPU dependency at
  all. Useful for headless testing, low-end targets, or simply understanding
  what the GPU is doing.

All three implement the same `aura3d::IRenderer` interface, so a scene
written once renders identically (mesh, material, camera, lighting, 2D
overlay, text) on whichever backend `settings.json` selects.

---

## Quick start

```cpp
#include "aura/Aura3D.h"

using namespace aura3d;

int main()
{
    Engine engine("settings.json");
    IRenderer &r = engine.renderer();

    const MeshHandle cube = r.createMesh(MeshLoader::createCube());
    const MaterialHandle orange = r.createMaterial({.tint = {1.0f, 0.5f, 0.1f, 1.0f}});

    Camera camera = Camera::perspective({.fovDeg = 60.0f});
    camera.setPosition({2.0f, 2.0f, 3.0f});
    camera.lookAt({0.0f, 0.0f, 0.0f});

    r.run([&](const Frame &frame) {
        if (frame.resized)
            camera.setAspect(frame.aspect());
        if (!r.beginRenderPass())
            return;
        r.setCamera(camera);
        r.drawMesh(cube, orange, glm::rotate(glm::mat4{1.0f}, static_cast<float>(frame.time), {0.0f, 1.0f, 0.0f}));
        r.endRenderPass();
    });
}
```

That's a complete, runnable program. For a camera, lighting, input, and a
full scene, start with **[docs/01-getting-started.md](docs/01-getting-started.md)**.

---

## Documentation

The [`docs/`](docs/) folder is a tutorial series that walks through every
feature Aura3D has, in the order you'd actually reach for them building a
game:

| # | Doc | Covers |
|---|-----|--------|
| 1 | [Getting Started](docs/01-getting-started.md) | Build, run, first window |
| 2 | [Project Configuration](docs/02-project-configuration.md) | Full `settings.json` reference |
| 3 | [Engine & Renderer](docs/03-engine-and-renderer.md) | `Engine`, `IRenderer`, backend switching, the run loop |
| 4 | [Camera](docs/04-camera.md) | Perspective/ortho projections, target vs. free-look |
| 5 | [Meshes, Materials & Textures](docs/05-meshes-materials-textures.md) | Loading OBJ/images, `Material` |
| 6 | [Lighting](docs/06-lighting.md) | The directional light model |
| 7 | [2D Rendering & Text](docs/07-2d-rendering-and-text.md) | `drawBatch` and text |
| 8 | [Input](docs/08-input.md) | Keyboard/mouse contexts and bindings |
| 9 | [Building a Game](docs/09-building-a-game.md) | Capstone: a small playable scene from scratch |
| 10 | [Platform Builds](docs/10-platform-builds.md) | Linux, Windows, Android, WebAssembly |
| 11 | [Using a Release](docs/11-using-releases.md) | Consuming prebuilt release archives; building the dev container |
| 12 | [Audio](docs/12-audio.md) | `AudioEngine`: clips, one-shots, looping music, 3D positional sound |
| 13 | [Debug & Benchmark Mode](docs/13-debug-benchmark-mode.md) | CPU/GPU allocation tracking, per-phase frame timing, the JSON metrics report |
| 14 | [AuraUI — The Widget Toolkit](docs/14-auraui-toolkit.md) | Widget tree, flex/grid layout, shaped text, signals, animation, accessibility |
| 16 | [Your Own Shaders](docs/16-custom-pipelines.md) | `createPipeline()`, `drawPipeline()`, depth-map targets |
| 17 | [Shadows and Post-Processing](docs/17-shadows-and-post-processing.md) | Built from your own shaders; references |

---

## Building

```bash
cmake --preset linux-release
cmake --build --preset linux-release
```

Or without presets:

```bash
mkdir build && cd build
cmake .. -DCMAKE_BUILD_TYPE=Release
cmake --build . -j$(nproc)
```

### CMake options

| Option | Default | Description |
|---|---|---|
| `AURA_ENABLE_VULKAN` | `ON` | Compile the Vulkan backend |
| `AURA_ENABLE_WEBGPU` | `ON` | Compile the WebGPU backend; downloads [wgpu-native](https://github.com/gfx-rs/wgpu-native) once, except on the web |
| `AURA_ENABLE_CPU` | `ON` | Compile the software (CPU) backend |
| `AURA_ENABLE_UI` | `ON` | Compile AuraUI (`aura3d::ui`), the widget toolkit |
| `AURA_BUILD_SANDBOX` | `ON` | Build the Sandbox demo app |
| `AURA_BUILD_ORGLOGO` | `ON` | Build the OrgLogo demo app |
| `AURA_BUILD_UIDEMO` | `ON` | Build the AuraUI widget-toolkit demo app |
| `AURA_BUILD_TESTS` | `OFF` | Build the automated test suite |
| `AURA_ENABLE_LTO` | `ON` | Interprocedural optimization |
| `AURA_NATIVE_OPTIMIZE` | `OFF` | `-march=native`; the `linux-release` preset turns it on. Machine-local builds only |
| `AURA_CPU_LEVEL` | empty | x86-64 level for builds you ship, e.g. `x86-64-v2` |
| `AURA_STATIC_RUNTIME` | `OFF` | Link libstdc++ and libgcc statically (Linux, GCC) |
| `AURA_VULKAN_DYNAMIC_LOADER` | `ON` | Linux and Android: open libvulkan at run time, so a missing loader falls back to another backend |
| `AURA_SANITIZE` | empty | `-fsanitize=` list for desktop GCC/Clang: `thread`, or `address,undefined`; see the `linux-tsan` and `linux-asan` presets and [docs/code-quality.md](docs/code-quality.md#sanitizers) |
| `AURA_BUILD_FUZZERS` | `OFF` | Fuzz targets for the glTF, image, OBJ and audio loaders (`tests/fuzz`); libFuzzer with Clang, a seed-and-mutation driver otherwise. On in the `linux-asan` preset |
| `AURA_WASM_ASYNCIFY` | `OFF` | Emscripten Asyncify (only if the app ever blocks synchronously) |
| `AURA_PROFILE_FRAME` | `OFF` | Per-phase frame timing, logged periodically |
| `AURA_ENABLE_DEBUG_MODE` | `OFF` | CPU/GPU allocation tracking + JSON benchmark report ([docs](docs/13-debug-benchmark-mode.md)); implies `AURA_PROFILE_FRAME` |

Build with only the CPU renderer (no GPU dependencies at all):

```bash
cmake .. -DAURA_ENABLE_VULKAN=OFF -DAURA_ENABLE_WEBGPU=OFF
```

Windows (`cmake --preset windows-release`, needs vcpkg — see
[docs/10-platform-builds.md#windows](docs/10-platform-builds.md#windows)),
Android, and WebAssembly have their own presets and prerequisites — see
[docs/10-platform-builds.md](docs/10-platform-builds.md).

### Code Quality

C++ formatting and static analysis: [local commands and CI scope](docs/code-quality.md).

### Using Aura3D as a library

Building from source:

```bash
cmake --install build --prefix /usr/local
```

```cmake
find_package(Aura3D REQUIRED)
add_executable(MyGame main.cpp)
target_link_libraries(MyGame PRIVATE Aura3D::Aura3D)
```

Or skip building Aura3D entirely and use a prebuilt release archive instead
— see [docs/11-using-releases.md](docs/11-using-releases.md) for Linux,
Windows, Android, and WASM specifics.

---

## Repository layout

```
Aura3D/
├── apps/
│   ├── Sandbox/       # Interactive 3D demo: WASD+mouse camera, lit scene, FPS overlay, F1-toggled AuraUI sidebar — spawn/remove textured 3D objects, tweak a live-animated sprite, edit the theme live
│   ├── OrgLogo/        # Minimal 2D demo: one textured quad, no camera movement
│   └── AuraUIDemo/     # AuraUI widget-toolkit showcase: a settings page of cards, a form Grid, live signals
├── docs/                # Tutorial series (see table above)
├── engine/
│   ├── include/aura/    # Public API — this is what your game includes
│   └── src/             # Implementation, including the private per-backend managers
├── resources/
│   └── shaders/{common,vulkan,webgpu}/
├── vendor/               # stb (images/fonts), tinyobj
├── android/              # Gradle project wrapping the CMake build
├── cmake/                # Platform.cmake, Dependencies.cmake, WgpuNative.cmake, Install.cmake, Assets.cmake
├── scripts/               # build_android.sh, build_wasm.sh
├── CMakeLists.txt
└── CMakePresets.json
```

**Design principles:**
- **Public vs. private**: your game includes `engine/include/aura/` only.
  Per-backend internals (`VkDeviceManager`, `WgpuDevice`, ...) are not
  installed and stay out of your include path.
- **Backend isolation**: each renderer lives in its own directory tree
  (`engine/{include,src}/aura/Renderer/{Vulkan,WebGPU,Software}/`). Working on
  one backend never touches another's files.
- **Conditional compilation**: backends are gated by `AURA_HAS_VULKAN`,
  `AURA_HAS_WEBGPU`, `AURA_HAS_CPU` defines that CMake sets from the
  `AURA_ENABLE_*` options above — an app can link Aura3D built with only the
  backends it actually needs. `AURA_HAS_UI` gates the UI module the same way.
- **Backend-agnostic subsystems**: anything built on the public `IRenderer`
  API alone, such as `aura3d::ui`, lives outside the backend trees
  and works on every backend without a line of per-backend code.

---

## License

Apache-2.0 — [LICENSE](LICENSE), [NOTICE](NOTICE). Bundled and linked third-party
code: [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).
