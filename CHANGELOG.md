# Changelog

All notable changes to Aura3D are documented in this file.

## [1.0.0-rc.2]

Needs libwma 1.0.0-rc.1. Run: the test suite on Linux. Not run on a phone or a touch screen.

### Added

- `UIRoot::cancelPress()`: takes back the press in progress, as if it had not happened. Its captor is cancelled, it does not count towards a double click, and focus stays.

### Fixed

- A tap on Android was a double click. SDL sends a mouse click made up from each touch ahead of the touch itself, and `UIView` dropped the mouse only once a finger was down, so both reached the UI; in a `TextField` every tap selected a word. A finger landing while the left button is held now takes that press back. Two taps are still a double click.

## [1.0.0-rc.1]

The first release candidate of 1.0: from 1.0.0 the public API follows Semantic Versioning (docs/18). Resources can be
destroyed, every handle carries a generation, and the error model is settled. 0.13.0 was never released on its own; its
changes are part of this release: WebGPU replaces the OpenGL and Metal backends, and the Vulkan backend moves to Vulkan
1.3.

Needs libwma 1.0.0-rc.1. Run by hand before this tag: Linux (Vulkan, WebGPU, software, on X11 and Wayland). Built but not
run: Windows, macOS, iOS, Android, WebAssembly.

### Added

- WebGPU backend (`RendererChoice::WEBGPU`, `"renderer": { "api": "webgpu" }`): Metal on macOS and iOS, the browser's WebGPU on the web, and Direct3D 12, Vulkan or OpenGL elsewhere. It has PBR, instancing, render targets, depth maps, compute and indirect draws, custom pipelines, 4x MSAA and GPU timing. Native builds download [wgpu-native](https://github.com/gfx-rs/wgpu-native), pinned by hash; see docs/10.
- `AURA_ENABLE_WEBGPU` and `AURA_HAS_WEBGPU`.
- WGSL is the only shader language: `aura_add_shaders()` makes an `aura3d::Shader` (WGSL, plus SPIR-V from naga for Vulkan) for `PipelineDesc::vertex` and `fragment` and `ComputeDesc::shader`; `PipelineDesc::depthTextures`.
- Android builds carry WebGPU too, for phones older than Vulkan 1.3.
- `IRenderer::drawQuads(quads, texture, space)` and `gfx::Quad`: rectangles and sprites as 24-byte instances, against the 168 bytes `drawBatch()` spends on a quad. Vulkan and WebGPU draw each as an instanced four-vertex strip; the software backend expands them into a `drawBatch()`, as `gfx::expandQuads()`. `gfx::packColor()` stores a linear colour as sRGB8, `gfx::packSize()` a size as two f16, `gfx::packUv()` a texture rectangle with every texel edge of a power-of-two texture exact.
- `IRenderer::allocateQuads(count)`: quads written straight into the frame's arena, which `drawQuads()` then draws without a copy.
- Destroying resources: `destroyMesh()`, `destroyMaterial()`, `destroyTexture()`, `destroyRenderTarget()`, `destroyBuffer()`, `destroyPipeline()`, `destroyCompute()`, `destroyVertexBuffer()` and `destroyIndexBuffer()`. A resource may be destroyed in the frame that draws it: Vulkan frees it once the timeline passes the frames that may use it, WebGPU once its submitted work is done.
- `Handle::slot()` and `Handle::generation()`, and `HandleTable`, the generational store behind every renderer resource. A destroyed resource's handle names nothing afterwards, even once another resource takes its slot.
- `IRenderer::deviceLost()`: the GPU is gone for good and frames have stopped, on every backend.
- `IRenderer::settings()`: the settings `initialize()` was given.
- Settings changed at run time take effect where they can: `audio.volume`, `renderer.gpu_timing`, `window.title` and
  `logging.level` are applied as soon as `set()`, `reload()` or `clearRuntime()` changes them, and a `UIView` given no
  title follows `window.title`. A change nothing applies is logged as waiting for the next start (docs/02).
  `test_runtime_settings` covers it.
- `SettingsStore::watch(key, handler)` and `bind(key, handler)`: a handler for one setting, called with its typed value
  on every change, and by `bind()` once more at once, so a subsystem applies a setting in one place at startup and
  after. They return a `SettingsWatch`, which ends the watch when destroyed, and work on a const store.
- `AURA_VERSION_PRERELEASE`, and `AURA_VERSION_STRING` with the pre-release part (`"1.0.0-rc.1"`).
- docs/18-stability-and-support.md: what the version number promises, the public API, deprecation, and the platforms and GPUs supported.
- `AURA_BUILD_FUZZERS` and `tests/fuzz`: fuzz targets for the glTF, image, OBJ and audio loaders, libFuzzer binaries with Clang and a seed-and-mutation driver otherwise. The `linux-asan` preset builds and runs them.
- `AURA_SANITIZE` (`thread`, or `address,undefined`) and the `linux-tsan` and `linux-asan` presets; see docs/code-quality.md#sanitizers.
- `apps/Bench` reports `median_record_ms`, the time spent filling and recording the quads, which a slow present path does not hide. `AURA_BENCH_PATH=expanded` draws through the `drawBatch()` fallback for comparison.

### Changed

- **Breaking:** `SettingsStore::subscribe()` returns a `SettingsWatch` instead of an id, and `unsubscribe()` is gone:
  let the watch go, or call `reset()` on it.
