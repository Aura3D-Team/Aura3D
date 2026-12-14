#include "aura/Renderer/Shader.h"

#include <cstring>

#include "aura/Core/Files.h"

namespace aura3d
{

bool isSpirv(std::span<const u32> code) noexcept
{
    constexpr u32 kMagic = 0x07230203u;
    constexpr usize kHeaderWords = 5;
    return code.size() >= kHeaderWords && code.front() == kMagic;
}

std::optional<ShaderFile> ShaderFile::load(const std::filesystem::path &path)
{
    const auto beside = [&](const char *extension)
    {
        std::filesystem::path file = path;
        file += extension;
        return readFileBytes(file);
    };
    ShaderFile loaded;
    if (const auto wgsl = beside(".wgsl"))
        loaded._wgsl.assign(reinterpret_cast<const char *>(wgsl->data()), wgsl->size());
    if (const auto spirv = beside(".spv"))
    {
        loaded._spirv.resize(spirv->size() / sizeof(u32));
        std::memcpy(loaded._spirv.data(), spirv->data(), loaded._spirv.size() * sizeof(u32));
        if (spirv->size() % sizeof(u32) != 0 || !isSpirv(loaded._spirv))
        {
            INK_ERROR << "ShaderFile: " << path.string() << ".spv is not SPIR-V";
            return std::nullopt;
        }
    }
    if (loaded._wgsl.empty() && loaded._spirv.empty())
    {
        INK_ERROR << "ShaderFile: cannot read " << path.string() << ".wgsl or .spv";
        return std::nullopt;
    }
    return loaded;
}

} // namespace aura3d
