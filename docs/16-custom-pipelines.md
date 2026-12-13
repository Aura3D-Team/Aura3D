# 16. Your Own Shaders

`createPipeline()` takes your vertex and fragment shaders; `drawPipeline()` draws a mesh, or nothing at all, with
them. The engine decides nothing about the look: lighting, shadows and effects are yours.

```cpp
struct Constants { glm::mat4 viewProj; glm::vec4 tint; };                 // vec4 and mat4 members only

// lit.wgsl, compiled for every backend by aura_add_shaders(game FILES lit.wgsl) into GameShaders.h
const PipelineHandle lit = r.createPipeline({
    .vertex = shaders::lit, .fragment = shaders::lit,                     // one source may hold both stages
    .textures = 1, .buffers = 1, .constantBytes = sizeof(Constants)});

// per frame
const Constants constants{camera.projectionMatrix() * camera.viewMatrix(), {1, 1, 1, 1}};
r.beginRenderPass();
r.drawPipeline({.pipeline = lit, .mesh = rock,
                 .constants = std::as_bytes(std::span(&constants, 1)),
                 .textures = std::array{albedo}, .buffers = std::array{lights}});   // lights: r.createBuffer(...)
r.endRenderPass();
```

## What a shader reads

Shaders are WGSL, one source for both GPU backends: WebGPU compiles it at run time, and for Vulkan naga translates it
to SPIR-V at build time, keeping the bindings below.

| What | WGSL |
|---|---|
| constants | `@group(2) @binding(0) var<uniform> constants : Constants;` |
| texture N | `@group(0) @binding(2N) var texN : texture_2d<f32>;` and `@group(0) @binding(2N + 1) var samN : sampler;` |
| depth map N | `texture_depth_2d` in place of `texture_2d<f32>`, and bit N of `depthTextures` set |
| uniform buffer N | `@group(1) @binding(N) var<uniform> bufferN : BufferN;` |
| vertex input, `VertexInput::Mesh` | `@location(0)` position, `1` uv, `2` colour (`vec4f`), `3` normal |
| vertex input, `VertexInput::None` | `@builtin(vertex_index)` |
| entry points | `vs_main` and `fs_main`, unless `vertexEntry` and `fragmentEntry` say otherwise |

Constants and buffer blocks use only `vec4f` and `mat4x4f` members, so the layout is the same on every backend. Declare
as many textures and buffers as the shader reads: the only ceiling is the device's, which `r.pipelineLimits()` reports
and `createPipeline()` enforces (a `Constants` block of at most `constantBytes`, past which the data belongs in a
buffer; a buffer shows its first `bufferBytes`). An unset texture slot samples white.

## Compiling them

```cmake
aura_add_shaders(game FILES shaders/lit.wgsl shaders/post.wgsl)   # -> GameShaders.h, shaders::lit, shaders::post
```

Each file becomes a `constexpr aura3d::Shader` holding its WGSL and its SPIR-V. A line of its own reading
`// #include "common.wgsl"` pulls in a file beside it, since WGSL has none of its own. The `.wgsl` and `.spv` also stay
in the build tree for `ShaderFile::load()` and hot reload. `cmake/Shaders.cmake` has the details.

`tests/shaders/` holds the test shaders, built this way and checked by `benchmark_runtime <backend> pipeline`.

## Render targets and depth maps

`createRenderTarget()` with `TextureFormat::Depth` makes a depth map with no colour; `renderTargetTexture()` is that
depth, ready to sample. Clip space is y-up everywhere and a target's texture holds its top row first, so look a clip
position up at `vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5)`.

```cpp
const RenderTargetHandle map = r.createRenderTarget({.width = 2048, .height = 2048, .format = TextureFormat::Depth});
const glm::mat4 lightClip = lightProj * lightView;
r.beginRenderPass(map);                  // draw depth with a pipeline of your own
// ...
r.endRenderPass();
// later: .textures = {r.renderTargetTexture(map)}, sampled by a pipeline in any pass
```

Draw a target before you sample it. A pipeline made for the window works in every target; the built-in shaders draw
into a depth map too, writing depth alone.

## Support

| | Vulkan | WebGPU | Software |
|---|---|---|---|
| `createPipeline()`, `drawPipeline()` | yes | yes | no |
| `TextureFormat::Depth` targets | yes | yes | no |
| `createBuffer()` as a uniform buffer | yes | yes | no |

Where WebGPU itself runs over OpenGL (a Linux machine without a Vulkan driver), a shader that reads a depth map with
plain `textureSample()` does not compile:
[naga](https://github.com/gfx-rs/wgpu/tree/trunk/naga) writes every `texture_depth_2d` as a GLSL shadow sampler.

Where `RendererCaps::CustomPipelines` is absent, `createPipeline()` logs why and returns an invalid handle. Shadows
and post-processing are not part of the engine: [chapter 17](17-shadows-and-post-processing.md).

Next: **[17-shadows-and-post-processing.md](17-shadows-and-post-processing.md)**.
