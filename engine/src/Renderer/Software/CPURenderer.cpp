#include "aura/Renderer/Software/CPURenderer.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>

#include <glm/gtc/matrix_transform.hpp>

#include "aura/Core/AuraMath.h"
#include "aura/Core/AuraSettings/AuraSettings.h"
#include "aura/Core/JobSystem/JobSystem.h"
#include "aura/Core/Profiling/FrameProfiler.h"
#include "aura/aura.h"

namespace aura3d
{
namespace cpu
{

namespace
{

[[nodiscard]] bool validTextureSize(u32 width, u32 height, usize bytesPerPixel) noexcept
{
    return width > 0 && height > 0 && width <= static_cast<u32>(std::numeric_limits<i32>::max()) &&
           height <= static_cast<u32>(std::numeric_limits<i32>::max()) &&
           static_cast<usize>(width) <= std::numeric_limits<usize>::max() / height / bytesPerPixel;
}

//! sRGB byte to linear byte, rounded. Built on first use: std::pow cannot run at compile time.
const std::array<u8, 256> &srgbToLinear()
{
    static const std::array<u8, 256> table = []
    {
        std::array<u8, 256> table{};
        for (usize i = 0; i < table.size(); ++i)
        {
            const f32 c = static_cast<f32>(i) / 255.0f;
            const f32 linear = c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
            table[i] = static_cast<u8>(std::lround(linear * 255.0f));
        }
        return table;
    }();
    return table;
}

[[nodiscard]] u32 linearByte(f32 value) noexcept
{
    //! NaN fails the comparison and lands on 0.
    return value > 0.0f ? static_cast<u32>(std::lround(std::min(value, 1.0f) * 255.0f)) : 0u;
}

/// @p pixels, tightly packed in @p texture's format, into the rectangle at (@p x, @p y), as the linear ARGB8888 words
/// the rasteriser samples.
//! shortcut: linear 8-bit texels, so sRGB loses dark precision and half floats clamp to [0, 1]; store float texels if
//! the software path ever has to show HDR or banding-free gradients.
void writeTexels(Texture &texture, u32 x, u32 y, u32 width, u32 height, std::span<const std::byte> pixels)
{
    const usize rowBytes = width * static_cast<usize>(bytesPerTexel(texture.format));
    const std::array<u8, 256> &linear = srgbToLinear();
    for (u32 row = 0; row < height; ++row)
    {
        const auto *source = reinterpret_cast<const u8 *>(pixels.data()) + row * rowBytes;
        const usize first = static_cast<usize>(y + row) * static_cast<usize>(texture.width) + x;
        if (texture.format == TextureFormat::Coverage8)
        {
            std::memcpy(texture.coverage.data() + first, source, rowBytes);
            continue;
        }
        u32 *target = texture.data.data() + first;
        for (u32 column = 0; column < width; ++column)
        {
            const u8 *texel = source + column * static_cast<usize>(4);
            u32 r = texel[0], g = texel[1], b = texel[2], a = texel[3];
            if (texture.format == TextureFormat::Rgba8Srgb)
            {
                r = linear[r];
                g = linear[g];
                b = linear[b];
            }
            else if (texture.format == TextureFormat::Rgba16Float)
            {
                std::array<u16, 4> halves{};
                std::memcpy(halves.data(), source + column * sizeof(halves), sizeof(halves));
                r = linearByte(halfToFloat(halves[0]));
                g = linearByte(halfToFloat(halves[1]));
                b = linearByte(halfToFloat(halves[2]));
                a = linearByte(halfToFloat(halves[3]));
            }
            target[column] = (a << 24u) | (r << 16u) | (g << 8u) | b;
        }
    }
}

//! One level down, box-filtered: each output texel averages the 2x2 block it covers, clamped at an odd edge.
[[nodiscard]] Texture halve(const Texture &source)
{
    Texture level(std::max(source.width / 2, 1), std::max(source.height / 2, 1));
    level.wrapU = source.wrapU;
    level.wrapV = source.wrapV;
    level.nearest = source.nearest;
    for (i32 y = 0; y < level.height; ++y)
        for (i32 x = 0; x < level.width; ++x)
        {
            u32 sum[4]{};
            for (i32 dy = 0; dy < 2; ++dy)
                for (i32 dx = 0; dx < 2; ++dx)
                {
                    const u32 texel = source.texelClamped(x * 2 + dx, y * 2 + dy);
                    for (u32 c = 0; c < 4; ++c)
                        sum[c] += (texel >> (c * 8)) & 0xFFu;
                }
            u32 packed = 0;
            for (u32 c = 0; c < 4; ++c)
                packed |= ((sum[c] + 2) / 4) << (c * 8);
            level.data[static_cast<size_t>(y) * static_cast<size_t>(level.width) + static_cast<size_t>(x)] = packed;
        }
    return level;
}

} // namespace

CPURenderer::CPURenderer(const wma::WindowDetails &windowDetails) : IRenderer(windowDetails)
{
    INK_INFO << "Renderer - SOFTWARE";
}

CPURenderer::~CPURenderer()
{
    cleanup();
}

void CPURenderer::initialize(aura3d::AuraSettings *settings, const JobSystem *jobs)
{
    _settings = settings;

    //! Stored before _createWindow(): it builds _frameBufferManager, which
    //! dispatches both rasterisation and presentation through this pool
    //! instead of owning one of its own (see CpuFrameBufferManager's
    //! constructor comment).
    _jobs = jobs;

    _createWindow(settings->windowTitle().c_str(), settings->windowBackend());
}

void CPURenderer::_createWindow(const char *title, const wma::WindowBackend &wBackend)
{
    _windowManagerApi = makeWindow(wBackend, _windowDetails, wma::GraphicsAPI::CPU);
    _windowManagerApi->createWindow(title);

    CpuFrameBufferManager::Config cfg;
    cfg.width = _windowDetails.width;
    cfg.height = _windowDetails.height;
    cfg.useDepthBuffer = true;

    _frameBufferManager = std::make_unique<CpuFrameBufferManager>(*_windowManagerApi, cfg, *_jobs);
    _activeFrame = _frameBufferManager.get();

    INK_INFO << "CPURenderer: rasterising across " << _frameBufferManager->getWorkerCount()
             << " worker thread(s) (shared engine pool)";
}

void CPURenderer::handleWindowChanges()
{
    if (!_frameBufferManager)
        return;

    //! Pixels, not logical units: the surface lockFramebuffer() returns is a HiDPI window's backing store.
    const wma::FramebufferSize size = _windowManagerApi->getFramebufferSize();
    _frameBufferManager->resizeFramebuffer(size.width, size.height);
}

void CPURenderer::cleanup()
{
    clearSharedResources();
    _activeFrame = nullptr;
    _passTarget = {};
    _renderTargets.clear();
    _frameBufferManager.reset();
    _windowManagerApi.reset();
    _vertexBufferPool3d.clear();
    _indexBufferPool.clear();
    _texturePool.clear();
}

//! Everything here is freed at once when destroyed: only the CPU reads it, and only inside a call, so a slot is free
//! for the next resource straight away.
VertexBufferHandle CPURenderer::createVertexBuffer(std::vector<gfx::Vertex3D> &&vertices)
{
    return _vertexBufferPool3d.add(std::move(vertices));
}

bool CPURenderer::_updateVertexBuffer(VertexBufferHandle handle, std::span<const gfx::Vertex3D> vertices)
{
    std::vector<gfx::Vertex3D> *found = _vertexBufferPool3d.find(handle);
    if (!found)
        return false;
    std::vector<gfx::Vertex3D> &stored = *found;
    if (vertices.size() > stored.size())
        return false;
    std::ranges::copy(vertices, stored.begin());
    return true;
}

IndexBufferHandle CPURenderer::createIndexBuffer(std::vector<u16> &&indices)
{
    std::vector<u32> up;
    up.reserve(indices.size());
    for (u16 i : indices)
        up.push_back(static_cast<u32>(i));
    return _indexBufferPool.add(std::move(up));
}

IndexBufferHandle CPURenderer::createIndexBuffer(std::vector<u32> &&indices)
{
    return _indexBufferPool.add(std::move(indices));
}

TextureHandle CPURenderer::createTexture(const TextureDesc &desc, std::span<const std::byte> pixels)
{
    if (desc.format == TextureFormat::Depth)
    {
        INK_ERROR << "CPURenderer: TextureFormat::Depth is for render targets, and this backend has no depth targets";
        return {};
    }
    const bool coverage = desc.format == TextureFormat::Coverage8;
    const usize texelBytes = bytesPerTexel(desc.format);
    if (!validTextureSize(desc.width, desc.height, texelBytes) ||
        (!pixels.empty() && pixels.size() != static_cast<usize>(desc.width) * desc.height * texelBytes))
    {
        INK_ERROR << "CPURenderer: createTexture: the size is zero or too large, or the pixels do not match it";
        return {};
    }

    Texture base(static_cast<i32>(desc.width), static_cast<i32>(desc.height), coverage);
    base.format = desc.format;
    base.wrapU = desc.sampler.wrapU;
    base.wrapV = desc.sampler.wrapV;
    base.nearest = desc.sampler.magFilter == TextureFilter::Nearest;
    if (!pixels.empty())
        writeTexels(base, 0, 0, desc.width, desc.height, pixels);

    std::vector<Texture> chain;
    const u32 levels = desc.mipmaps && !coverage ? mipLevelCount(desc.width, desc.height) : 1u;
    chain.reserve(levels);
    chain.push_back(std::move(base));
    while (chain.size() < levels)
        chain.push_back(halve(chain.back()));
    chain.front().levels = levels;
    return _texturePool.add(std::move(chain));
}

void CPURenderer::updateTextureRegion(TextureHandle handle, u32 x, u32 y, u32 width, u32 height, const u8 *pixels)
{
    if (!pixels || width == 0 || height == 0)
        return;
    std::vector<Texture> *chain = _texturePool.find(handle);
    if (!chain || chain->empty())
    {
        INK_ERROR << "CPURenderer: updateTextureRegion on an unknown texture";
        return;
    }
    Texture &texture = chain->front();
    if (texture.levels > 1 || texture.format == TextureFormat::Rgba16Float)
    {
        INK_ERROR << "CPURenderer: updateTextureRegion on a mipmapped or half-float texture";
        return;
    }
    if (!regionFits(x, y, width, height, static_cast<u32>(texture.width), static_cast<u32>(texture.height)))
    {
        INK_ERROR << "CPURenderer: updateTextureRegion rectangle exceeds the texture bounds";
        return;
    }
    const usize bytes = static_cast<usize>(width) * height * bytesPerTexel(texture.format);
    writeTexels(texture, x, y, width, height, std::as_bytes(std::span{pixels, bytes}));
}

IRenderer::FrameReach CPURenderer::_acquireFrame()
{
    //! Every window backend reallocates its surface on resize; the planes follow here, before the frame records.
    if (windowShowable() && consumeResize())
        handleWindowChanges();
    if (!_frameBufferManager)
        return FrameReach::None;
    return windowShowable() ? FrameReach::WindowReady : FrameReach::Offscreen;
}

void CPURenderer::_openRenderPass()
{
    AURA_FRAME_SCOPE(FramePhase::BeginPass);

    _activeFrame = _frameBufferManager.get();
    _passTarget = {};
    if (_activeFrame)
        _activeFrame->clear(_clearColorU32);
}

bool CPURenderer::_openRenderPass(RenderTargetHandle target)
{
    AURA_FRAME_SCOPE(FramePhase::BeginPass);
    RenderTarget *chosen = _renderTargets.find(target);
    if (!chosen)
        return false;
    _activeFrame = chosen->frame.get();
    _passTarget = target;
    _activeFrame->clear(_clearColorU32);
    return true;
}

RendererCaps CPURenderer::caps() const noexcept
{
    return RendererCaps::RenderTargets | RendererCaps::Compute;
}

CpuFrameBufferManager *CPURenderer::getFrameBufferManager() noexcept
{
    return _frameBufferManager.get();
}

std::vector<std::byte> *CPURenderer::_bufferOf(BufferHandle handle) noexcept
{
    return _buffers.find(handle);
}

BufferHandle CPURenderer::createBuffer(usize bytes, std::span<const std::byte> initial)
{
    if (bytes == 0 || initial.size() > bytes)
        return {};
    std::vector<std::byte> buffer(bytes, std::byte{0});
    std::ranges::copy(initial, buffer.begin());
    return _buffers.add(std::move(buffer));
}

bool CPURenderer::updateBuffer(BufferHandle handle, usize offset, std::span<const std::byte> bytes)
{
    std::vector<std::byte> *buffer = _bufferOf(handle);
    if (!buffer || offset > buffer->size() || bytes.size() > buffer->size() - offset)
        return false;
    std::ranges::copy(bytes, buffer->begin() + static_cast<std::ptrdiff_t>(offset));
    return true;
}

bool CPURenderer::readBuffer(BufferHandle handle, usize offset, std::span<std::byte> out)
{
    std::vector<std::byte> *buffer = _bufferOf(handle);
    if (!buffer || offset > buffer->size() || out.size() > buffer->size() - offset)
        return false;
    std::copy_n(buffer->begin() + static_cast<std::ptrdiff_t>(offset), out.size(), out.begin());
    return true;
}

ComputeHandle CPURenderer::createCompute(const ComputeDesc &desc)
{
    if (!desc.cpu)
    {
        INK_ERROR << "CPURenderer: a compute kernel needs ComputeDesc::cpu to run on the software backend";
        return {};
    }
    return _kernels.add({.buffers = desc.buffers, .cpu = desc.cpu});
}

void CPURenderer::dispatch(ComputeHandle kernel, std::span<const BufferHandle> buffers, glm::uvec3 groups,
                           std::span<const std::byte> constants)
{
    const ComputeDesc *found = _kernels.find(kernel);
    if (!found || !_jobs)
        return;
    const ComputeDesc &desc = *found;
    std::vector<std::span<std::byte>> bound;
    for (const BufferHandle handle : buffers)
    {
        std::vector<std::byte> *buffer = _bufferOf(handle);
        if (!buffer)
            return;
        bound.emplace_back(*buffer);
    }
    if (bound.size() < desc.buffers)
        return;
    const u64 total = u64{groups.x} * groups.y * groups.z;
    if (total == 0 || total > static_cast<u64>(std::numeric_limits<i32>::max()))
        return;
    _jobs->dispatch(static_cast<i32>(total),
                    [&](i32 begin, i32 end)
                    {
                        for (auto g = static_cast<u32>(begin); g < static_cast<u32>(end); ++g)
                            desc.cpu(
                                {bound, {g % groups.x, g / groups.x % groups.y, g / (groups.x * groups.y)}, constants});
                    });
}

void CPURenderer::drawMeshInstancedIndirect(MeshHandle mesh, MaterialHandle material, BufferHandle instances,
                                            BufferHandle arguments, usize argumentOffset)
{
    DrawIndexedIndirect draw;
    if (!readBuffer(arguments, argumentOffset, std::as_writable_bytes(std::span(&draw, 1))) || draw.indexCount == 0)
        return;
    const std::vector<std::byte> *source = _bufferOf(instances);
    const usize available = source ? source->size() / sizeof(InstanceTransform) : 0;
    if (draw.firstInstance >= available)
        return;
    const usize count = std::min<usize>(draw.instanceCount, available - draw.firstInstance);
    std::vector<glm::mat4> models(count);
    for (usize i = 0; i < count; ++i)
        std::memcpy(&models[i], source->data() + (draw.firstInstance + i) * sizeof(InstanceTransform),
                    sizeof(glm::mat4));
    drawMeshInstanced(mesh, material, models);
}

RenderTargetHandle CPURenderer::createRenderTarget(const RenderTargetDesc &desc)
{
    if (desc.format == TextureFormat::Depth)
    {
        INK_ERROR << "CPURenderer: depth-only render targets are not supported";
        return {};
    }
    if (!_jobs || !validTextureSize(desc.width, desc.height, 4))
    {
        INK_ERROR << "CPURenderer: invalid render target dimensions";
        return {};
    }
    RenderTarget target;
    CpuFrameBufferManager::Config config;
    config.width = static_cast<i32>(desc.width);
    config.height = static_cast<i32>(desc.height);
    config.useDepthBuffer = desc.depth;
    target.frame = std::make_unique<CpuFrameBufferManager>(config, *_jobs);
    target.srgb = desc.format == TextureFormat::Rgba8Srgb;
    target.depth = desc.depth;
    std::vector<Texture> colour;
    colour.emplace_back(config.width, config.height);
    target.colour = _texturePool.add(std::move(colour));
    return _renderTargets.add(std::move(target));
}

bool CPURenderer::resizeRenderTarget(RenderTargetHandle handle, u32 width, u32 height)
{
    RenderTarget *found = _renderTargets.find(handle);
    if (!_jobs || !found || !validTextureSize(width, height, 4))
        return false;
    RenderTarget &target = *found;
    CpuFrameBufferManager::Config config;
    config.width = static_cast<i32>(width);
    config.height = static_cast<i32>(height);
    config.useDepthBuffer = target.depth;
    if (_activeFrame == target.frame.get())
        return false;
    target.frame = std::make_unique<CpuFrameBufferManager>(config, *_jobs);
    _texturePool[target.colour] = {Texture(config.width, config.height)};
    return true;
}

glm::uvec2 CPURenderer::targetSize(RenderTargetHandle target) const
{
    const RenderTarget *found = _renderTargets.find(target);
    if (!found)
        return glm::uvec2{0};
    const Texture &colour = _texturePool[found->colour].front();
    return {static_cast<u32>(colour.width), static_cast<u32>(colour.height)};
}

TextureHandle CPURenderer::renderTargetTexture(RenderTargetHandle target) const
{
    const RenderTarget *found = _renderTargets.find(target);
    return found ? found->colour : TextureHandle{};
}

bool CPURenderer::destroyTexture(TextureHandle texture)
{
    if (!_texturePool.contains(texture))
        return false;
    for (const RenderTarget &target : _renderTargets)
        if (target.colour == texture)
        {
            INK_ERROR << "destroyTexture: this is a render target's texture; destroyRenderTarget() frees both";
            return false;
        }
    if (_currentTexture == texture)
        _currentTexture = {};
    return _texturePool.remove(texture);
}

bool CPURenderer::destroyRenderTarget(RenderTargetHandle target)
{
    const RenderTarget *found = _renderTargets.find(target);
    if (!found)
        return false;
    if (_passTarget == target)
    {
        INK_ERROR << "destroyRenderTarget: the open pass draws into it; end the pass first";
        return false;
    }
    (void)_texturePool.remove(found->colour);
    return _renderTargets.remove(target);
}

bool CPURenderer::destroyBuffer(BufferHandle buffer)
{
    return _buffers.remove(buffer);
}

bool CPURenderer::destroyCompute(ComputeHandle kernel)
{
    return _kernels.remove(kernel);
}

bool CPURenderer::destroyVertexBuffer(VertexBufferHandle buffer)
{
    if (_currentVertexBuffer == buffer)
        _currentVertexBuffer = {};
    return _vertexBufferPool3d.remove(buffer);
}

bool CPURenderer::destroyIndexBuffer(IndexBufferHandle buffer)
{
    if (_currentIndexBuffer == buffer)
        _currentIndexBuffer = {};
    return _indexBufferPool.remove(buffer);
}

bool CPURenderer::readPixels(RenderTargetHandle target, std::span<u8> rgba)
{
    RenderTarget *found = _renderTargets.find(target);
    if (!found)
        return false;
    RenderTarget &chosen = *found;
    std::vector<u32> words(rgba.size() / 4);
    if (rgba.size() % 4 != 0 ||
        words.size() != static_cast<size_t>(chosen.frame->getWidth()) * static_cast<size_t>(chosen.frame->getHeight()))
        return false;
    chosen.frame->readColor(words);
    //! The plane holds sRGB-encoded words; a linear target reports what the GPUs store, the decoded value.
    for (size_t i = 0; i < words.size(); ++i)
    {
        const u32 w = words[i];
        const auto channel = [&](u32 shift)
        {
            const auto byte = static_cast<u8>((w >> shift) & 0xFFu);
            return chosen.srgb ? byte : srgbToLinear()[byte];
        };
        rgba[i * 4 + 0] = channel(16);
        rgba[i * 4 + 1] = channel(8);
        rgba[i * 4 + 2] = channel(0);
        rgba[i * 4 + 3] = static_cast<u8>(w >> 24u);
    }
    return true;
}

void CPURenderer::endRenderPass()
{
    /*
     * The frame's whole triangle queue is rasterised here, in one parallel
     * dispatch. This is the pass boundary in exactly the sense the GPU
     * backends use it -- the point past which no further geometry can arrive --
     * which is what makes it the right place to stop deferring. Present still
     * happens in endFrame().
     *
     * Which also makes EndPass the phase that owns essentially all of this
     * backend's cost: on the GPU backends the same scope closes a command
     * buffer, here it runs the rasteriser. Reading a phase breakdown across
     * backends means reading what each phase does on that backend, not
     * comparing the numbers directly.
     */
    AURA_FRAME_SCOPE(FramePhase::EndPass);

    if (!_activeFrame)
        return;
    _activeFrame->flush();
    if (RenderTarget *target = _renderTargets.find(_passTarget))
    {
        //! Into the target's texture, as the linear words this backend samples.
        Texture &texture = _texturePool[target->colour][0];
        target->frame->readColor({texture.data.data(), texture.data.size()});
        const std::array<u8, 256> &decode = srgbToLinear();
        for (u32 &w : texture.data)
            w = (w & 0xFF000000u) | (static_cast<u32>(decode[(w >> 16u) & 0xFFu]) << 16u) |
                (static_cast<u32>(decode[(w >> 8u) & 0xFFu]) << 8u) | decode[w & 0xFFu];
    }
    _activeFrame = _frameBufferManager.get();
    _passTarget = {};
}

bool CPURenderer::_presentFrame()
{
    bool presented = false;
    {
        AURA_FRAME_SCOPE(FramePhase::Present);
        //! A frame whose window pass never opened has nothing for the window: the planes still hold the last one.
        if (frameBegun())
        {
            //! False when there was no surface to copy into: that frame never reached the screen
            presented = _frameBufferManager && _frameBufferManager->renderFramebuffer();
        }
    }

    //! Braced above so the present scope has closed before the frame does.
    AURA_FRAME_END();
    return presented;
}

void CPURenderer::setClearColor(f32 r, f32 g, f32 b, f32 a)
{
    //! Linear, like the GPU backends' clear values, which their sRGB targets encode.
    _clearColorU32 = CpuFrameBufferManager::packLinearColor({r, g, b, a});
}

namespace
{

[[nodiscard]] glm::vec3 safeNormal(glm::vec3 value) noexcept
{
    const f32 length2 = glm::dot(value, value);
    return length2 > 0 ? value / std::sqrt(length2) : glm::vec3{0};
}

//! Lambert from the directional lights plus the ambient ones; point and spot lights need RendererCaps::Pbr.
struct VertexLighting
{
    std::array<glm::vec3, gfx::kMaxLights> toLight{};
    std::array<glm::vec3, gfx::kMaxLights> radiance{};
    usize directional = 0;
    glm::vec3 ambient{0.0f};

