#ifndef AURA_RENDERER_SHADER_H
#define AURA_RENDERER_SHADER_H

#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "aura/aura.h"

namespace aura3d
{

/**
 * @brief One WGSL source as the backends take it: WebGPU the text, Vulkan the SPIR-V translated from it at build time.
 *
 * `aura_add_shaders()` (cmake/Shaders.cmake) makes both out of a .wgsl file, as a constexpr Shader in a header, so
 * there is one shader to write whatever it runs on. A Shader refers to its code and never owns it: a generated one
 * lives as long as the program, ShaderFile's as long as the ShaderFile.
 *
 * The language: https://www.w3.org/TR/WGSL/
 */
struct Shader
{
    std::string_view wgsl;
    std::span<const u32> spirv;
};

/// A Shader read at run time, for hot reload and tools: `<name>.wgsl` and the `<name>.spv` beside it, as
/// aura_add_shaders() leaves them in the build tree.
class ShaderFile
{
  public:
    /// @p path without its extension. Empty, logged, when neither file can be read or the .spv is not SPIR-V.
    [[nodiscard]] static std::optional<ShaderFile> load(const std::filesystem::path &path);

    [[nodiscard]] Shader shader() const noexcept
    {
        return {_wgsl, _spirv};
    }

  private:
    std::string _wgsl;
    std::vector<u32> _spirv;
};

/// Whether @p code starts like a SPIR-V module:
/// https://registry.khronos.org/SPIR-V/specs/unified1/SPIRV.html#_magic_number
[[nodiscard]] bool isSpirv(std::span<const u32> code) noexcept;

} // namespace aura3d

#endif // AURA_RENDERER_SHADER_H
