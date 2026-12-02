#include "aura/Renderer/OpenGL/GlAura/GlBatchManager/GlBatchManager.h"

#include <algorithm>
#include <cstring>

#include <glm/gtc/type_ptr.hpp>

#include "aura/Renderer/OpenGL/EmbeddedGlsl.h"
#include "aura/Renderer/OpenGL/GlAura/GlShaderManager/GlShaderManager.h"

namespace aura3d
{
namespace gl
{

namespace
{

//! From this size, copying into staging costs more than the draw call a merge would save.
constexpr usize kDirectBytes = static_cast<usize>(INK_KIB_TO_BYTES(64));

//! Orphans the store bound at @p target, so the copy never waits on draws still reading it.
//! The store keeps the largest size seen, which spares the driver a reallocation per size.
void orphanUpload(GLenum target, GLsizeiptr &capacity, std::span<const std::byte> bytes)
{
    const auto size = static_cast<GLsizeiptr>(bytes.size());
    capacity = std::max(capacity, size);
    glBufferData(target, capacity, nullptr, GL_STREAM_DRAW);
#ifndef __EMSCRIPTEN__
    //! Writing into the store itself saves the driver's staging copy; WebGL2 cannot map.
    if (void *store = glMapBufferRange(target, 0, size, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT))
    {
        std::memcpy(store, bytes.data(), bytes.size());
        if (glUnmapBuffer(target))
            return;
    }
#endif
    glBufferSubData(target, 0, size, bytes.data());
}

} // namespace

GlBatchManager::GlBatchManager() = default;
GlBatchManager::~GlBatchManager()
{
    cleanup();
}

void GlBatchManager::create(GlTextureManager &textures, TextureHandle fallback)
{
    _textures = &textures;
    _fallback = fallback;
    createProgram(_batch, gl_batch_vert, gl_batch_frag);
    createProgram(_quad, gl_quad_vert, gl_batch_frag);

    glGenVertexArrays(1, &_vao);
    glGenBuffers(1, &_vbo);
    glGenBuffers(1, &_ebo);
    glBindVertexArray(_vao);
    glBindBuffer(GL_ARRAY_BUFFER, _vbo);

    // OpenGL requires byte offsets encoded as pointers when a VBO is bound.
    // NOLINTBEGIN(performance-no-int-to-ptr)
    constexpr auto stride = static_cast<GLsizei>(sizeof(gfx::BatchVertex));
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void *>(offsetof(gfx::BatchVertex, pos)));
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, stride,
                          reinterpret_cast<void *>(offsetof(gfx::BatchVertex, texCoord)));
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, stride,
                          reinterpret_cast<void *>(offsetof(gfx::BatchVertex, color)));
    // NOLINTEND(performance-no-int-to-ptr)
    for (GLuint attribute : {0u, 1u, 2u})
        glEnableVertexAttribArray(attribute);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, _ebo);

    //! The quad's attributes step once per instance; the shader derives its corners.
    glGenVertexArrays(1, &_quadVao);
    glGenBuffers(1, &_quadVbo);
    glBindVertexArray(_quadVao);
    glBindBuffer(GL_ARRAY_BUFFER, _quadVbo);
    // NOLINTBEGIN(performance-no-int-to-ptr)
    constexpr auto quadStride = static_cast<GLsizei>(sizeof(gfx::Quad));
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, quadStride,
                          reinterpret_cast<void *>(offsetof(gfx::Quad, position)));
    glVertexAttribPointer(1, 2, GL_HALF_FLOAT, GL_FALSE, quadStride,
                          reinterpret_cast<void *>(offsetof(gfx::Quad, size)));
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, quadStride,
                          reinterpret_cast<void *>(offsetof(gfx::Quad, color)));
    //! Integer: quad.glsl decodes it, so texel edges of power-of-two textures stay exact.
    glVertexAttribIPointer(3, 4, GL_UNSIGNED_SHORT, quadStride, reinterpret_cast<void *>(offsetof(gfx::Quad, uv)));
    // NOLINTEND(performance-no-int-to-ptr)
    for (GLuint attribute : {0u, 1u, 2u, 3u})
    {
        glEnableVertexAttribArray(attribute);
        glVertexAttribDivisor(attribute, 1);
    }
}

void GlBatchManager::createProgram(Program &program, const char *vertex, const char *fragment)
{
    program.id = GlShaderManager::createProgram(vertex, fragment);
    program.transformLoc = glGetUniformLocation(program.id, "uTransform");
    program.coverageLoc = glGetUniformLocation(program.id, "coverageOnly");
    glUseProgram(program.id);
    glUniform1i(glGetUniformLocation(program.id, "textureSampler"), 0);
}

