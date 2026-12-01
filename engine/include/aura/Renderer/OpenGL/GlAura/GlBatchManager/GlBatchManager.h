#ifndef GLBATCHMANAGER_H
#define GLBATCHMANAGER_H

#pragma once

#include <span>
#include <vector>

#include <glad/glad.h>

#include "aura/Core/AuraCore.h"
#include "aura/Renderer/OpenGL/GlAura/GlTextureManager/GlTextureManager.h"

namespace aura3d
{
namespace gl
{

/// Unlit batches. Small ones are staged and drawn together, one upload and one draw per run of
/// the same texture and transform; large ones go straight to the driver. Quads are one instanced draw each.
class GlBatchManager
{
  public:
    GlBatchManager();
    ~GlBatchManager();

    /// @p textures must outlive this; @p fallback is sampled for an invalid texture.
    void create(GlTextureManager &textures, TextureHandle fallback);

    /// Both return whether they drew, which leaves the batch program, VAO and blend state current.
    [[nodiscard]] bool draw(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices,
                            TextureHandle texture, const glm::mat4 &transform);
    bool flush();

    /// One instanced draw of @p quads, after whatever draw() staged; leaves the same state current.
    void drawQuads(std::span<const gfx::Quad> quads, TextureHandle texture, const glm::mat4 &transform);

    void cleanup() noexcept;

  private:
    struct Run
    {
        glm::mat4 transform;
        TextureHandle texture;
        u32 firstIndex;
        u32 indexCount;
    };

    struct Program
    {
        GLuint id = 0;
        GLint transformLoc = -1;
        GLint coverageLoc = -1;
        //! Last coverageOnly value given to the program; -1 before the first.
        GLint coverage = -1;
    };

    static void createProgram(Program &program, const char *vertex, const char *fragment);
    //! Makes @p program current, with the depth and blend state every batch draws under.
    static void useProgram(const Program &program);
    //! Binds @p texture (or the fallback) to unit 0 and tells @p program whether it is coverage-only.
    void bindTexture(Program &program, TextureHandle texture);
    void submit(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices, std::span<const Run> runs);

    GlTextureManager *_textures = nullptr;
    TextureHandle _fallback;
    Program _batch;
    Program _quad;
    GLuint _vao = 0;
    GLuint _vbo = 0;
    GLuint _ebo = 0;
    GLuint _quadVao = 0;
    GLuint _quadVbo = 0;
    GLsizeiptr _vboBytes = 0;
    GLsizeiptr _eboBytes = 0;
    GLsizeiptr _quadBytes = 0;

    std::vector<gfx::BatchVertex> _vertices;
    //! Rebased to the staged vertices, so one set of attribute pointers serves every run.
    std::vector<u32> _indices;
    std::vector<Run> _runs;
};

} // namespace gl
} // namespace aura3d

#endif // GLBATCHMANAGER_H
