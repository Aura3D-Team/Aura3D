# 16. Your Own Shaders

`createPipeline()` takes your vertex and fragment shaders; `drawPipeline()` draws a mesh, or nothing at all, with
them. The engine decides nothing about the look: lighting, shadows and effects are yours.

```cpp
struct Constants { glm::mat4 viewProj; glm::vec4 tint; };                 // vec4 and mat4 members only

const PipelineHandle lit = r.createPipeline({
    .vertexSpirv = vertSpirv, .fragmentSpirv = fragSpirv,                 // Vulkan: glslc output
    .vertexWgsl = litWgsl,    .fragmentWgsl = litWgsl,                    // WebGPU: one source may hold both stages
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

| | Vulkan (GLSL to SPIR-V) | WebGPU ([WGSL](https://www.w3.org/TR/WGSL/)) |
|---|---|---|
| constants | `layout(push_constant) uniform Constants { ... };` | `@group(2) @binding(0) var<uniform> constants : Constants;` |
| texture N | `layout(set = 0, binding = N) uniform sampler2D texN;` | `@group(0) @binding(2N) var texN : texture_2d<f32>;`<br>`@group(0) @binding(2N + 1) var samN : sampler;` |
| depth map N | the same; depth is in `.r` | `texture_depth_2d` in place of `texture_2d<f32>`, and bit N of `depthTextures` set |
| uniform buffer N | `layout(std140, set = 1, binding = N) uniform BufferN { ... };` | `@group(1) @binding(N) var<uniform> bufferN : BufferN;` |
| vertex input, `VertexInput::Mesh` | location 0 position, 1 uv, 2 colour (vec4), 3 normal | the same `@location`s |
| vertex input, `VertexInput::None` | `gl_VertexIndex` | `@builtin(vertex_index)` |
| entry points | `main` | `vs_main` and `fs_main`, unless `wgslVertexEntry` and `wgslFragmentEntry` say otherwise |

Constants and buffer blocks use only `vec4` and `mat4` members, so both layouts agree. Declare as many textures and
buffers as the shader reads: the only ceiling is the device's, which `r.pipelineLimits()` reports and `createPipeline()`
enforces (a `Constants` block of at most `constantBytes`, past which the data belongs in a buffer; a buffer shows its
first `bufferBytes`). An unset texture slot samples white.

A pipeline needs the source of every backend it is to run on: without `vertexWgsl`, `createPipeline()` logs an error on
WebGPU and returns an invalid handle.

## Compiling them

WGSL is given as text and compiled at run time. Vulkan takes SPIR-V, which `glslc` makes from GLSL:

```sh
glslc lit.frag -o lit.frag.spv        # glslangValidator -V lit.frag -o lit.frag.spv
```

To write each shader once, [Tint](https://dawn.googlesource.com/dawn/+/refs/heads/main/docs/tint/) and
[naga](https://github.com/gfx-rs/wgpu/tree/trunk/naga-cli) translate between WGSL and SPIR-V. A WGSL source with the
bindings above is not yet one for Vulkan: there the constants are push constants and a texture shares its binding with
its sampler.

`tests/shaders/` holds every test shader in both languages (`pipeline.frag`, `pipeline.frag.wgsl`), built and checked by
`benchmark_runtime <backend> pipeline`.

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
