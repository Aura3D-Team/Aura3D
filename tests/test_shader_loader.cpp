#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "TestUtils.h"
#include "aura/Renderer/Shader.h"

#ifdef AURA_HAS_VULKAN
#include "aura/Renderer/Vulkan/VkAura/VulkanShaders.h"
#endif
#ifdef AURA_HAS_WEBGPU
#include "aura/Renderer/WebGPU/WgpuAura/WebGpuShaders.h"
#endif

using namespace aura3d;

// What cmake/Shaders.cmake embeds and what ShaderFile reads, neither of which needs a device. Whether a driver takes
// them is for benchmark_runtime.

namespace
{

void writeFile(const std::filesystem::path &path, std::string_view bytes)
{
    std::ofstream(path, std::ios::binary) << bytes;
}

void testShaderFile()
{
    const std::filesystem::path path = std::filesystem::temp_directory_path() / "aura_test_shader_loader";
    const auto beside = [&](const char *extension)
    {
        return std::filesystem::path(path.string() + extension);
    };
    const auto clean = [&]
    {
        std::filesystem::remove(beside(".wgsl"));
        std::filesystem::remove(beside(".spv"));
    };
    clean();
    AURA_CHECK(!ShaderFile::load(path), "ShaderFile: nothing to read is an error, not an empty shader");

    constexpr std::string_view kSource = "@compute @workgroup_size(1) fn main() {}\n";
    writeFile(beside(".wgsl"), kSource);
    const auto source = ShaderFile::load(path);
    AURA_CHECK(source && source->shader().wgsl == kSource && source->shader().spirv.empty(),
               "ShaderFile: the source alone is enough for WebGPU");

    const std::vector<u32> module{0x07230203u, 0x00010600u, 0u, 1u, 0u};
    const std::string_view bytes{reinterpret_cast<const char *>(module.data()), module.size() * sizeof(u32)};
    writeFile(beside(".spv"), bytes);
    const auto both = ShaderFile::load(path);
    AURA_CHECK(both && both->shader().wgsl == kSource && std::ranges::equal(both->shader().spirv, module),
               "ShaderFile: the module beside the source is read word for word");

    writeFile(beside(".spv"), bytes.substr(0, bytes.size() - 1));
    AURA_CHECK(!ShaderFile::load(path), "ShaderFile: half a word of SPIR-V is rejected");
    writeFile(beside(".spv"), "not a shader module!");
    AURA_CHECK(!ShaderFile::load(path), "ShaderFile: a file without SPIR-V's magic number is rejected");
    clean();
}

[[maybe_unused]] void checkStages(const Shader &shader, const std::string &name)
{
    AURA_CHECK(shader.wgsl.find("fn vs_main") != std::string_view::npos &&
                   shader.wgsl.find("fn fs_main") != std::string_view::npos,
               name + ": the composed source has both stages");
    AURA_CHECK(shader.wgsl.find("\n// #include \"") == std::string_view::npos,
               name + ": no include is left unexpanded");
}

} // namespace

int main()
{
    testShaderFile();
#ifdef AURA_HAS_VULKAN
    AURA_CHECK(isSpirv(vk::scene_vulkan.spirv), "VulkanShaders.h: scene_vulkan is SPIR-V");
    AURA_CHECK(isSpirv(vk::batch_vulkan.spirv), "VulkanShaders.h: batch_vulkan is SPIR-V");
#endif
#ifdef AURA_HAS_WEBGPU
    checkStages(webgpu::scene_webgpu, "WebGpuShaders.h: scene_webgpu");
    checkStages(webgpu::batch_webgpu, "WebGpuShaders.h: batch_webgpu");
    checkStages(webgpu::mipmap, "WebGpuShaders.h: mipmap");
#endif
    AURA_TEST_MAIN_RETURN();
}
