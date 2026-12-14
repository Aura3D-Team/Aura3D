#include "aura/Renderer/Gpu/GpuRenderer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "aura/aura.h"

namespace aura3d
{
namespace gpu
{

namespace
{

//! White with the coverage in alpha, what Coverage8 samples as, for a backend that has no such texture. Without
//! @p coverage it is transparent white: black would darken the edges of what is drawn into it, once filtered.
[[nodiscard]] std::vector<std::byte> expandCoverage(usize texels, std::span<const std::byte> coverage)
{
    std::vector<std::byte> rgba(texels * 4, std::byte{255});
    for (usize i = 0; i < texels; ++i)
        rgba[i * 4 + 3] = coverage.empty() ? std::byte{0} : coverage[i];
    return rgba;
}

//! Whether @p backend can take @p shader: Vulkan reads its SPIR-V, WebGPU its WGSL.
[[nodiscard]] bool usable(const Shader &shader, RendererChoice backend) noexcept
{
    return backend == RendererChoice::VULKAN ? isSpirv(shader.spirv) : !shader.wgsl.empty();
}

constexpr const char *kNoShader = " needs shaders for this backend; aura_add_shaders() makes them from WGSL";

} // namespace

// Geometry

VertexBufferHandle GpuRenderer::createVertexBuffer(std::vector<gfx::Vertex3D> &&vertices)
{
    const std::vector<gfx::Vertex3D> owned = std::move(vertices);
    const VertexBufferHandle at = _vertexCounts.next();
    if (_state == State::Closed || owned.empty() || !at.isValid() || !_backend->createVertexBuffer(at, owned))
        return {};
    _vertexCounts.put(at, static_cast<u32>(owned.size()));
    return at;
}

template <typename Index> IndexBufferHandle GpuRenderer::_createIndices(const std::vector<Index> &indices)
{
    const IndexBufferHandle at = _indexCounts.next();
    if (_state == State::Closed || indices.empty() || !at.isValid() ||
        !_backend->createIndexBuffer(at, std::as_bytes(std::span{indices}), sizeof(Index)))
        return {};
    _indexCounts.put(at, static_cast<u32>(indices.size()));
    return at;
}

IndexBufferHandle GpuRenderer::createIndexBuffer(std::vector<u16> &&indices)
{
    return _createIndices(std::vector{std::move(indices)});
}

IndexBufferHandle GpuRenderer::createIndexBuffer(std::vector<u32> &&indices)
{
    return _createIndices(std::vector{std::move(indices)});
}

bool GpuRenderer::_updateVertexBuffer(VertexBufferHandle handle, std::span<const gfx::Vertex3D> vertices)
{
    //! A copy between passes, so draws recorded earlier in this frame still see the old vertices.
    const u32 *count = _vertexCounts.find(handle);
    if (!count || _state != State::Recording || vertices.size() > *count)
        return false;
    const Slice staged = _backend->arena().store(std::as_bytes(vertices), 4);
    if (!staged)
        return false;
    _backend->copyToVertices(staged, handle);
    return true;
}

// Textures

bool GpuRenderer::_validSize(const char *what, u32 width, u32 height) const
{
    const u32 limit = _state == State::Closed ? 0 : _backend->limits().textureSize;
    if (width > 0 && height > 0 && width <= limit && height <= limit)
        return true;
    INK_ERROR << what << ": " << width << "x" << height << " does not fit this device (1 to " << limit << " a side)";
    return false;
}

TextureHandle GpuRenderer::createTexture(const TextureDesc &desc, std::span<const std::byte> pixels)
{
    if (!_validSize("createTexture", desc.width, desc.height))
        return {};
    const usize texels = static_cast<usize>(desc.width) * desc.height;
    if (desc.format == TextureFormat::Depth ||
        (!pixels.empty() && pixels.size() != texels * bytesPerTexel(desc.format)))
    {
        INK_ERROR << "createTexture: takes width * height texels of a colour format; createRenderTarget() makes depth "
                     "maps";
        return {};
    }

    TextureDesc made = desc;
    const bool coverage = desc.format == TextureFormat::Coverage8;
    made.mipmaps = desc.mipmaps && !coverage && mipLevelCount(desc.width, desc.height) > 1;
    const TextureHandle handle = _textures.next();
    if (!handle.isValid())
        return {};
    bool created = false;
    if (coverage && !_backend->limits().coverage)
    {
        made.format = TextureFormat::Rgba8Unorm;
        created = _backend->createTexture(handle, made, expandCoverage(texels, pixels));
    }
    else
        created = _backend->createTexture(handle, made, pixels);
    if (!created)
        return {};

    _textures.put(handle, {.size = {desc.width, desc.height},
                           .format = desc.format,
                           .updatable = !made.mipmaps && desc.format != TextureFormat::Rgba16Float});
    if (handle.slot() == _backend->limits().textures + 1)
        INK_WARN << "createTexture: " << handle.slot() << " textures at once, and the engine's shaders see the first "
                 << _backend->limits().textures << "; from this one on they show white";
    return handle;
}

void GpuRenderer::updateTextureRegion(TextureHandle handle, u32 x, u32 y, u32 width, u32 height, const u8 *pixels)
{
    const Texture *texture = _textures.find(handle);
    if (!texture || !pixels || width == 0 || height == 0)
        return;
    if (!texture->updatable || !regionFits(x, y, width, height, texture->size.x, texture->size.y))
    {
        INK_ERROR << "updateTextureRegion: needs an 8-bit texture without mipmaps and a rectangle inside it";
        return;
    }
    const usize count = static_cast<usize>(width) * height;
    const auto texels = std::as_bytes(std::span{pixels, count * bytesPerTexel(texture->format)});
    if (texture->format == TextureFormat::Coverage8 && !_backend->limits().coverage)
        _backend->writeTexture(handle, {x, y}, {width, height}, expandCoverage(count, texels));
    else
        _backend->writeTexture(handle, {x, y}, {width, height}, texels);
}

TextureHandle GpuRenderer::_colour(TextureHandle handle)
{
    const Texture *texture = _textures.find(handle);
    if (!texture || handle.slot() > _backend->limits().textures)
        return _white;
    if (texture->format != TextureFormat::Depth)
        return handle;
    if (!std::exchange(_warnedDepthTexture, true))
        INK_WARN << "The engine's shaders cannot sample a depth map, so it shows white; read it in a pipeline of your "
                    "own (PipelineDesc::depthTextures)";
    return _white;
}

MaterialHandle GpuRenderer::createMaterial(const Material &material)
{
    //! Handle n is the backend's material n, and the backend has none before initialize() makes the default one: a
    //! handle given out now would name the wrong material ever after. Refused, as every other create call is.
    if (_state == State::Closed)
    {
        INK_ERROR << "createMaterial: the renderer is not initialized";
        return {};
    }
    const MaterialHandle handle = IRenderer::createMaterial(material);
    if (handle.slot() < _backend->limits().materials)
        _writeMaterial(handle, material);
    else if (handle.isValid())
        INK_WARN << "createMaterial: material " << handle.slot() << " is past the " << _backend->limits().materials
                 << " this device keeps at once; it draws with the default one's factors";
    return handle;
}

void GpuRenderer::_writeMaterial(MaterialHandle handle, const Material &material)
{
    //! A map the engine's shaders cannot sample is bound as white; its flag goes too, or the shader would read white as
    //! a normal or a roughness of 1.
    gfx::MaterialUniforms uniforms = materialUniforms(material);
    const std::array given{material.normalMap, material.metallicRoughness, material.emissiveMap};
    constexpr std::array kFlags{gfx::MaterialUniforms::kNormalMap, gfx::MaterialUniforms::kMetallicRoughnessMap,
                                gfx::MaterialUniforms::kEmissiveMap};
    std::array<TextureHandle, 3> maps{};
    for (usize i = 0; i < maps.size(); ++i)
    {
        maps[i] = _colour(given[i]);
        if (maps[i] != given[i])
            uniforms.maps &= ~kFlags[i];
    }
    _backend->createMaterial(handle, uniforms, maps);
}

u32 GpuRenderer::_materialIndex(MaterialHandle handle) const noexcept
{
    //! Slots count from 1 and the default material is the backend's slot 0, so the two line up.
    return getMaterial(handle) && handle.slot() < _backend->limits().materials ? handle.slot() : 0;
}

// Render targets

RenderTargetHandle GpuRenderer::createRenderTarget(const RenderTargetDesc &desc)
{
    if (!_validSize("createRenderTarget", desc.width, desc.height))
        return {};
    if (desc.format == TextureFormat::Coverage8)
    {
        INK_ERROR << "createRenderTarget: TextureFormat::Coverage8 cannot be drawn into";
        return {};
    }
    const TextureHandle picture = _textures.next();
    const RenderTargetHandle handle = _targets.next();
    if (!picture.isValid() || !handle.isValid() || !_backend->buildTarget(handle, picture, desc))
        return {};
    _textures.put(picture, {.size = {desc.width, desc.height}, .format = desc.format, .target = true});
    _targets.put(handle, {desc, picture});
    return handle;
}

bool GpuRenderer::resizeRenderTarget(RenderTargetHandle handle, u32 width, u32 height)
{
    Target *target = _targets.find(handle);
    if (!target || !_validSize("resizeRenderTarget", width, height))
        return false;
    //! A frame being recorded may already refer to the old images: destroying them would invalidate its command buffer,
    //! and once submitted they live until it completes.
    //!   https://docs.vulkan.org/spec/latest/chapters/cmdbuffers.html#commandbuffers-lifecycle
    //!   https://docs.vulkan.org/spec/latest/chapters/resources.html#VUID-vkDestroyImage-image-01000
    if (_state != State::Idle)
    {
        INK_ERROR << "resizeRenderTarget: between frames only, as the frame being recorded may use the old images";
        return false;
    }
    if (target->desc.width == width && target->desc.height == height)
        return true;
    RenderTargetDesc desc = target->desc;
    desc.width = width;
    desc.height = height;
    if (!_backend->buildTarget(handle, target->picture, desc))
        return false;
    target->desc = desc;
    _textures[target->picture].size = {width, height};
    return true;
}

TextureHandle GpuRenderer::renderTargetTexture(RenderTargetHandle handle) const
{
    const Target *target = _targets.find(handle);
    return target ? target->picture : TextureHandle{};
}

glm::uvec2 GpuRenderer::targetSize(RenderTargetHandle handle) const
{
    const Target *target = _targets.find(handle);
    return target ? glm::uvec2{target->desc.width, target->desc.height} : glm::uvec2{0};
}

bool GpuRenderer::readPixels(RenderTargetHandle handle, std::span<u8> rgba)
{
    const Target *target = _targets.find(handle);
    if (!target || target->desc.format == TextureFormat::Depth ||
        rgba.size() != static_cast<usize>(target->desc.width) * target->desc.height * 4)
        return false;
    if (target->desc.format != TextureFormat::Rgba16Float)
        return _backend->readTexture(target->picture, std::as_writable_bytes(rgba));

    std::vector<u16> halves(rgba.size());
    if (!_backend->readTexture(target->picture, std::as_writable_bytes(std::span{halves})))
        return false;
    std::ranges::transform(halves, rgba.begin(),
                           [](u16 half)
                           {
                               //! Not a clamp: a NaN has to come out as something, and this makes it 0.
                               const f32 value = halfToFloat(half);
                               return value > 0.0f ? static_cast<u8>(std::lround(std::min(value, 1.0f) * 255.0f))
                                                   : u8{0};
                           });
    return true;
}

// Buffers

BufferHandle GpuRenderer::createBuffer(usize bytes, std::span<const std::byte> initial)
{
    if (_state != State::Closed && bytes > _backend->limits().bufferSize)
    {
        INK_ERROR << "createBuffer: " << bytes << " bytes; this device's largest buffer is "
                  << _backend->limits().bufferSize;
        return {};
    }
    const BufferHandle at = _buffers.next();
    if (_state == State::Closed || bytes == 0 || initial.size() > bytes || !at.isValid() ||
        !_backend->createBuffer(at, bytes, initial))
        return {};
    _buffers.put(at, bytes);
    return at;
}

bool GpuRenderer::updateBuffer(BufferHandle handle, usize offset, std::span<const std::byte> bytes)
{
    ensureFrame();
    const usize *size = _buffers.find(handle);
    if (!size || offset > *size || bytes.size() > *size - offset || _state == State::InPass)
        return false;
    if (offset % 4 != 0 || bytes.size() % 4 != 0)
    {
        //! https://www.w3.org/TR/webgpu/#dom-gpuqueue-writebuffer
        INK_ERROR << "updateBuffer: writes multiples of 4 bytes, at multiples of 4";
        return false;
    }
    if (bytes.empty())
        return true;
    if (_state == State::Idle)
    {
        _backend->writeBuffer(handle, offset, bytes);
        return true;
    }
    const Slice staged = _backend->arena().store(bytes, 4);
    if (!staged)
        return false;
    _backend->copyToBuffer(staged, handle, offset);
    return true;
}

bool GpuRenderer::readBuffer(BufferHandle handle, usize offset, std::span<std::byte> out)
{
    const usize *size = _buffers.find(handle);
    if (!size || offset > *size || out.size() > *size - offset)
        return false;
    return out.empty() || _backend->readBuffer(handle, offset, out);
}

// Shaders

PipelineLimits GpuRenderer::pipelineLimits() const noexcept
{
    return _state == State::Closed ? PipelineLimits{} : _backend->limits().pipeline;
}

PipelineHandle GpuRenderer::createPipeline(const PipelineDesc &desc)
{
    if (_state == State::Closed || !usable(desc.vertex, _backend->choice()) ||
        !usable(desc.fragment, _backend->choice()))
    {
        INK_ERROR << "createPipeline" << (_state == State::Closed ? " needs an initialised renderer" : kNoShader);
        return {};
    }
    const PipelineLimits limits = pipelineLimits();
    if (desc.textures > limits.textures || desc.buffers > limits.buffers || desc.constantBytes > limits.constantBytes ||
        desc.constantBytes % 16 != 0)
    {
        INK_ERROR << "createPipeline: this device lets a pipeline read " << limits.textures << " textures, "
                  << limits.buffers << " uniform buffers and " << limits.constantBytes
                  << " bytes of constants (a multiple of 16)";
        return {};
    }
    const PipelineHandle at = _pipelines.next();
    if (!at.isValid() || !_backend->createPipeline(at, desc))
        return {};
    _pipelines.put(at, {desc.input, desc.textures, desc.depthTextures, desc.buffers, desc.constantBytes});
    return at;
}

ComputeHandle GpuRenderer::createCompute(const ComputeDesc &desc)
{
    if (_state == State::Closed || !usable(desc.shader, _backend->choice()) || desc.buffers == 0)
    {
        INK_ERROR << "createCompute"
                  << (_state == State::Closed ? " needs an initialised renderer"
                      : desc.buffers == 0     ? " needs at least one buffer"
                                              : kNoShader);
        return {};
    }
    const ComputeHandle at = _kernels.next();
    if (!at.isValid() || !_backend->createKernel(at, desc))
        return {};
    _kernels.put(at, desc.buffers);
    return at;
}

// Destroying

u64 GpuRenderer::_reuseTime() const noexcept
{
    //! Freed while frame N is recorded (or after it), a slot may still be read by frame N and those in flight before
    //! it. beginFrame() for frame N + framesInFlight waits for frame N's slot, so by then none of them can be running.
    //! The extra frame is margin. Frames after N never see the slot: the handle is stale for them.
    return _framesBegun + (_state == State::Closed ? 0 : _backend->limits().framesInFlight) + 1;
}

void GpuRenderer::_forgetTexture(TextureHandle handle)
{
    //! The backend's copy of a material holds the texture's slot itself, which a later texture may take: every material
    //! that names the texture is written again, now with white in its place.
    _materials.forEach(
        [&](MaterialHandle material, const Material &value)
        {
            if (material.slot() < _backend->limits().materials &&
                (value.normalMap == handle || value.metallicRoughness == handle || value.emissiveMap == handle))
                _writeMaterial(material, value);
        });
    if (_currentTexture == handle)
        _currentTexture = {};
}

bool GpuRenderer::destroyTexture(TextureHandle handle)
{
    const Texture *texture = _textures.find(handle);
    if (!texture || handle == _white || handle == _farDepth)
        return false;
    if (texture->target)
    {
        INK_ERROR << "destroyTexture: this is a render target's texture; destroyRenderTarget() frees both";
        return false;
    }
    _textures.remove(handle, _reuseTime());
    _backend->destroy(handle);
    _forgetTexture(handle);
    return true;
}

bool GpuRenderer::destroyRenderTarget(RenderTargetHandle handle)
{
    const Target *target = _targets.find(handle);
    if (!target)
        return false;
    if (_state == State::InPass && _passTarget == handle)
    {
        INK_ERROR << "destroyRenderTarget: the open pass draws into it; end the pass first";
        return false;
    }
    const TextureHandle picture = target->picture;
    const u64 reuse = _reuseTime();
    _targets.remove(handle, reuse);
    _backend->destroy(handle);
    _textures.remove(picture, reuse);
    _backend->destroy(picture);
    _forgetTexture(picture);
    return true;
}

bool GpuRenderer::destroyMaterial(MaterialHandle handle)
{
    if (!IRenderer::destroyMaterial(handle))
        return false;
    _backend->destroy(handle);
    return true;
}

bool GpuRenderer::destroyBuffer(BufferHandle handle)
{
    if (!_buffers.remove(handle, _reuseTime()))
        return false;
    _backend->destroy(handle);
    return true;
}

bool GpuRenderer::destroyPipeline(PipelineHandle handle)
{
    if (!_pipelines.remove(handle, _reuseTime()))
        return false;
    _backend->destroy(handle);
    return true;
}

bool GpuRenderer::destroyCompute(ComputeHandle handle)
{
    if (!_kernels.remove(handle, _reuseTime()))
        return false;
    _backend->destroy(handle);
    return true;
}

bool GpuRenderer::destroyVertexBuffer(VertexBufferHandle handle)
{
    if (!_vertexCounts.remove(handle, _reuseTime()))
        return false;
    _backend->destroy(handle);
    if (_currentVertexBuffer == handle)
        _currentVertexBuffer = {};
    return true;
}

bool GpuRenderer::destroyIndexBuffer(IndexBufferHandle handle)
{
    if (!_indexCounts.remove(handle, _reuseTime()))
        return false;
    _backend->destroy(handle);
    if (_currentIndexBuffer == handle)
        _currentIndexBuffer = {};
    return true;
}

bool GpuRenderer::reloadShaders(const std::filesystem::path &directory)
{
    if (_state != State::Idle)
        return false;
    const char *variant = _backend->choice() == RendererChoice::VULKAN ? "vulkan" : "webgpu";
    const auto scene = ShaderFile::load(directory / (std::string{"scene_"} + variant));
    const auto batch = ShaderFile::load(directory / (std::string{"batch_"} + variant));
    if (!scene || !batch)
        return false;
    if (!usable(scene->shader(), _backend->choice()) || !usable(batch->shader(), _backend->choice()))
    {
        INK_ERROR << "reloadShaders: " << directory.string() << " has no " << variant << " shaders";
        return false;
    }
    return _backend->reload({scene->shader(), batch->shader()});
}

} // namespace gpu
} // namespace aura3d
