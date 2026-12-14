# 3. Engine & Renderer

## `Engine`: the entry point

```cpp
#include "aura/Aura3D.h" // the engine, renderer, camera, materials, meshes and glTF models

aura3d::Engine engine("settings.json");
```

The constructor, in order:
1. Sets up logging (level and optional file output — see
   [02-project-configuration.md](02-project-configuration.md#the-file)).
2. Loads the settings layers into `AuraSettings::get()`.
3. Builds a `wma::WindowDetails` from the `window.*` settings.
4. Resolves `renderer.api` through `RendererFactory` and constructs that
   renderer, which creates the actual OS window.

After construction you have a live window and a ready-to-draw renderer:

```cpp
IRenderer &r = engine.renderer();
AudioEngine &audio = engine.audio();
const AuraSettings &settings = engine.settings();
aura3d::RendererChoice backend = engine.backend();
```

`Engine` owns the renderer and the audio engine for its whole lifetime —
you don't call `new`/`delete` on either.

## Window decorations

```cpp
aura3d::AuraConfig config;
config.set(aura3d::setting::windowDecorations, wma::DecorationMode::ClientSide); // or "decorations": "client"
Engine engine(config, "settings.json");

aura3d::ui::UIView ui(engine.renderer()); // owns a DefaultWindowDecoration
ui.setWindowTitle("My application");
```

The decoration frames `root().setContent()`: a title bar with the title
centred, and — while the window is resizable and not maximized — a thin border
in the same colour. `root().contentBounds()` is what remains; 3D rendering still
covers the full framebuffer.

Moving, resizing, resize cursors and double-click maximize are the window
manager's: `attachInput()` installs the decoration's `windowHit()` as the
window's `setHitTest()`, and every WMA backend acts on it natively. The bar is
hidden on server-decorated, fullscreen and non-toplevel windows, wherever the
backend has no native move (GLFW off X11, the browser, Android), and Wayland
may override the request either way.

```cpp
auto bar = std::make_unique<aura3d::ui::DefaultWindowDecoration>();
bar->titleLabel().style().textColor({0.8f, 0.9f, 1.0f, 1.0f});
ui.setWindowDecoration(std::move(bar)); // nullptr removes it
```

For a different layout, derive from `IWindowDecoration`: reserve the frame with
`contentInsets()` (or `layout().padding`), place children in `arrangeContent()`
and implement `update(window, title)`.

| Region | Reported by `windowHit()` | Handled by |
|---|---|---|
| Content, buttons, any hit-testable child | `wma::WindowHit::Client` | AuraUI |
| Frame background | `Caption` | WMA: move, double-click maximize |
| Border (override) | `Top`, `BottomRight`, … | WMA: resize and its cursor |

Buttons call `window.minimize()`, `window.close()` and
`window.isMaximized() ? window.restore() : window.maximize()`. Make labels in
the bar non-hit-testable (`setHitTestVisible(false)`) so they drag.

## `IRenderer`: the interface every backend implements

All three backends (Vulkan, WebGPU, CPU) implement the same
`aura3d::IRenderer` abstract class. Your game code is written once against
this interface and never needs to know which backend is actually running.

The methods you'll use directly, grouped by purpose:

**Per-frame draw cycle**
```cpp
r.beginRenderPass();   // clears the framebuffer, starts recording
// ... setCamera / drawMesh / drawBatch calls ...
r.endRenderPass();     // ends recording; endFrame() presents (handled by run())
```

**Resources** (see [05-meshes-materials-textures.md](05-meshes-materials-textures.md) for the full picture)
```cpp
r.createMesh(mesh);                          // -> MeshHandle
r.createMaterial(material);                  // -> MaterialHandle
r.createTextureFromFile(path);               // -> TextureHandle
r.createTextureFromPixels(rgba, w, h);        // -> TextureHandle
r.createCheckerboardTexture();                // -> TextureHandle (missing-asset fallback pattern)
r.createSolidColorTexture(r, g, b, a);        // -> TextureHandle

r.destroyMesh(mesh);                          // and destroyTexture, destroyMaterial, destroyBuffer,
r.destroyTexture(texture);                    // destroyRenderTarget, destroyPipeline, destroyCompute
```
A resource can be destroyed at any time, even in the frame that draws it: its
memory goes once the GPU has finished the frames that may still use it.

**Drawing**
```cpp
r.setCamera(camera);                          // view and projection for the draws that follow
r.drawMesh(meshHandle, materialHandle, model); // the primary 3D draw path, culled
r.drawMeshes(items);                          // many {mesh, material, model} at once (threaded on Vulkan)
r.drawBatch(vertices, indices, texture);      // unlit triangles, one draw call — see doc 7
r.drawQuads(quads, texture);                  // unlit rectangles, 24 bytes each — see doc 7
```

**State**
```cpp
r.setClearColor(r, g, b, a);                  // linear, like every colour (doc 7)
r.setLights(lights);                          // see doc 6
```

**GPU time**
```cpp
r.setGpuTimingEnabled(true);                  // profile builds; or "renderer": { "gpu_timing": true }
if (const GpuTimingStats gpu = r.gpuTiming(); gpu.available)
    INK_INFO << "GPU " << gpu.frameMillis << " ms";
```
The last frame the GPU finished, a few frames behind the CPU: Vulkan and
WebGPU, in `AURA_PROFILE_FRAME` builds only, where it is on by default and
logged as `[gpu]` beside the CPU phases. Any other build, and the software
backend, report it unavailable, so the call needs no `#ifdef`.

Handles (`MeshHandle`, `TextureHandle`, `MaterialHandle`, ...) are opaque,
type-safe wrappers around a `u32` (`aura3d::Handle<Tag>`, one instantiation per
resource kind, so a `TextureHandle` cannot be passed where a `MeshHandle` is
expected — the compiler rejects it). A default-constructed handle (`{}`) is
the sentinel for "nothing" / "failed to create"; `isValidHandle(handle)` tests
for it. A default material draws with `Material{}`, a material without an
albedo samples white, and `drawBatch(..., {})` draws with vertex color alone.

A handle also carries a generation (`handle.slot()` and `handle.generation()`):
destroying a resource makes every copy of its handle stale, and a stale handle
names nothing, even after another resource takes its place. It behaves like
`{}`: a draw with it uses the default, a call that needs it returns false. A
backend switch (`Engine::switchBackend`) starts every table over, so handles
from before the switch must not be kept either.

### Errors

Only startup throws: `Engine` (or `initialize()`) throws `AuraException` when
no backend can run on the machine. After that, nothing in the API throws for a
reason your app or the machine can cause:

| What failed | What you get |
|---|---|
| A create call: bad arguments, no memory, a shader the driver rejects | An invalid handle, and a log line saying why |
| A call on a stale or wrong handle, at the wrong point of the frame, or a feature `caps()` does not list | `false` or nothing, and a log line |
| The window's surface (minimized, Android pausing, a resize the driver refused) | Frames skip the window until a later frame rebuilds it |
| The GPU itself (a driver reset, a removed GPU) | `deviceLost()` turns true and frames stop; a new `Engine` is the way back |

Check `isValidHandle()` on what a create call returns where failure is
possible, as for any allocation.

## The run loop

```cpp
r.run([&](const Frame &frame) {
    // Update application state here, every iteration.
    if (frame.resized)
        camera.setAspect(frame.aspect());
    player.update(frame.dt);
    if (!r.beginRenderPass())   // false: nothing to draw into (minimized, occluded, no surface)
        return;
    // ...
    r.endRenderPass();
});
```

`IRenderer::run()` polls window events and calls your callback once per
iteration with a `Frame` (`wma::Frame`, from libwma's `process()`):

| `Frame` | |
|---|---|
| `dt` | Seconds since the previous iteration; 0 on the first. |
| `time` | Seconds since `run()` started. |
| `index` | Iterations since `run()` started, from 0. |
| `size`, `aspect()` | The window's framebuffer in pixels (`size.width`, `size.height`), and its width / height. |
| `resized` | A resize since the previous iteration; true on the first, so setup can live there too. |

A callback that needs none of it can take no argument: `r.run([&] { ... })`. On desktop it blocks until the window closes. On WASM it registers
the browser's `requestAnimationFrame` loop and returns immediately, so the
callback and everything it captures by reference must stay alive after
`run()` returns on that platform.

**The window's pass is what presents.** The frame begins at the first call that
records (a render pass, `updateMesh()`, `updateBuffer()`,
`dispatch()`), the window's target is acquired at the window's
`beginRenderPass()`, and `run()` submits the frame after the callback returns.
You do not call `beginFrame()`/`endFrame()`.

| Iteration | Result |
|---|---|
| opens the window's pass | presented |
| only offscreen passes, uploads, compute | submitted, not presented: the window keeps its picture |
| records nothing | nothing; the loop sleeps |

`beginRenderPass()` returns whether there is a frame to draw into: false for a
minimized or occluded window, or one with no surface (an Android or iOS app in the
background). `beginRenderPass(target)` returns whether the offscreen pass
opened; it needs no window, so it works while minimized, but not without a
surface.

So drawing is your callback's choice:

- A game that animates opens a pass every iteration.
- A tool, editor or UI shell opens one only when something changed. An
  iteration that opens none presents nothing: the window keeps its last frame
  on every backend, and the loop sleeps in `waitEvents()` until an event
  arrives (at most 100 ms), so an idle window costs under 0.1% CPU. That
  sleep applies to offscreen-only iterations too.

```cpp
r.run([&](const Frame &frame) {
    ui.update(frame.dt);                              // every iteration
    if (!ui.needsDraw() || !r.beginRenderPass())     // changed, or the renderer needs a frame
        return;
    ui.draw();
    r.endRenderPass();
});
```

On a GPU backend a frame starts cleared, so a callback that begins a frame
must draw all of it. Draw when `needsFrame()` holds as well as when your own
state changed, or a window that was resized or exposed keeps a stale picture.

### Frame state

- `frameBegun()` is true from the `beginFrame()` that acquired the window's
  target (inside `run()`, the window's `beginRenderPass()`) until the
  `endFrame()` that presents it. It is false outside a frame, and for a frame that could not
  begin: the window is minimized or occluded, it has no surface, or the backend could not
  acquire a target.
- `needsFrame()` is true while the window does not show the last frame
  presented: before the first present, after a resize until a frame at the
  new size presents, after an expose (restored from minimized, or uncovered
  without a compositor), and after a rebuilt swapchain, a lost surface or a
  failed present. Anything that draws only on change must draw while it
  holds.

Both mean the same on every backend.

### Resizes

The renderer applies a window resize when the frame begins, and the callback
sees it as `Frame::resized`, with the new `Frame::size`. A perspective camera
keeps its field of view and depth range through `Camera::setAspect()`:

```cpp
r.run([&](const Frame &frame) {
    if (frame.resized)
        camera.setAspect(frame.aspect());
    // ...
});
```

Install input actions, including any Escape shortcut, through the window
manager. `run()` does not install a quit key.

### A loop of your own

Call `beginFrame()`/`endFrame()` yourself only when you drive the window
instead of `run()`. `beginRenderPass()`/`endRenderPass()` are always yours.
`endFrame()` presents, so you never call `swapBuffers()`. An idle-aware loop
does what `run()` does:

```cpp
wma::IWindowManager &window = *r.getWindowManager();
window.process([&] {
    const bool changed = updateScene();
    if (!(changed || r.needsFrame()) || !r.beginFrame())
    {
        window.waitEvents(100); // nothing to draw, or nothing to draw into: the window keeps its last frame
        return;
    }
    r.beginRenderPass();
    drawScene();
    r.endRenderPass();
    r.endFrame();              // presents
});
```

## Backend resolution & fallback

`renderer.api` in `settings.json` is a request, not a guarantee.
`RendererFactory` resolves it:

```cpp
RendererFactory::defaultChoice();       // best backend compiled into this binary
RendererFactory::isAvailable(choice);   // was `choice` compiled in? (AURA_HAS_* defines)
RendererFactory::resolve(choice);       // choice, or the nearest available one
RendererFactory::create(choice, details); // constructs it, falling back with a warning
```

If the requested backend was compiled in, it is used. Otherwise resolution
tries the platform default first, then the available entries in
**Vulkan → WebGPU → Software**. Availability here means compiled support; a
backend that is compiled in but cannot start on this machine (no driver, or one
older than Vulkan 1.3) also hands over to the next, with a message that says
why. Platform defaults are:

| Platform | Default |
|---|---|
| WASM | WebGPU (the browser's) |
| macOS / iOS | WebGPU (over Metal) |
| Android | Vulkan → WebGPU |
| Other desktop platforms | Vulkan → WebGPU → Software |

`Engine::backend()` always reflects what's *actually* running, which may
differ from what `settings.json` asked for — check it rather than assuming
the requested string won.

## Present modes

`present.mode` maps to a present mode via `aura3d::VSyncMode`:

| Value | Behavior |
|---|---|
| `fifo` | Supported everywhere; waits for the display, never tears. The default. |
| `fifo_relaxed` | Fifo, but presents immediately if the app is already late (reduces stutter under load; may tear). |
| `immediate` | No sync — lowest latency, tearing possible. |
| `mailbox` | Triple-buffered, low-latency, no tearing. |
| `uncapped` | The best non-waiting mode the surface has: `immediate`, else `mailbox`, else `fifo`. |

`fifo` is the only mode a Vulkan or WebGPU implementation is
[required](https://docs.vulkan.org/refpages/latest/refpages/source/VkPresentModeKHR.html)
to support. Requesting `fifo_relaxed`, `immediate`, or `mailbox` explicitly on a surface
that doesn't support it logs a warning and falls back to `fifo`; `uncapped`
silently tries its alternatives in order, since falling back is the whole point
of asking for it.

Vulkan and WebGPU use the mode itself, except in a browser, which always waits
for the display. The CPU backend does not wait for the
display (Wayland aside, where the compositor's buffer hand-back paces it); a
loop that renders continuously there wants `immediate` with a `present.fps_limit`.

## Switching backends at runtime

`engine.switchBackend(aura3d::RendererChoice::WEBGPU)` performs cleanup
itself; do not clean up the active renderer before calling it.

`Engine::switchBackend()`:
- resolves the request the same way startup does (falls back rather than
  failing);
- is a no-op if the resolved choice is already active;
- tears down the old renderer and window, then creates their replacements
  from the current configuration;
- **invalidates every handle** the old renderer issued. Create textures and
  meshes again, and recreate renderer-dependent helpers such as text overlays
  and UI views.

```cpp
engine.switchBackend(aura3d::RendererChoice::WEBGPU);
IRenderer &r = engine.renderer();                  // re-fetch: it's a new object
const TextureHandle tex = r.createTextureFromFile("crate.png");  // reload
```

## How the Vulkan backend works

It needs Vulkan 1.3 with timeline semaphores and
[descriptor indexing](https://docs.vulkan.org/samples/latest/samples/extensions/descriptor_indexing/README.html),
which is every current desktop driver and Android phones from about 2022. A GPU
without them is passed over, and the engine moves on to WebGPU. Each technique
has a module of its own under `Renderer/Vulkan/VkAura/`:

| Technique | Module | What it buys | Reading |
|---|---|---|---|
| Dynamic rendering | `VulkanRenderer`, `VkWindowAttachments` | no render pass or framebuffer objects; a resize rebuilds images, never pipelines | [sample](https://docs.vulkan.org/samples/latest/samples/extensions/dynamic_rendering/README.html) |
| Timeline semaphore | `VkTimelineQueue` | one counter tells when frames, uploads and deletions are done, in place of a fence each | [sample](https://docs.vulkan.org/samples/latest/samples/extensions/timeline_semaphore/README.html) |
| Synchronization2 | `VkBarrier` | barriers name the exact stages that wait, and uploads travel with the frame in one `vkQueueSubmit2` | [guide](https://docs.vulkan.org/guide/latest/extensions/VK_KHR_synchronization2.html) |
| Binary semaphores per swapchain image | `VkFrameSync` | a present never waits on a semaphore that is still in use | [guide](https://docs.vulkan.org/guide/latest/swapchain_semaphore_reuse.html) |
| Bindless textures | `VkDescriptorManager` | a draw changes push constants and nothing else | [sample](https://docs.vulkan.org/samples/latest/samples/extensions/descriptor_indexing/README.html) |
| Threaded recording | `VkCommandRecordingContext` | a large `drawMeshes()` is recorded on every core | [sample](https://docs.vulkan.org/samples/latest/samples/performance/command_buffer_usage/README.html) |

`"renderer": { "vulkan": { "validation": true } }` checks all of it with the
[Khronos validation layer](https://vulkan.lunarg.com/doc/sdk/latest/linux/khronos_validation_layer.html).

## How the WebGPU backend works

One implementation of [WebGPU](https://www.w3.org/TR/webgpu/) covers what the
Vulkan backend does not: [wgpu-native](https://github.com/gfx-rs/wgpu-native)
over Metal, Direct3D 12, Vulkan or OpenGL in native builds, and the browser's
own on the web. WebGPU tracks resource states itself, so this backend has no
barriers or semaphores; its work goes into few, large uploads and few bind group
changes ([best practices](https://toji.dev/webgpu-best-practices/)).

What differs from Vulkan:

- `renderer.msaa` is 4 or off, the only count the standard promises.
- `updateBuffer()` takes offsets and sizes in multiples of 4 bytes.
- In a browser `readPixels()` and `readBuffer()` return false, because nothing
  there may block, and a shader that does not compile is logged instead of
  refused.

## Software (CPU) backend notes

The CPU backend is a real rasterizer, not a stub: perspective-correct
barycentric interpolation, a depth buffer, Gouraud shading identical in
spirit to the GPU backends' lighting model. Rasterization is parallel — a
frame's triangles are binned into row bands, about four per worker, which
workers take as they finish, shading 8 pixels at a time with AVX2 (4 with SSE2
or NEON) — and it presents through the window manager's software-framebuffer path
(`wma::IWindowManager::lockFramebuffer`/`presentFramebuffer`), so it works
with any `window.backend` wma supports (see
[02-project-configuration.md](02-project-configuration.md#window--live)), not
just one.

Because it has no GPU descriptor limits or pipeline objects, `graphics.gpu_preference`,
`graphics.msaa_samples`, and `renderer.validation_layers` don't apply to it —
those are Vulkan-specific knobs. `graphics.cpu_threads` is the one `graphics.*`
key it *does* read: it pins the worker count (`0` auto-detects).

Next: **[04-camera.md](04-camera.md)**.