    explicit VertexLighting(std::span<const gfx::Light> lights) noexcept
    {
        for (const gfx::Light &light : lights)
            if (light.type == gfx::LightType::Ambient)
                ambient += light.color * light.intensity;
            else if (light.type == gfx::LightType::Directional)
            {
                toLight[directional] = safeNormal(-light.direction);
                radiance[directional++] = light.color * light.intensity;
            }
    }
};

[[nodiscard]] ClipVertex transformVertex(const gfx::Vertex3D &v, const glm::mat4 &mvp, const glm::mat3 &normal,
                                         const VertexLighting &lighting) noexcept
{
    const glm::vec3 n = safeNormal(normal * v.normal);
    glm::vec3 light = lighting.ambient;
    for (usize i = 0; i < lighting.directional; ++i)
        light += lighting.radiance[i] * std::max(glm::dot(n, lighting.toLight[i]), 0.0f);
    return {mvp * glm::vec4(v.pos, 1), v.texCoord, glm::vec4(glm::vec3(v.color) * light, v.color.a)};
}

} // anonymous namespace

const Texture *CPURenderer::_resolveTexture(TextureHandle handle) const
{
    const std::vector<Texture> *mips = _texturePool.find(handle);
    return !mips || mips->empty() ? nullptr : &mips->front();
}

void CPURenderer::drawIndexed(u32 indexCount, u32 instanceCount)
{
    if (!_activeFrame)
        return;

    const std::vector<gfx::Vertex3D> *boundVertices = _vertexBufferPool3d.find(_currentVertexBuffer);
    const std::vector<u32> *boundIndices = _indexBufferPool.find(_currentIndexBuffer);
    if (!boundVertices || !boundIndices)
        return;

    const auto &verts = *boundVertices;
    const auto &indices = *boundIndices;

    const Texture *texture = _resolveTexture(_currentTexture);

    const float W = static_cast<float>(_activeFrame->getWidth());
    const float H = static_cast<float>(_activeFrame->getHeight());
    const glm::mat4 MVP = _currentTransform.proj * _currentTransform.view * _currentTransform.model;
    const glm::mat3 normalMatrix = gfx::normalMatrixOf(_currentTransform.model);

    const u32 safeCount = std::min(indexCount, static_cast<u32>(indices.size()));
    const u32 triCount = safeCount / 3;

    if (++_drawStamp == 0)
    {
        for (auto &vertex : _transformed)
            vertex.stamp = 0;
        ++_drawStamp;
    }
    // Keep constructed entries across smaller draws; the stamp invalidates
    // their contents without reinitializing an entire vertex buffer.
    if (_transformed.size() < verts.size())
        _transformed.resize(verts.size());
    const VertexLighting lighting(_lights);
    const auto vertex = [&](u32 index) -> const ClipVertex &
    {
        auto &cached = _transformed[index];
        if (cached.stamp != _drawStamp)
        {
            cached.vertex = transformVertex(verts[index], MVP, normalMatrix, lighting);
            cached.stamp = _drawStamp;
        }
        return cached.vertex;
    };
    for (usize t = 0; t < triCount; ++t)
    {
        const u32 i0 = indices[t * 3], i1 = indices[t * 3 + 1], i2 = indices[t * 3 + 2];
        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size())
            continue;
        clipTriangle(vertex(i0), vertex(i1), vertex(i2), W, H,
                     [&](const ScreenTriangle &triangle)
                     {
                         _activeFrame->queueTriangle(triangle, texture);
                     });
    }

