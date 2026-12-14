# 1. Getting Started

This walks through building Aura3D, running the bundled demos, and writing
the smallest possible Aura3D program.

## Prerequisites

- CMake 4.3.3+, Ninja
- A C++23 compiler (GCC 16 / Clang 23)
- For the Vulkan backend, [naga](https://github.com/gfx-rs/wgpu/tree/trunk/naga)
  31.0.1, which translates the WGSL shaders to SPIR-V during the build
  (`cargo install naga-cli --version 31.0.1 --locked`). Without one on `PATH`,
  the build installs it itself with `cargo`. Optional: `-DAURA_ENABLE_VULKAN=OFF`
- A network connection for the first configure, which downloads
  [wgpu-native](https://github.com/gfx-rs/wgpu-native), the WebGPU backend's
  implementation. Optional too: `-DAURA_ENABLE_WEBGPU=OFF`, or
  [bring your own copy](10-platform-builds.md#wgpu-native)
- `libink` and `libwma` built and installed (Aura3D depends on both; see
  their own READMEs)

If you're building inside the project's `vulkan-dev` container, all of this
is already installed — build and run it from
[Aura3D-Team/qt_dev](https://github.com/Aura3D-Team/qt_dev) (`image_tag="lts"`);
see [11-using-releases.md#development-environment](11-using-releases.md#development-environment)
for the exact commands. Otherwise see
[10-platform-builds.md](10-platform-builds.md) for exact per-platform
dependency lists.

Just want to use Aura3D as a dependency rather than build it? See
[11-using-releases.md](11-using-releases.md) instead — it covers consuming
the prebuilt release archives directly.

## Build

```bash
cmake --preset linux-release
cmake --build --preset linux-release
```

This produces, under `build/linux/release/`:
- `libaura3d_<platform>.a` — the engine
- `apps/Sandbox/Sandbox` — an interactive 3D demo (WASD + mouse-look camera, a
  lit scene with three objects, live FPS counter, spatial audio) with an
  F1-toggled AuraUI sidebar: spawn/remove textured 3D objects, tweak a
  procedurally animated 2D sprite, and edit the theme live. See
  [14-auraui-toolkit.md](14-auraui-toolkit.md)
- `apps/OrgLogo/OrgLogo` — a minimal 2D demo (one textured quad, no camera
  movement) — the simplest possible complete Aura3D program

Run any of them from its own directory, since each loads `settings.json` and
`resources/` relative to the working directory:

```bash
cd build/linux/release/apps/Sandbox && ./Sandbox
```

Press **Escape** to quit — every Aura3D app gets this for free (see
[03-engine-and-renderer.md](03-engine-and-renderer.md#the-run-loop)).

## Picking a backend without touching code

Open `apps/Sandbox/settings.json` and change:

```json
"renderer": { "api": "vulkan" }
```

to `"webgpu"` or `"software"`, then rerun — same scene, same code, different
graphics API. This is the core of how Aura3D is meant to be used: your game
logic is written once against `IRenderer` and never knows which backend is
actually active.

## The smallest Aura3D program

This is `apps/OrgLogo/main.cpp` reduced to its essentials — no camera
movement, one quad, one texture:

```cpp
#include "aura/Aura3D.h"

using namespace aura3d;

int main()
{
    Engine engine("settings.json");
    IRenderer &r = engine.renderer();

    // Ambient light alone shows colors as-is.
    r.setLights(std::array{gfx::Light{.type = gfx::LightType::Ambient}});

    const MaterialHandle checker = r.createMaterial({.albedo = r.createCheckerboardTexture(256)});

    // A unit quad, doubled to fill the [-1,1] orthographic view box.
    gfx::Mesh3D quad;
    quad.vertices = {
        {{-0.5f, -0.5f, 0.0f}, {0.0f, 0.0f}, glm::vec4(1.0f), {0.0f, 0.0f, 1.0f}},
        {{ 0.5f, -0.5f, 0.0f}, {1.0f, 0.0f}, glm::vec4(1.0f), {0.0f, 0.0f, 1.0f}},
        {{ 0.5f,  0.5f, 0.0f}, {1.0f, 1.0f}, glm::vec4(1.0f), {0.0f, 0.0f, 1.0f}},
        {{-0.5f,  0.5f, 0.0f}, {0.0f, 1.0f}, glm::vec4(1.0f), {0.0f, 0.0f, 1.0f}},
    };
    quad.indices = {0, 1, 2, 2, 3, 0};
    const MeshHandle quadMesh = r.createMesh(quad);

    Camera cam = Camera::ortho({.left = -1, .right = 1, .bottom = -1, .top = 1});
    cam.setPosition({0.0f, 0.0f, 2.0f});
    cam.lookAt({0.0f, 0.0f, 0.0f});
    const glm::mat4 model = glm::scale(glm::mat4(1.0f), glm::vec3(2.0f, 2.0f, 1.0f));

    r.setClearColor(0.0f, 0.0f, 0.0f, 1.0f);

    r.run([&](const Frame &) {
        if (!r.beginRenderPass())
            return;
        r.setCamera(cam);
        r.drawMesh(quadMesh, checker, model);
        r.endRenderPass();
    });
}
```

`aura/Aura3D.h` brings in the engine, renderer, camera, materials, meshes and
glTF models; AuraUI is `aura/UI/UI.hpp`. Every concept here — `Engine`,
`IRenderer`, `Camera`, `Material`, `gfx::Mesh3D`, `Frame`, the
render-pass/draw/present cycle — gets its own chapter next.
Continue to **[02-project-configuration.md](02-project-configuration.md)**.
