# Third-party licenses

Aura3D itself is Apache-2.0 ([LICENSE](LICENSE), [NOTICE](NOTICE)).

## Bundled in `vendor/`

Compiled into the Aura3D archive unless noted.

| Component | Path | Version | License |
|---|---|---|---|
| stb_image, stb_truetype, stb_vorbis | `vendor/stb` | 2.30 / 1.26 / 1.22 | MIT **or** Unlicense (elected: MIT) |
| tinyobjloader | `vendor/tinyobj` | 2.0.0 | MIT |

Vendored files keep their upstream notices in place. stb and tinyobjloader are
byte-identical to upstream.

## Fetched by the build, shipped with Aura3D

| Component | Where | Version | License |
|---|---|---|---|
| [wgpu-native](https://github.com/gfx-rs/wgpu-native) | `libwgpu_native_<platform>` beside the Aura3D archive, every platform but the web | 29.0.1.1 | MIT **or** Apache-2.0 (elected: MIT) |
| [emdawnwebgpu](https://dawn.googlesource.com/dawn/+/refs/heads/main/src/emdawnwebgpu/pkg/README.md) | Linked into a web build by Emscripten | Emscripten's port | BSD-3-Clause; some files Emscripten's MIT **or** NCSA |

wgpu-native is the unmodified static library its project releases, which
contains the Rust crates in its
[Cargo.lock](https://github.com/gfx-rs/wgpu-native/blob/v29.0.1.1/Cargo.lock).
Their notices are not audited here; a product that ships it can list them with
[cargo-about](https://github.com/EmbarkStudios/cargo-about).

## Used from the system, compiled into Aura3D

Not distributed here; their code is inlined into the library, so the notice
travels with it.

| Component | License | Notes |
|---|---|---|
| glm | MIT **or** Happy Bunny (elected: MIT) | Public headers |
| Vulkan Memory Allocator | MIT | `vk_mem_alloc.h`, implementation built into the library |
| Vulkan-Headers | Apache-2.0 | |
| libink, libwma | Apache-2.0 | Same author |

## Reached through libink / libwma

Linked by those libraries, not by Aura3D. Not audited here; their own repos
carry the obligations.

| Component | License |
|---|---|
| SDL3, GLFW | zlib |
| nlohmann/json | MIT |
| libwayland, libxkbcommon, Xlib | MIT |
| ALSA (`libasound`) | LGPL-2.1, linked dynamically |

## Build tooling shipped in the repo

| Component | Path | License |
|---|---|---|
| Gradle wrapper | `android/gradle/wrapper`, `android/gradlew*` | Apache-2.0 |

## Notices

### MIT

| Component | Copyright |
|---|---|
| stb | Copyright (c) 2017 Sean Barrett |
| tinyobjloader | Copyright (c) 2012-Present, Syoyo Fujita and many contributors |
| Vulkan Memory Allocator | Copyright (c) 2017-2026 Advanced Micro Devices, Inc. |
| glm | Copyright (c) 2005 - G-Truc Creation |
| wgpu-native | Copyright (c) 2021 The gfx-rs developers |

```text
Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.
```

### Apache-2.0 components

Vulkan-Headers (Copyright 2015-2026 The Khronos Group Inc.) and the Gradle
wrapper are under the license in [LICENSE](LICENSE).
