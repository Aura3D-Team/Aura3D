#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "TestUtils.h"

#ifdef AURA_HAS_VULKAN
#include "aura/Renderer/Vulkan/VkAura/EmbeddedSpirv.h"
#include "aura/Renderer/Vulkan/VkAura/VkShader/ShaderSpirvExtractor.h"
#endif

#ifdef AURA_HAS_WEBGPU
#include "aura/Renderer/WebGPU/WgpuAura/EmbeddedWgsl.h"
#endif

using namespace aura3d;

// Covers only the parts of each backend's shader-loading path that don't
// need a live device, so this suite runs on any CI runner with no GPU:
// Vulkan's SPIR-V byte-file reading plus the embedded SPIR-V modules, and the
// embedded WGSL. Actual shader-module compilation needs a real device and is
// exercised by benchmark_runtime.

namespace
{

std::filesystem::path scratchPath(const std::string &name)
{
    return std::filesystem::temp_directory_path() / ("aura_test_shader_loader_" + name);
}

void writeFile(const std::filesystem::path &path, const std::string &content)
{
    std::ofstream file(path, std::ios::binary);
    file << content;
}

void writeFile(const std::filesystem::path &path, const std::vector<char> &bytes)
{
    std::ofstream file(path, std::ios::binary);
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
}

#ifdef AURA_HAS_VULKAN
void test_vk_spirv_extractor()
{
    const std::vector<char> fakeSpirv = {'\x03', '\x02', '\x23', '\x07', 'x', 'y', 'z', 'w'};

    const auto vertPath = scratchPath("shader_vert.spv");
    const auto fragPath = scratchPath("shader_frag.spv");
    writeFile(vertPath, fakeSpirv);
    writeFile(fragPath, fakeSpirv);

    vk::ShaderSpirvExtractor extractor;

    extractor.readVertFile(vertPath.string());
    AURA_CHECK(extractor.getVertByteCode() == fakeSpirv,
               "ShaderSpirvExtractor::readVertFile: byte content round-trips exactly");

    extractor.readFragFile(fragPath.string());
    AURA_CHECK(extractor.getFragByteCode() == fakeSpirv,
               "ShaderSpirvExtractor::readFragFile: byte content round-trips exactly");

    std::filesystem::remove(vertPath);
    std::filesystem::remove(fragPath);

    // Wrong extension is rejected before the file is even opened.
    AURA_CHECK_THROWS(extractor.readVertFile(scratchPath("shader.txt").string()), std::invalid_argument,
                      "ShaderSpirvExtractor::readVertFile: rejects a non-'vert.spv' filename");
    AURA_CHECK_THROWS(extractor.readFragFile(scratchPath("shader.txt").string()), std::invalid_argument,
                      "ShaderSpirvExtractor::readFragFile: rejects a non-'frag.spv' filename");

    // Right extension, but the file doesn't exist.
    AURA_CHECK_THROWS(extractor.readVertFile(scratchPath("missing_vert.spv").string()), std::runtime_error,
                      "ShaderSpirvExtractor::readVertFile: throws runtime_error for a missing file");
    AURA_CHECK_THROWS(extractor.readFragFile(scratchPath("missing_frag.spv").string()), std::runtime_error,
                      "ShaderSpirvExtractor::readFragFile: throws runtime_error for a missing file");
}

void test_embedded_spirv_well_formed()
{
    // EmbeddedSpirv.h is generated at build time (cmake/EmbedShaders.cmake), so
    // it cannot go stale; this guards the generator itself. Every embedded
    // module must be structurally valid SPIR-V: correct magic number, and a
    // length that's a whole number of 32-bit words.
    constexpr std::uint32_t kSpirvMagic = 0x07230203u;

    auto checkModule = [](const unsigned char *data, unsigned int len, const std::string &name)
    {
        AURA_CHECK(len >= 20, name + ": embedded module is at least as long as a SPIR-V header");
        AURA_CHECK(len % 4 == 0, name + ": embedded module length is a whole number of 32-bit words");

        std::uint32_t magic = 0;
        if (len >= 4)
        {
            magic = static_cast<std::uint32_t>(data[0]) | (static_cast<std::uint32_t>(data[1]) << 8) |
                    (static_cast<std::uint32_t>(data[2]) << 16) | (static_cast<std::uint32_t>(data[3]) << 24);
        }
        AURA_CHECK(magic == kSpirvMagic, name + ": starts with the SPIR-V magic number");
    };

    checkModule(vk::vk_batch_vert, vk::vk_batch_vert_len, "EmbeddedSpirv.h: vk_batch_vert");
    checkModule(vk::vk_batch_frag, vk::vk_batch_frag_len, "EmbeddedSpirv.h: vk_batch_frag");
    checkModule(vk::vk_shader3d_vert, vk::vk_shader3d_vert_len, "EmbeddedSpirv.h: vk_shader3d_vert");
    checkModule(vk::vk_shader3d_frag, vk::vk_shader3d_frag_len, "EmbeddedSpirv.h: vk_shader3d_frag");
}
#endif // AURA_HAS_VULKAN

#ifdef AURA_HAS_WEBGPU
void test_embedded_wgsl_has_entry_points()
{
    // Guards the generator: a source cut short or left out would only fail once a device compiles it.
    const auto has = [](std::string_view source, std::string_view what)
    {
        return source.find(what) != std::string_view::npos && source.ends_with("}\n");
    };
    AURA_CHECK(has(webgpu::wgpu_shader3d_wgsl, "fn vs_main") && has(webgpu::wgpu_shader3d_wgsl, "fn fs_main"),
               "EmbeddedWgsl.h: wgpu_shader3d has both stages");
    AURA_CHECK(has(webgpu::wgpu_batch_wgsl, "fn vs_main") && has(webgpu::wgpu_batch_wgsl, "fn fs_main"),
               "EmbeddedWgsl.h: wgpu_batch has both stages");
    AURA_CHECK(has(webgpu::wgpu_mipmap_wgsl, "fn vs_main") && has(webgpu::wgpu_mipmap_wgsl, "fn fs_main"),
               "EmbeddedWgsl.h: wgpu_mipmap has both stages");
    AURA_CHECK(!has(webgpu::wgpu_pbr_wgsl, "@fragment"), "EmbeddedWgsl.h: wgpu_pbr is a library, with no stage");
}
#endif // AURA_HAS_WEBGPU

} // namespace

int main()
{
#ifdef AURA_HAS_WEBGPU
    test_embedded_wgsl_has_entry_points();
#else
    std::cout << "[SKIP] WebGPU backend not enabled; skipping the embedded WGSL\n";
#endif

#ifdef AURA_HAS_VULKAN
    test_vk_spirv_extractor();
    test_embedded_spirv_well_formed();
#else
    std::cout << "[SKIP] Vulkan backend not enabled; skipping VkShader tests\n";
#endif

    AURA_TEST_MAIN_RETURN();
}
