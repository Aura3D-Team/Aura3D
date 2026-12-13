# 18. API Stability and Support

From 1.0.0 Aura3D follows [Semantic Versioning 2.0.0](https://semver.org): a
change that can break code written against the public API waits for the next
major version, a minor version only adds, and a patch only fixes. This chapter
says what "the public API" covers, what the version number promises, and what
Aura3D runs on.

## What the public API is

| Public | Not public |
|---|---|
| `aura/Aura3D.h` and what it includes: `Engine`, `Camera`, `Model`, `MeshLoader` | `aura/Renderer/Gpu/`, `aura/Renderer/Vulkan/`, `aura/Renderer/WebGPU/`, `aura/Renderer/Software/`: the backends' internals |
| `aura/Renderer/IRenderer.h` and the types it takes: handles, `Material`, `TextureDesc`, `PipelineDesc`, `ComputeDesc`, `gfx::Quad`, `RendererCaps` | Members whose names start with `_`, and anything in a `detail` namespace |
| `aura/Core/`: settings, `AudioEngine`, `AssetLoader`, `JobSystem`, glTF and image loading, `Handle` and `HandleTable` | Protected members of `IRenderer`: writing a renderer of your own is not supported |
| `aura/UI/` (AuraUI) and `aura/Utils/` | `gpu::apiErrors()` and the other test hooks |
| The settings keys and values in [settings-reference.md](settings-reference.md) and `aura.schema.json` | Log messages: their wording changes freely |
| The CMake options in the [README](../README.md#cmake-options), and `aura_add_shaders()` | The build tree's layout and generated headers |
| The behaviour these docs describe: the error model, handles, the frame contract, threading | Performance: it may change in any release, and is tracked by `apps/Bench` |

A breaking change is one that makes correct code stop compiling, or makes it
behave differently from what these docs describe. Bug fixes are not breaking,
even when code relied on the bug; the CHANGELOG says so under **Fixed** when it
matters.

## What each version number promises

| Release | May contain | Your code |
|---|---|---|
| Patch, 1.0.x | Fixes, documentation, performance | Rebuild, nothing else |
| Minor, 1.x.0 | New functions, types, settings and options; deprecations | Rebuild; deprecation warnings tell you what to move off before the next major |
| Major, x.0.0 | Removals and changes announced as deprecations before | Read the CHANGELOG's **Breaking** entries |
| Pre-release, 1.1.0-rc.1 | What the release will contain, not yet confirmed on every platform | For trying out, not for shipping |

**Deprecation.** Something to be removed is marked `[[deprecated("use ...
instead")]]` in a minor release, listed in the CHANGELOG under **Deprecated**,
and removed no earlier than the next major release.

**No ABI promise.** Aura3D is a static library built with your program. Build
it again with each release; mixing objects built against two versions is not
supported.

**Dependencies.** Aura3D's public headers use types from
[libwma](https://github.com/Arthu-RL/libwma) (windows, input, audio devices:
`wma::Key`, `wma::WindowBackend`, `wma::IWindowManager`) and
[libink](https://github.com/Arthu-RL/libink) (logging: `ink::LogLevel` and
the `INK_*` macros). Those types are part of this promise: Aura3D 1.x requires
libwma 1.x, whose own stability policy matches this one, and a libink version
whose exposed types do not change within Aura3D 1.x.

## Errors

Summarised from [chapter 3](03-engine-and-renderer.md#errors): only startup
throws; after it, a create call that fails returns an invalid handle and logs
why, a call that cannot do what it was asked returns false or does nothing and
logs, and a lost GPU sets `deviceLost()` and stops the frames.

## What Aura3D runs on

| Platform | Backends | Built by CI | Tests run by CI |
|---|---|---|---|
| Linux x86_64 (X11, Wayland) | Vulkan, WebGPU, software | Yes | Yes, under Xvfb |
| Windows x86_64 | Vulkan, WebGPU, software | Yes | No |
| macOS (Apple silicon, Intel) | WebGPU (Metal), software | Yes | No |
| iOS arm64 | WebGPU (Metal) | Yes | No |
| Android arm64, API 29 and later | Vulkan, WebGPU | Yes | No |
| WebAssembly, browsers with WebGPU | WebGPU | Yes | No |

**GPU requirements.** The Vulkan backend needs Vulkan 1.3 with timeline
semaphores and descriptor indexing (a GPU without them is passed over with the
reason logged). The WebGPU backend needs what
[wgpu-native](https://github.com/gfx-rs/wgpu-native) or the browser needs. The
software backend needs nothing, which is why it is the last fallback.

**Toolchain.** C++23 with GCC 16 or Clang 23 (MSVC on Windows), CMake 4.3.3,
and [naga](https://github.com/gfx-rs/wgpu/tree/trunk/naga) 31.0.1 for the
Vulkan shaders. Older compilers may work and are not tested.

"Built by CI" without "tests run by CI" means the code compiles there but no
automated test confirms it draws. Each release's notes say which platforms
were run by hand.