- **Breaking:** the Vulkan backend needs Vulkan 1.3 with timeline semaphores and descriptor indexing. A GPU without them is passed over with a message, and the engine goes on to WebGPU.
- Vulkan: dynamic rendering replaces render passes and framebuffers, so a resize rebuilds images and no pipeline.
- Vulkan: one timeline semaphore replaces the fences of frames, uploads and deferred deletion. Binary semaphores are kept only for the swapchain, one per image.
- Vulkan: synchronization2 barriers, and uploads submitted together with the frame that uses them.
- **Breaking:** a web page has to request a WebGPU device and set `Module.preinitializedWebGPUDevice` before it loads the module. `index.html` does.
- On the web `readPixels()` and `readBuffer()` return false.
- `renderer.api` falls back in the order Vulkan, WebGPU, software. `"opengl"` and `"metal"` log a warning and pick the default.
- AuraUI draws through `drawQuads()`: 24 bytes a quad, against four vertices and a re-sent index buffer. Colours are packed once per command, and a quad past 2048 device pixels goes out as two so its size stays exact.
- `apps/Bench` writes its quads with `allocateQuads()`; `AURA_BENCH_API=webgpu|software` picks the backend. Sandbox's sprite and OrgLogo's orb are `drawQuads()` quads.
- WebGPU: consecutive batches with the same transform share one uniform and keep their bind group set.
- `tests/benchmark_runtime <api> ...` fails (exit 8) when the engine fell back to another backend, instead of passing on it. `benchmark_runtime <api> quads` checks the instanced path against the expansion.
- Vulkan: `createBuffer()` buffers are device-local; `updateBuffer()` between frames goes through the upload batch instead of waiting for the GPU, and `readBuffer()` copies out.
- Vulkan: a pass records inline. With workers it executes their secondary buffers where they were recorded (`VK_KHR_maintenance7`), or records into secondary buffers throughout on a device without it.
- Vulkan: the GPU is chosen among those that can present to the window, so a laptop's other GPU is taken instead of the backend failing.
- Vulkan opens `libvulkan.so` at run time on Android too.
- **Breaking:** `createMaterial()` before `initialize()` returns an invalid handle on the GPU backends, as the other create calls do.
- `gpu::apiErrors()`: the errors Vulkan's validation and WebGPU have reported. `benchmark_runtime <api> arena` times the frame arena.
- **Breaking:** requires libwma 1.0.0-rc.1 (`find_package(wma 1.0.0)`); libwma's API is 0.12.0's.
- **Breaking:** `IGpuBackend` create calls take the handle to create at, and backends implement `destroy()`; `IRenderer` implementations add `destroyTexture()`, `destroyVertexBuffer()` and `destroyIndexBuffer()`. Only for code that implements a backend or a renderer, which docs/18 does not count as public API.
- A lost Vulkan device no longer throws out of `beginFrame()` or `endFrame()`: the frame is dropped and `deviceLost()` turns true, as on WebGPU.
- Nothing below `Engine` reads the `AuraSettings` singleton: the Vulkan backend, `IRenderer::run()` and `UIView` use the settings `initialize()` was given.
- docs/16 describes the WGSL interface every backend shares; docs/01 asks for naga instead of `glslc`.

### Removed

- **Breaking:** the OpenGL and Metal backends, `RendererChoice::OPENGL` and `METAL`, `AURA_ENABLE_OPENGL` and `AURA_ENABLE_METAL`, and the GLSL and MSL fields of `PipelineDesc` and `ComputeDesc`. Give WebGPU the same shader in WGSL; docs/16 lists the bindings.
- **Breaking:** `IRenderer::clipCorrection()`. Render targets have the same orientation on every backend, so drop the factor.
- `vendor/glad`, `vendor/KHR` and `vendor/metal-cpp`.

### Fixed

- `AssetLoader::poll()`: a callback that threw dropped the callbacks finished with it, and `pending()` never reached zero again. They now wait for the next `poll()`.
- `benchmark_runtime`'s checks wait for a window that is not ready for a frame, instead of skipping it.
- `resizeRenderTarget()` inside a frame destroyed images the frame had recorded; it now returns false there.
- `handleWindowChanges()` threw when the swapchain could not be rebuilt, rebuilt it under a frame being recorded, and built a zero-sized one for a minimized window. It now marks the surface lost, and waits for a frame between frames.
- A material made before `initialize()` shifted every later material by one, past the end of the backend's on WebGPU.
- A normal, metallic-roughness or emissive map that is drawn as white (a depth map, or a texture past what the shaders tell apart) no longer keeps its flag, which bent the normals.
- Vulkan: running out of memory for a buffer threw instead of returning an invalid handle. WebGPU took the error object it then gets for a buffer or a texture as a success.
- Vulkan: `drawIndirectFirstInstance` is turned on, so a `DrawIndexedIndirect::firstInstance` other than 0 is defined.
- Vulkan: the queue was made from a family chosen without the window's surface, which could differ from the one its command pools were made for.
- WebGPU: the device-lost flag was written from the callback's thread without synchronization.
- WebGPU: a surface with no area (minimized) is no longer configured at zero size.
- The Android build linked Vulkan 1.3 entry points the NDK does not export.
- `AuraUIDemo --smoke-test` looked for a four-entry backend dropdown, which has had three since OpenGL and Metal went.
- Tests: `test_gpu_renderer` (headless, a scripted backend) and `test_gpu_backends` (Vulkan under validation and WebGPU, against `AURA_TEST_DISPLAY`) guard the above.
- The tests link with `AURA_ENABLE_CPU=OFF`.

## [0.12.0]

Needs libwma 0.12.0.

### Added

- `run()` passes its callback a `Frame`, libwma's `wma::Frame`: `dt` and `time` in seconds, the iteration `index`, the framebuffer `size` with `aspect()`, and `resized`, true on the first iteration and after each resize. A callback without the argument still works.
- `Camera::setAspect()` rebuilds a perspective projection for a new width / height, keeping its field of view and depth range.
- `IRenderer::setCamera(camera)` and `drawMesh(mesh, material, model)`: one call per object instead of `setTransform(camera.buildUBO(model))`, `bindMaterial()` and `drawMesh()`.
- `aura/Aura3D.h` includes the engine, renderer, camera, materials, meshes and glTF models.
- `apps/Bench`: the Redixel fps-bench scene, tiers and JSON report on Aura3D (Vulkan, desktop).

### Changed

- **Breaking:** `Engine` is `aura3d::Engine`. `getRenderer()`, `getSettings()` and `getBackend()` became `renderer()` and `settings()`, which return references, and `backend()`; `audio()` returns a reference.
- **Breaking:** a material without an `albedo` samples white, and an invalid `MaterialHandle` (in `bindMaterial()`, `DrawItem` or the instanced and indirect draws) draws with `Material{}`. Both used to keep whatever an earlier draw bound.
- docs/08 and docs/09 poll held keys with `keyboard.isKeyDown()`.
- Vulkan: the first swapchain is logged at INFO with its present mode by name; rebuilds log at DEBUG.
- Sandbox built without AuraUI shows no FPS readout; with it, the readout is a UI label.