void GlBatchManager::useProgram(const Program &program)
{
    glUseProgram(program.id);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glEnable(GL_BLEND);
}

void GlBatchManager::bindTexture(Program &program, TextureHandle texture)
{
    const GlTextureData *data = _textures->bind(texture, 0);
    if (!data)
        data = _textures->bind(_fallback, 0);
    const GLint coverage = data && data->coverageOnly ? 1 : 0;
    if (program.coverage != coverage)
    {
        glUniform1i(program.coverageLoc, coverage);
        program.coverage = coverage;
    }
}

void GlBatchManager::drawQuads(std::span<const gfx::Quad> quads, TextureHandle texture, const glm::mat4 &transform)
{
    flush();
    useProgram(_quad);
    glBindVertexArray(_quadVao);
    glBindBuffer(GL_ARRAY_BUFFER, _quadVbo);
    orphanUpload(GL_ARRAY_BUFFER, _quadBytes, std::as_bytes(quads));
    glUniformMatrix4fv(_quad.transformLoc, 1, GL_FALSE, glm::value_ptr(transform));
    bindTexture(_quad, texture);
    glDrawArraysInstanced(GL_TRIANGLES, 0, 6, static_cast<GLsizei>(quads.size()));
}

bool GlBatchManager::draw(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices,
                          TextureHandle texture, const glm::mat4 &transform)
{
    const auto count = static_cast<u32>(indices.size());
    if (vertices.size_bytes() + indices.size_bytes() >= kDirectBytes)
    {
        flush();
        const Run run{transform, texture, 0, count};
        submit(vertices, indices, std::span(&run, 1));
        return true;
    }

    const auto base = static_cast<u32>(_vertices.size());
    const auto first = static_cast<u32>(_indices.size());
    _vertices.insert(_vertices.end(), vertices.begin(), vertices.end());
    _indices.resize(first + count);
    std::ranges::transform(indices, _indices.begin() + first,
                           [base](u32 index)
                           {
                               return base + index;
                           });

    if (!_runs.empty() && _runs.back().texture == texture && _runs.back().transform == transform)
        _runs.back().indexCount += count;
    else
        _runs.push_back({transform, texture, first, count});
    return false;
}

bool GlBatchManager::flush()
{
    if (_runs.empty())
        return false;
    submit(_vertices, _indices, _runs);
    _vertices.clear();
    _indices.clear();
    _runs.clear();
    return true;
}

void GlBatchManager::submit(std::span<const gfx::BatchVertex> vertices, std::span<const u32> indices,
                            std::span<const Run> runs)
{
    useProgram(_batch);
    glBindVertexArray(_vao);
    glBindBuffer(GL_ARRAY_BUFFER, _vbo);
    orphanUpload(GL_ARRAY_BUFFER, _vboBytes, std::as_bytes(vertices));
    orphanUpload(GL_ELEMENT_ARRAY_BUFFER, _eboBytes, std::as_bytes(indices));

    const glm::mat4 *uploaded = nullptr;
    for (const Run &run : runs)
    {
        if (!uploaded || *uploaded != run.transform)
        {
            glUniformMatrix4fv(_batch.transformLoc, 1, GL_FALSE, glm::value_ptr(run.transform));
            uploaded = &run.transform;
        }
        bindTexture(_batch, run.texture);
        // NOLINTBEGIN(performance-no-int-to-ptr)
        glDrawElements(GL_TRIANGLES, static_cast<GLsizei>(run.indexCount), GL_UNSIGNED_INT,
                       reinterpret_cast<void *>(usize{run.firstIndex} * sizeof(u32)));
        // NOLINTEND(performance-no-int-to-ptr)
    }
}

void GlBatchManager::cleanup() noexcept
{
    for (const Program *program : {&_batch, &_quad})
        if (program->id)
            glDeleteProgram(program->id);
    for (GLuint *array : {&_vao, &_quadVao})
        if (*array)
            glDeleteVertexArrays(1, array);
    for (GLuint *buffer : {&_vbo, &_ebo, &_quadVbo})
        if (*buffer)
            glDeleteBuffers(1, buffer);
    _batch = _quad = {};
    _vao = _vbo = _ebo = _quadVao = _quadVbo = 0;
    _vboBytes = _eboBytes = _quadBytes = 0;
    _textures = nullptr;
    _vertices.clear();
    _indices.clear();
    _runs.clear();
}

} // namespace gl
} // namespace aura3d
