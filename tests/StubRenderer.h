#ifndef AURA_TEST_STUB_RENDERER_H
#define AURA_TEST_STUB_RENDERER_H

#pragma once

#include <algorithm>
#include <unordered_map>
#include <vector>

#include "aura/Renderer/IRenderer.h"

namespace aura3d::test
{

/// An IRenderer whose every backend call is inert, for tests that check what reaches one: a subclass overrides
/// drawBatch() and whatever else it inspects. Textures are kept on the CPU, and handles count from 1 like the real
/// backends', so isValidHandle() accepts them.
class StubRenderer : public IRenderer
{
  public:
    struct Texture
    {
        u32 width = 0;
        u32 height = 0;
        u32 texelBytes = 4; //!< 1 for coverage, else 4; alpha, or the coverage, is the last.
        std::vector<u8> texels;
    };

    std::unordered_map<TextureHandle, Texture> textures;
    usize uploads = 0;         //!< updateTextureRegion() calls.
    bool failTextures = false; //!< createTexture() fails, as on a device out of memory.
    RendererChoice backend = RendererChoice::SOFTWARE;
    wma::IWindowManager *window = nullptr; //!< What getWindowManager() returns: none unless a test sets one.

    StubRenderer() : IRenderer(wma::WindowDetails{})
    {
    }

    TextureHandle createTexture(const TextureDesc &desc, std::span<const std::byte> pixels) override
    {
        if (failTextures)
            return {};
        const auto handle = ++_next;
        Texture &texture = textures[handle];
        texture = {desc.width, desc.height, bytesPerTexel(desc.format), {}};
        texture.texels.resize(usize(desc.width) * desc.height * texture.texelBytes);
        if (!pixels.empty())
            texture.texels.assign(reinterpret_cast<const u8 *>(pixels.data()),
                                  reinterpret_cast<const u8 *>(pixels.data()) + pixels.size());
        return handle;
    }

    void updateTextureRegion(TextureHandle handle, u32 x, u32 y, u32 width, u32 height, const u8 *pixels) override
    {
        ++uploads;
        Texture &texture = textures.at(handle);
        const usize texel = texture.texelBytes;
        for (u32 row = 0; row < height; ++row)
            std::copy_n(pixels + usize(row) * width * texel, width * texel,
                        texture.texels.data() + (usize(y + row) * texture.width + x) * texel);
    }

    void setTransform(const gfx::TransformUBO &ubo) override
    {
        _currentTransform = ubo;
    }
    wma::IWindowManager *getWindowManager() override
    {
        return window;
    }
    RendererChoice getBackendType() const override
    {
        return backend;
    }

    // Inert: nothing here is drawn.
    void endRenderPass() override
    {
    }
    void drawIndexed(u32, u32) override
    {
    }
    void draw(u32, u32) override
    {
    }
    void setClearColor(f32, f32, f32, f32) override
    {
    }
    void initialize(AuraSettings *, const JobSystem *) override
    {
    }
    void handleWindowChanges() override
    {
    }
    void cleanup() override
    {
    }
    VertexBufferHandle createVertexBuffer(std::vector<gfx::Vertex3D> &&) override
    {
        return {};
    }
    IndexBufferHandle createIndexBuffer(std::vector<u16> &&) override
    {
        return {};
    }
    IndexBufferHandle createIndexBuffer(std::vector<u32> &&) override
    {
        return {};
    }
    bool destroyTexture(TextureHandle texture) override
    {
        return textures.erase(texture) > 0;
    }
    bool destroyVertexBuffer(VertexBufferHandle) override
    {
        return false;
    }
    bool destroyIndexBuffer(IndexBufferHandle) override
    {
        return false;
    }

  protected:
    FrameReach _acquireFrame() override
    {
        return FrameReach::WindowReady;
    }
    bool _presentFrame() override
    {
        return true;
    }
    void _openRenderPass() override
    {
    }

  private:
    TextureHandle _next{0};
};

} // namespace aura3d::test

#endif // AURA_TEST_STUB_RENDERER_H