### Removed

- `gfx::Canvas`, `IRenderer::drawBatch(const Canvas &)` and `IRenderer::canvasView()`. Build `BatchVertex` and index arrays and pass them to `drawBatch()`.
- `ColorsDefinitions.h` and its `colors::` constants: engine colours are `glm::vec4`.
- `IRenderer::getCurrentMaterial()`.
- `TextOverlay` and `TextOverlayDesc`. Draw text with AuraUI: a `ui::Label` in a `ui::UIView`, or `ui::DrawList::drawText()`.

### Fixed

- docs/09's game kept its startup aspect ratio and stretched after a resize.
- Vulkan: `present.mode: immediate` gets Immediate where the surface supports it; it took Mailbox whenever Mailbox was also there, and warned that Immediate was unsupported.

## [0.11.0]

Needs libwma 0.11.0.

### Added

- `run()` skips idle frames: a frame begins at the first call that records and is presented only if the window's pass was opened. Otherwise the window keeps its last frame and the loop sleeps in `waitEvents()` (#42).
- `beginRenderPass()` returns whether there is a frame to draw into. `beginRenderPass(target)` returns whether the offscreen pass opened, even while minimized.
- `test_frame_conformance` replays one window scenario (first frame, idle, expose, resize, minimize, move) on every backend and compares the window's pixels. It needs Xvfb through `AURA_TEST_DISPLAY` (#46).

### Changed