    (void)instanceCount;
}

void CPURenderer::draw(u32 vertexCount, u32 instanceCount)
{
    if (!_activeFrame)
        return;

    const std::vector<gfx::Vertex3D> *boundVertices = _vertexBufferPool3d.find(_currentVertexBuffer);
    if (!boundVertices)
        return;

    const auto &verts = *boundVertices;

    const Texture *texture = _resolveTexture(_currentTexture);

    const float W = static_cast<float>(_activeFrame->getWidth());
    const float H = static_cast<float>(_activeFrame->getHeight());
    const glm::mat4 MVP = _currentTransform.proj * _currentTransform.view * _currentTransform.model;
    const glm::mat3 normalMatrix = gfx::normalMatrixOf(_currentTransform.model);

    const u32 safeCount = std::min(vertexCount, static_cast<u32>(verts.size()));
    const u32 triCount = safeCount / 3;

    const VertexLighting lighting(_lights);
    for (usize t = 0; t < triCount; ++t)
    {
        const auto a = transformVertex(verts[t * 3], MVP, normalMatrix, lighting);
        const auto b = transformVertex(verts[t * 3 + 1], MVP, normalMatrix, lighting);
        const auto c = transformVertex(verts[t * 3 + 2], MVP, normalMatrix, lighting);
        clipTriangle(a, b, c, W, H,
                     [&](const ScreenTriangle &triangle)
                     {
                         _activeFrame->queueTriangle(triangle, texture);
                     });
    }

    (void)instanceCount;
}

glm::uvec2 CPURenderer::renderTargetSize() const noexcept
{
    if (!_activeFrame)
        return glm::uvec2{0};
    return {static_cast<u32>(std::max(_activeFrame->getWidth(), 0)),
            static_cast<u32>(std::max(_activeFrame->getHeight(), 0))};
}

void CPURenderer::drawBatch(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices,
                            TextureHandle texture, gfx::BatchSpace space)
{
    AURA_FRAME_SCOPE(space == gfx::BatchSpace::Screen ? FramePhase::RecordOverlay : FramePhase::RecordScene);
    if (!_activeFrame || vertices.empty() || indices.empty())
        return;

    const Texture *sampled = _resolveTexture(texture);
    // Screen batches already use the rasterizer's pixel and depth coordinates.
    if (space == gfx::BatchSpace::Screen)
    {
        _activeFrame->queueScreenTriangles(vertices, indices, sampled);
        return;
    }

    const f32 width = static_cast<f32>(_activeFrame->getWidth());
    const f32 height = static_cast<f32>(_activeFrame->getHeight());
    const glm::mat4 transform = batchTransform(space);
    const auto emit = [&](const ScreenTriangle &triangle)
    {
        _activeFrame->queueTriangle(triangle, sampled, CpuFrameBufferManager::RasterMode::Batch);
    };
    const auto toClip = [&](const gfx::BatchVertex &v) -> ClipVertex
    {
        return {transform * glm::vec4(v.pos, 1), v.texCoord, v.color};
    };

    for (usize t = 0; t + 2 < indices.size(); t += 3)
    {
        const u32 i0 = indices[t], i1 = indices[t + 1], i2 = indices[t + 2];
        if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size())
            continue;
        clipTriangle(toClip(vertices[i0]), toClip(vertices[i1]), toClip(vertices[i2]), width, height, emit, false);
    }
}

} // namespace cpu
} // namespace aura3d