- `needsFrame()` and `frameBegun()` are the same on every backend (#43, #44).
- `beginFrame()`, `endFrame()` and `beginRenderPass()` are no longer virtual. Backends override the private `_acquireFrame()`, `_acquireWindowTarget()`, `_presentFrame()` and `_openRenderPass()`. `createWindow()` left `IRenderer`, and private members start with `_`.
- Inside `run()` the frame, and a pending resize, begins at the first `beginRenderPass()`.
- `endFrame()` presents on every backend, so a loop of your own must not call `swapBuffers()` as well.
- Vulkan: a Mailbox swapchain has two more images (7.6% more frames on an RTX 4060).
- docs/03 and docs/14 describe the new loop (#47).

### Fixed

- A hidden window no longer freezes or stalls an app whose present waits for the display. No frame starts while libwma reports the window `occluded` or not `readyToPresent()`, and Vulkan reports the mode its swapchain really has, so `immediate` falling back to Fifo is paced too.
- `present.mode: immediate` falls back to Mailbox before Fifo.
- `renderer.vulkan.gpu` works again, and a CPU rasteriser no longer outranks a real GPU. The chosen GPU is logged.
- Vulkan: `surfaceLost` stays set until the surface is rebuilt.
- An idle window no longer goes blank after an expose, and a minimized window drops UI hover and press (#45).
- An app can see a window resize: each reader keeps its own `wma::ResizeWatch` (#41).

## [0.10.0]

### Added

- PBR shading on Vulkan, OpenGL and Metal (metallic-roughness GGX): `Material` gains `normalMap`, `metallicRoughness`, `emissiveMap` and `emissive`, and `setLights()` takes directional, point, spot and ambient lights. The software backend keeps Lambert.
- Your own shaders: `createPipeline()` and `drawPipeline()` take SPIR-V (Vulkan), GLSL (OpenGL) or MSL (Metal) and read constants, textures and uniform buffers up to `pipelineLimits()`. Not on the software backend; OpenGL ES and WebGL compile but are untested, Metal has never run. See docs/16.
- `TextureFormat::Depth` render targets (depth maps), `clipCorrection(target)`, and `createBuffer()` buffers as uniform buffers.
- `IRenderer::caps()` / `RendererCaps`: what a backend supports beyond the common API.
- Render targets (`createRenderTarget()`, `beginRenderPass(target)`, `renderTargetTexture()`, `readPixels()`, `resizeRenderTarget()`) and `createTexture(TextureDesc, pixels)` with formats, mip chain and sampler settings.
- glTF 2.0 import (`gltf::load()`, `uploadModel()`) with skins and animations, CPU skinning (`gltf::animate()`, `updateSkins()`), and `IRenderer::updateMesh()`.
- Compute and indirect drawing (`createCompute()`, `dispatch()`, `drawMeshInstancedIndirect()`; the software backend runs a C++ kernel), `drawMeshInstanced()` and frustum culling.
- `AssetLoader`: models and images decoded on background threads, handed back by `poll()`.
- Shader hot reload (`reloadShaders()`, `renderer.shader_hot_reload`) and `renderer.vulkan.pipeline_cache`.
- `aura/Core/Culling.h` (`Aabb`, `Frustum`, `transformed()`): the boxes the renderer culls with, and `meshBounds()` for your own.
- AuraUI: `Widget::interaction()`, `pick()`, `isAncestorOf()`, `paintAlpha()`, `rowHeight()`, `Control::paintSurface()` and `textInsets()`.
- Golden-image tests for the software and GPU backends.
- Metal: its side of the above, except depth targets, is written and parses against metal-cpp on Linux (Apple headers stubbed), but has not been built, linked or run; no Apple machine was available.

### Changed

- **API break:** one light model. `setLights(std::span<const gfx::Light>)` replaces `setLight()`, `getLight()`, `gfx::LightUBO` and `gfx::PunctualLight`; ambient is a light of its own.
- **API break (AuraUI):** `OverlayDesc`'s flags are one `OverlayFlags`, `AccessibilityInfo`'s bools one `AccessibilityState`, `Shortcut`'s modifiers one `Shortcut::Mods`, and `ColorSet::pick()` takes an `Interaction`.
- Scene shading is PBR on the GPU backends; `Material::roughness` defaults to 1.0 (was 0.5, unused).
- Apps' resources and SPIR-V are restaged on every build, so a shader edit reaches a running app without relinking.
- `AURA_VERSION_*` come from `VERSION` (it said 0.3.0).
- Internal: state bools became flag and state enums, `IRenderer` owns the window and bound state, `ColorsDefinitions.h` declares colours with `AURA_COLOR` (`NAME_F` values are now exact), and large files were split.

### Fixed

- Vulkan: a frame that drew only into render targets presented the swapchain image in the wrong layout; RGBA16F uploads used misaligned staging offsets; a pipeline with no descriptor sets got a null set layout.

### Removed

- `ResourceManager` and `Engine::resources()` (use `createTextureFromFile()`, `MeshLoader::loadOBJ()` and `AudioEngine::loadClip()`), and `aura/Utils/FutureJoiner.h`.
- Unused code: `CpuFrameBufferManager`'s 2D API and the Vulkan buffer managers' in-place updates and mapped path.

## [0.9.1]

### Changed

- `vendor/stb`: using stb code if some known fixes applied

## [0.9.0]

Needs libwma 0.10.0.

### Added

- `AURA_VULKAN_DYNAMIC_LOADER` (Linux, default ON): libvulkan is opened with `dlopen()`. Without a Vulkan loader `RendererFactory` falls back to OpenGL, then the software renderer, instead of the program failing to start. The entry points are pointers in `namespace aura3d`, so a program that also calls libvulkan keeps its own. A call missing from `VkSymbols.inc` fails to compile.
- A renderer that is available but fails to start (no GPU driver, no display for GL) hands over to the next in the chain, at startup and in `Engine::switchBackend()`.
- `AURA_STATIC_RUNTIME`: links libstdc++ and libgcc statically (Linux, GCC), so the program does not need the build machine's GLIBCXX.
- `AURA_CPU_LEVEL`: x86-64 microarchitecture level for Release builds that are shipped.
- `linux-dist` preset (`x86-64-v2`, static runtime) and `ci/dist/`: the old-glibc build image, a portability check for the binaries, and the tarball a release ships.
- The window backend falls back through `wma::selectUsableBackend()` when the chosen one cannot run on this machine.

### Changed

- **`AURA_NATIVE_OPTIMIZE` defaults to OFF** (was ON). `linux-release` keeps it ON for machine-local builds.
- Linux builds no longer link libvulkan or libGL.
- `RendererFactory::isAvailable(VULKAN)` is false where the Vulkan loader is missing.
- `linux-dist` and the release jobs build without LTO.

### Fixed

- Release archives held only LTO objects, which link with nothing but the exact compiler that built them.
- `Engine::switchBackend()` to a backend that failed to start left it adopted half-built, with the asset cache pointing at the destroyed renderer.

## [0.8.0]

Needs libwma 0.8.2.

### Added

- Settings: one declaration (`AURA_SETTINGS`) generates keys, validation, JSON Schema and reference; layered sources.
- Clipboard (`IClipboard`, `WindowClipboard`); `TextField` copy, cut, paste, undo, redo.
- Animation: `UIRoot::animate()`, `Tween`; `Widget` opacity and translation; `DrawList` effects.
- Overlay enter and exit transitions.
- Accessibility: open overlays in the tree, modal dialogs.
- Tunables: `Metrics`, `ScrollPhysics`, `WindowChrome`, `ViewScaling`, double click, caret blink, history limit, cursor clearance, Vulkan recording and ring sizes.
- `Part::Popup`, `utf8::sanitize()`.
- `UIView::setBottomInset()`, `touchDown`/`touchMoved`/`touchUp`.

### Changed

- **Breaking:** settings file layout (`present.*`, `renderer.api`, `renderer.vulkan.*`, `audio.volume`, `logging.file`).
- **Breaking:** settings API (`get(setting::…)`, `configure()`).
- `present.mode` decides vsync on every backend; `fifo` is the default.
- `Menu` and `Dropdown` style from `Part::Popup`, not `Part::Tooltip`.
- Licensing: full Apache-2.0, `NOTICE`, `THIRD_PARTY_LICENSES.md`.

### Fixed

- Vulkan: swapchain size and orientation on Android and X11; rebuild on every resize event.
- Premultiplied-alpha colour interpolation.
- `TextField`: idle redraw, control characters, invalid UTF-8, passphrase kept in history, typing not ended by a press elsewhere.
- Overlays: enter before placement, exit that never finishes, `UIRoot` teardown with a drop-down open.
- `AudioEngine`: NaN output, small listener axes.
- `Box` NaN bounds, `ScrollView` division by zero.
- Settings: trailing `--set`, oversized integers.

## [0.7.1]

Needs libwma 0.7.0.

### Fixed

- A long press that picks something up, such as a drag started from a timer, lost the finger to the scroll view underneath on the next move: it begins without a move, so there was no moment to take the press from `onPointerIntercept()`. `UIRoot::claimPointer()` takes the press in progress for a widget and keeps scroll views out of what is left of it.

## [0.7.0]

Needs libwma 0.7.0.

### Added

- `UIView::setZoom()` and `zoomStep()`: the user's zoom, 50 % to 300 % on a ladder, on top of the display's scale. `zoomChanged` reports it so an application can keep it; what triggers it (a shortcut, the wheel) is the application's.

### Fixed

- Text was not shaped again when the scale changed, so after a DPI or zoom change a `Label`, `TextField` or `Dropdown` drew its old glyph bitmaps stretched, which looks blurred. `ShapedText::scale` records the scale a run was shaped at, and these widgets shape again when it differs.

## [0.6.0]

Needs libwma 0.7.0.

### Added

- The pointer follows what is under it. `Widget::cursor()` names an image (default: none, so an ancestor's applies); every `Control` is a hand, `TextField` an I-beam, and a disabled widget shows the arrow. `UIRoot::cursor()` resolves it from the captor or the hovered widget, and `UIView` sets it on the window when it changes. `Control::setCursor()` overrides a control's image; the window's caption buttons keep the arrow.

### Fixed

- `WidgetStyle::padding`, documented as the text's inset from the component's edges, was not applied by `TextField` and `Dropdown`, which drew from the border, nor by a `Button` whose label is aligned to one side. All three now inset the content by it on both sides (`contentInsets()`), and a `Dropdown` no longer counts it twice when it measures.

## [0.5.0]

Needs libwma 0.6.0.

### Added

- Finger drags scroll. `ScrollView` takes a touch drag past an 8 px slop, from anywhere in its content, and cancels the button or field under the finger so it does not click when it lifts. It carries on after a quick flick and slows to a stop; touching it stops it, and that touch does not click what is under the finger. A drag it cannot follow (it fits, or it is at that end) goes to an outer scroll view. A mouse drag still does not scroll.
- `Widget::onPointerIntercept()`, offered a press and its moves before the widget that has the pointer sees them, deepest widget first. Only to widgets whose `Widget::interceptsPointer(kind)` accepted the press (no by default; `ScrollView` says yes to a finger), so a mouse press, or a touch with no scroll view under it, does no work on its moves. `PointerKind` and `PointerEvent::kind` / `pressPosition`; `UIRoot::pointerDown()` and `pointerUp()` take the kind, and `UIRoot::time()` is the clock a gesture measures speed by.

### Changed

- `UIView` uses `IWindowManager::getContentScale()`. The tree is laid out in units that many times larger than the window's, and every position the window reports is divided by it, so a phone's density is no longer ignored: AuraUI drew at 1x on Android. Nothing changes where the scale is 1.
- On touch, `TextField` focuses when the finger lifts, not when it lands, so a drag that starts on a field scrolls the page instead of raising the keyboard.

### Fixed

- `Label` started at a fixed 14 px instead of `Metrics::fontSize`, against its own documentation, so changing the theme's font size or scaling it for density skipped every label that had not set a size. A default label now follows the theme; `fontSize()` reports 0 until one is set.
- The Android project carried SDL's Java half at 3.4.10 while the native library is whatever SDL3 is installed, and SDL refuses to start on a mismatch. The Java now comes from the SDL3 install's jar.

## [0.4.1]

### Fixed

- Software renderer kept its first frame size after a resize: the rest of the window stayed black and the client-side title bar drew clipped. It now follows the window, in pixels on HiDPI, and `needsFrame()` reports a pending resize.

## [0.4.0]

### Added

- Client-side window decorations: a dark `DefaultWindowDecoration` with native minimize, maximize and close, dragging and edge resize, on every WMA backend. Replace it with an `IWindowDecoration` or `nullptr`; `UIRoot::setDecoration()` frames any content.
- `window.decorations` (`"server"` / `"client"`) and `AuraConfig::Window::decorations`.
- `OverlayLayer::hasLightDismissible()`.
- `gfx::Canvas`: lines, rectangles and triangles in one `drawBatch(canvas)` call, with depth-tested world lines (`IRenderer::canvasView()`).
- `IRenderer::gpuTiming()`: GPU frame time on Vulkan, OpenGL and Metal in `AURA_PROFILE_FRAME` builds; unavailable elsewhere.
- `benchmark_runtime` modes `raster` and `canvas`, and `AURA_BENCH_WINDOW` to pick the window backend.

### Changed

- Software rasterizer 6–14× faster at 1080p, using AVX2, SSE2 and NEON.
- Linear blending with sRGB storage on every backend, so colours match everywhere. Colours are linear; convert hex values.
- OpenGL runs on SDL3, X11, Wayland and GLFW, with batched uploads and draws, a camera uniform block, and a split into `GlTargetManager`, `GlBatchManager` and `GlShaderManager`.
- Vulkan: faster parallel recording, batch buffers in system memory, one bindless texture table, a lazily built recording pool, and a dynamic-offset camera ring.
- Built-in shaders embedded at build time from `resources/shaders`; the generated headers and scripts are gone. Vulkan builds need `glslc` or `glslangValidator`.
- Font atlases use single-channel coverage; new rounded, proportional bitmap font, also used by the software `drawText()`.
- Requires WMA 0.5 and ink 0.6.
- **Breaking:** `drawBatch2D()` and `gfx::Vertex2D` became `drawBatch()` and `gfx::BatchVertex` with a `gfx::BatchSpace`.
- **Breaking:** `TextOverlay::drawText()` and `drawFPS()` became `addText()` and `addFPS()`.
- **Breaking:** `FontAtlas::takeUpload(revision)` replaces `takeDirtyUpload()` and returns R8 coverage.
- **Breaking:** `IGpuDebugSource` reports memory only; GPU time is `IRenderer::gpuTiming()`.
- **Breaking:** removed `gfx::Mesh2D`, `RENDERER_MODE_LIST` and `CpuFrameBufferManager`'s `drawTriangle()`, `drawTriangle2D()`, `submitTriangles()` and `submitTriangles2D()`; use `queueTriangle()`.

### Fixed

- Vulkan meshes used a stale camera when `setTransform()` followed `beginRenderPass()`.
- World-space batches after `drawMeshes()` used the last item's model matrix on every backend.
- Vulkan camera ring overflow (now 1024 cameras), a double-evaluated `VK_RESULT_CHECK`, a per-frame exception reading settings, and batch-buffer growth failures.
- OpenGL: double present under `run()`, wrong HiDPI viewport, black pixel reads, and lost state after a batch.
- Software renderer: lighting under singular model transforms, per-present allocation, and destination alpha.
- Font caches shared by several UI renderers, rounded-widget corner artifacts, and icon sharpness at fractional UI scales.
- Sandbox's FPS counter drawing under the client-side title bar.

## [0.3.0]

### Added

- `UIView::update()` / `needsDraw()` / `draw()`: the two halves of `render()`,
  for a loop that skips presenting an unchanged frame. `render()` is unchanged
  and is exactly `update()` then `draw()`.
- `IRenderer::frameBegun()`: whether the last `beginFrame()` acquired a target.
  Vulkan and Metal skip the frame when they rebuild the swapchain or have no
  surface; a loop that draws only on change must know, or what it drew into
  that frame is lost until the next change.
- `IRenderer::needsFrame()`: the backend needs a frame although nothing changed
  -- a pending or just-finished swapchain rebuild on Vulkan, a dropped present
  on the CPU backend. `UIView::needsDraw()` includes it; before, a failed
  present or a lost surface under an idle tree left the window stale.

### Fixed

- Flush Vulkan mapped writes at allocation-relative offsets, reject overflowing
  texture regions across CPU/OpenGL/Vulkan, and bound mapped buffer updates.
- Join all Vulkan recording tasks on failure and preserve serial/threaded scene
  call order while compositing overlays last.
- Clip CPU triangles against the homogeneous frustum before perspective division.
- Resolve soft-wrap caret ambiguity with `CaretAffinity`; keep selection endpoints
  on their own lines.
- `Selectable::detail()`, the missing counterpart to `setDetail()`, so a list
  row's trailing text can be read back as its main text already could.
- `EmbeddedSpirv.h` and `EmbeddedMetalLib.h` match their generators again, which
  now emit `// clang-format off`. Regenerating no longer fails the format check.
- Look up ink before wma, so Aura3D's own lookup selects ink rather than wma's.
- Windows: find Vulkan Memory Allocator explicitly (vcpkg and the Vulkan SDK
  install it under `include/vma`) and install the vcpkg port in CI.
- Android script and Gradle build search the per-ABI prefix before the shared
  one, so the host SDL3 is no longer linked into an arm64 binary.
- `vendor/KHR/khrplatform.h` was a partial copy missing the real header's
  `_WIN64` branch: `GLintptr`/`GLsizeiptr` silently truncated to 32 bits on
  Win64 (LLP64), where `long` and pointers differ in width.
- Windows release: `MSYS_NO_PATHCONV=1` on the `lib.exe /NOLOGO` merge step.
  Git Bash was rewriting the bare `/NOLOGO` into a path under its own install
  dir, and `lib.exe` then read that path as an input file and failed.
- Order the audio retire handshake with seq_cst fences. Under acquire/release
  alone the C++ model let a clip be freed while a block that had not yet seen
  its stop still read it.
- Check changed C++ lines with clang-format and clang-tidy 21 in Linux Debug CI; export its compilation database and document local checks.

### Changed

- Audio callbacks consume bounded, preallocated voice/listener mailboxes without
  locks or heap operations. Control updates coalesce; `update()` reclaims unloaded
  clips after callback acknowledgement.
- Batch Vulkan texture uploads into three fenced staging slots; grow overlay
  buffers geometrically and retire old buffers after frame completion.
- Remove deliberate 100 ms Vulkan/OpenGL resize sleeps.
- Cache transformed/lit indexed CPU vertices and append directly to raster queues.
- Use Ink 0.5.0 `ArenaResource` for OBJ deduplication and `ParallelProcessor` for
  synchronous jobs; use inline storage for small, reentrant UI snapshots.

### Portability

- Keep Vulkan surface backend SDK includes in the implementation and guard them
  by the enabled window backend. Android Vulkan builds no longer require unused
  host GLAD or GLFW headers.

## [0.2.2]

### Added

- `FontAtlas::cornerRingMask()` and a rounded-ring path in `DrawListRenderer`: an outline is now built as a ring rather than laid down as a filled rounded rect for the fill to cover. A `strokeRect()`, a focus ring and any bordered widget whose fill is transparent or translucent used to arrive as a solid block of the border colour — every focused control, and every text field over a panel
- `Widget::effectivelyVisible()`, `Widget::onPointerCancel()` and `UIRoot::cancelInput()`: the three pieces a host needs to drop pointer capture, hover and focus when a window loses focus or a subtree is hidden
- Test suites `test_aui_lifecycle` and `test_aui_signal`; `test_aui_paint` gained backend-coverage checks that assert what the renderer actually filled, not what the draw list recorded

### Changed

- AuraUI source reorganized: `InputRouter` folded into `UIRoot` and `OverlayLayer`, widgets split into `Widgets/{Basic,Controls,Layouts,Menus,Navigation}`, `Style.cpp` became `Core/Theme.cpp`. `test_ui`/`test_ui_input` replaced by the per-area `test_aui_*` suites
- `IRenderer::run()` and the Vulkan and Metal backends no longer bind Escape to `cleanup()`. The binding destroyed the window from inside a live input callback, and Escape belongs to the application — a shell needs it to dismiss a popup
- `Selectable` insets its text by the style's padding, as `Button` already did; a tab strip drew as touching words without it

### Fixed

- `Signal` iterated a vector its own callbacks could reallocate, so connecting or disconnecting from inside an emission was a use-after-free
- Hiding a widget left the root holding it as focused, hovered or pointer-captured, so a hidden subtree kept taking input
- Pointer dispatch, the hover chain and the animation list walked raw pointers across handlers free to destroy them
- `AtlasTextShaper::setScale()` dropped every glyph page while retained runs still held page indices and UVs, so a DPI change blanked or corrupted text already on screen
- Corner masks allocated while a frame's quads were being emitted were uploaded a frame late
- Tab could leave a modal overlay, and focus could be set outside one

## [0.2.1]

### Fixed

- `cmake/Dependencies.cmake` never actually looked for glm — it resolved by accident wherever ink/wma's interface include path happened to carry it, so a from-scratch Windows configure failed on `glm/glm.hpp`. `find_package(glm CONFIG)` first, falling back to `find_path` plus an imported target where glm ships no CMake package; `cmake/Aura3DConfig.cmake.in` reproduces whichever path was taken
- Android install skipped `install()` entirely — no CMake package, no `find_package(Aura3D)`
- iOS: `std::format_to` needs 16.3+ (deployment target raised 16.0 → 16.3)
- Windows CI: vcpkg static triplet needs `CMAKE_MSVC_RUNTIME_LIBRARY` set explicitly

### Docs

- `IRenderer` frame-lifecycle comments rewritten to explain `run()` vs. hand-rolled loops instead of restating function names

## [0.2.0]

### Added

- `AudioEngine` (`Engine::audio()`, never null): WAV + Ogg Vorbis loading, fixed voice pool, per-voice/master gain, looping, pause/resume, 3D positional audio (distance attenuation + equal-power panning). Device I/O is `wma::IAudioDevice` (ALSA/SDL3/null). `ResourceManager::loadSound()`, new `audio` settings section. See docs/14
- Metal backend (`aura3d::mtl::MetalRenderer`), fourth `IRenderer` impl, Apple-only. Per-responsibility managers mirroring the Vulkan backend; MSL shaders embedded as source + optional precompiled `.metallib`; `vendor/metal-cpp` vendored private
- **AuraUI**, a retained widget toolkit (`aura3d::ui`), one include (`<aura/UI/UI.hpp>`), gated by `AURA_ENABLE_UI`. Layered: Core (values/signals/theme) → Text (shaping/wrap/carets, IME-correct, caret/selection, word wrap) → Layout (flex/grid constraints) → Widgets → UIRoot (dispatch/focus/Tab navigation/touch/shortcuts) → Backend (DrawList → draw calls, one draw call regardless of widget count via `FontAtlas::solidTexelUv()`, nine-slice rounded corners against an analytic coverage mask, no steady-state allocation) → UIView (wired to renderer+window). `Label`/`Image`/`Separator`/`Button`/`CheckBox`/`RadioButton`+`RadioGroup`/`Slider`/`ProgressBar`/`TextField`, built by composition. Accessibility tree, DPI-independent layout. See docs/14, `apps/AuraUIDemo`, and `apps/Sandbox`
- **AuraUI overlay layer** (`UIRoot::overlay()`): one mechanism for everything that escapes its parent's rectangle. `OverlayDesc` gives anchor + `Placement` (Below/Above/Right/Left/Over/Cursor/Center, each flipping then clamping to stay on screen), modality, light dismissal on outside-click and Escape, and an `onClosed` hook. Closing is deferred to the frame boundary, so a menu item can close the menu it lives in. Tab is trapped in the topmost overlay; Escape closes it before the focused widget sees the key
- AuraUI widgets on that layer: `Dropdown` (Space opens, arrows move, Enter takes, Escape closes; arrows step the selection while shut), `Menu` with items, shortcut labels, separators and nested submenus, and tooltips (`Widget::setTooltip()`, dwell-opened by the root, click-through so they never shield what is under them)
- AuraUI navigation widgets: `TabView` (animated selection underline, Left/Right to move), `CollapsingHeader` and `TreeNode` over a shared `Disclosure` base, and `Selectable` — one row widget that serves lists, drop-downs, menus and tabs by retargeting its `Part` (`Widget::setPart()`)
- `FontAtlas::convexMask()`: exact per-texel coverage of any convex polygon, by clipping it against each texel's square and taking the shoelace area — the general form of `cornerMask()`. Icons (`ui::icon::triangle`, `ui::icon::convex`) are one atlas cell and one textured quad each, antialiased, in the same batch as the text beside them, so a chevron or a disclosure arrow costs no draw call, no new command type and no backend case
- `Property::bind()` / `bindFrom()`: one-way reactive links between properties, undone by dropping the returned `ScopedConnection`
- `DrawList::drawMask()` (`DrawCommandType::Mask`): a tinted quad sampling a glyph-atlas cell — the one primitive every icon needs
- Type-safe resource handles: `Handle<Tag>` per resource kind (`VertexBufferHandle`, `TextureHandle`, `MeshHandle`, ...) instead of raw `u32` — cross-type misuse is now a compile error. Same runtime shape/cost
- Engine config in code (`AuraConfig`) — `Engine(config)` needs no settings file; `Engine(config, path)` layers a file over it. See docs/02
- WebAssembly is now installable (`find_package(Aura3D)` on the `wasm` preset)
- Tests: `test_audio_clip_loader`, `test_audio_engine`, `test_settings`, `test_texture_sampling`, plus five AuraUI suites — `test_aui_layout`, `test_aui_input`, `test_aui_text`, `test_aui_paint`, `test_aui_overlay` (228 checks: layout arithmetic, hit testing/capture, caret/byte round trips, single-batch and bounded-geometry properties, overlay placement/modality/deferred-close/focus-trapping)

### Changed

- `TextOverlay::drawFPS` now smooths (EMA, ~0.5s constant) instead of printing the raw per-frame reciprocal; `TextOverlay::fps()` reads it back
- Bilinear filtering on the software rasteriser's `Texture::sample()` (was point-sampled, undoing `FontAtlas`'s antialiasing)
- `Part` gained `Container` (transparent, for layout nodes) and `ProgressBar`; `Metrics` gained `fontSize`
- `Signal::connect` is not `[[nodiscard]]`
- Every platform installs into one prefix; library is ABI-tagged (`libaura3d_linux_x86_64.a`, etc.) instead of a per-platform directory
- `INVALID_HANDLE` removed — a default-constructed handle (`{}`) is now the invalid value

### Fixed

- Wayland: keyboard events (including AuraUI text input) could arrive with no xkb keymap loaded — subscribed a roundtrip too late (fixed in libwma)
- `cmake/Aura3DConfig.cmake.in` gated `find_dependency(OpenGL)` wrong for Emscripten

### Docs

- `docs/14-auraui-toolkit.md`: AuraUI, renumbered in ahead of Audio (12) and Debug & Benchmark Mode (13)

## [0.1.0]

First release: a working build across all three backends (Vulkan, OpenGL, CPU
software rasterizer) with file-based assets, camera, lighting, and materials
for multi-object 3D scenes.

### Added

- **GPU font rendering pipeline** (issue #14). Text costs a single draw call
  per batch instead of one per character, and no longer inherits the 3D
  scene's lighting.
  - `FontAtlas` (`aura/Core/AuraFont/FontAtlas.h`): loads `.ttf`/`.otf` at
    runtime via the vendored `stb_truetype` (`vendor/stb`), rasterizing each
    glyph lazily into a single large GPU texture (2048x2048 by default) packed
    with a shelf allocator. New characters are unioned into one dirty
    rectangle and uploaded as a sub-image, so a character costs a few hundred
    bytes rather than a full texture. Exposes UTF-8 decoding (`decodeUtf8`),
    kerning and vertical metrics, and falls back to the engine's embedded
    bitmap font when no font file can be loaded — which keeps text working on
    WASM and Android with no staged asset.
  - **Dedicated unlit 2D pipeline** on all three backends, independent of the
    3D scene: its own shaders (`resources/shaders/{vulkan,opengl}/*2d*`,
    `GL_VERTEX_2D`/`GL_FRAGMENT_2D`), an orthographic projection the backend
    derives from the framebuffer size, depth testing off and straight alpha
    blending on. Vulkan builds a second `VkGraphicsPipelineManager` with its
    own layout (one sampler in set 0, a 64-byte push-constant projection) and
    per-frame-in-flight dynamic vertex/index buffers.
  - `IRenderer::createDynamicTexture` / `updateTextureRegion`: allocate a
    texture once and patch sub-rectangles in place, so a growing atlas never
    re-consumes Vulkan descriptor-pool slots.
  - `IRenderer::drawBatch2D`: submits a whole batch of window-pixel-space 2D
    geometry as a **single draw call**.
  - `VkGraphicsPipelineManager::resetInterface` and the `PipelineOptions`
    struct (depth test / alpha blend / back-face culling), so a second pipeline
    can declare its own descriptor and push-constant interface.
  - `CpuFrameBufferManager::drawTriangle2D`: the software rasterizer's
    counterpart — affine interpolation, no depth interaction, source-over
    alpha blending.
  - `tests/test_font_atlas.cpp`: covers UTF-8 decoding, shelf packing,
    on-demand rasterization, dirty-rectangle tracking and load failures.
- **`TextOverlay`**: draws UTF-8 text (`std::string_view`) through the 2D
  pipeline above, with its own orthographic projection — no scene camera
  needed. Provides `measureText`, `lineHeight`, and per-call colour;
  configured through `TextOverlayDesc` (font path, pixel height, atlas size,
  colour).
- **Build system**: working CMake configuration for the engine, Sandbox app,
  and all three backends — `cmake/Assets.cmake` (`aura_compile_shaders`,
  `aura_copy_assets` helpers), `apps/Sandbox/CMakeLists.txt`,
  `scripts/gen_embedded_spirv.sh` to build `EmbeddedSpirv.h` from GLSL
  sources, `settings.wasm.json` for WASM builds.
- **Handle system**: `INVALID_HANDLE` sentinel and consistent 1-based handles
  for vertex buffers, index buffers, textures, meshes, and materials across
  all backends.
- **32-bit index buffers**: full `VK_INDEX_TYPE_UINT32` support on Vulkan
  alongside 16-bit, tracked per-buffer and used correctly at bind time.
- **Asset loading**
  - `ImageLoader`: decodes PNG/JPEG/TGA/BMP/PSD/GIF via `stb_image`, with an
    in-memory magenta/black checkerboard fallback when a file is missing or
    corrupt (`vendor/stb`).
  - `MeshLoader`: loads Wavefront OBJ via `tinyobjloader`, with vertex
    de-duplication, generated per-vertex normals when a file has none, and a
    cube fallback on failure (`vendor/tinyobj`). Includes embedded primitives:
    `createCube()`, `createSphere(subdivisions)`, `createPlane()`.
  - `IRenderer::createTextureFromFile`, `createCheckerboardTexture`,
    `createMesh`, `drawMesh` — backend-independent, built once on top of each
    backend's `createTextureFromPixels` primitive.
  - `ResourceManager`: path-keyed texture/mesh cache bound to a renderer,
    exposed via `Engine::resources()`.
- **Camera** (`aura::Camera`, header-only): perspective/orthographic
  projections, `lookAt` and yaw/pitch targeting, `buildUBO()` for direct use
  with `IRenderer::setTransform`.
- **Lighting**: `gfx::LightUBO` (directional light: direction, intensity,
  color, ambient) and `IRenderer::setLight`, implemented as Gouraud shading on
  the CPU backend, a uniform block on OpenGL, and a descriptor set on Vulkan.
- **Materials**: `Material` (albedo texture, tint, roughness, metallic) with
  `IRenderer::createMaterial` / `bindMaterial`.
- **Per-object transforms**: Vulkan pushes model + normal matrices via push
  constants on every draw, so multiple objects with distinct transforms
  render correctly within a single render pass.
- **Config**: `AuraSettings` typed accessors (window size, vsync, FPS limit,
  renderer backend, validation layers, asset paths) with defaults, plus
  `reload(path)`.
- **Renderer selection**: `RendererFactory::isAvailable()` and `resolve()` to
  query and degrade backend choice; `create()` falls back along
  Vulkan → OpenGL → Software when the requested backend wasn't compiled in.
- **Engine**: `switchBackend()` for runtime backend swaps, `getSettings()`,
  `resources()`.
- Full CSS named-color set in `ColorsDefinitions.h` (94 colors), plus the
  `Vertex2D` / `Mesh2D` / `FragmentInput2D` types.
- `apps/Sandbox/main.cpp`: a multi-object scene (floor, two spinning cubes, a
  sphere) demonstrating `Camera`, `ResourceManager`, `Material`, and
  per-object `drawMesh`.
- **CPU backend: multi-threaded rasterization.** `CpuFrameBufferManager`
  splits a frame's triangles into row-bands, one per hardware thread, and
  rasterizes every band concurrently (`drawTriangles` / `drawTriangles2D`);
  previously only the final present blit was parallel, so a several-thousand-
  triangle mesh rasterized entirely on the calling thread. `graphics.cpu_threads`
  (`AuraSettings::getCpuThreads()`) pins the worker count; `0` (default)
  auto-detects via `std::thread::hardware_concurrency()`.
- Backend-internal headers (`Vk*Manager`, `Gl*Manager`, `VulkanRenderer.h`,
  `OpenGLRenderer.h`, `CPURenderer.h`, ...) are now excluded from
  `cmake --install`, matching the "internals stay out of your include path"
  design principle — a consumer only ever sees `aura3d::IRenderer` and the
  backend-agnostic `Core`/`Renderer`/`Utils` API.
