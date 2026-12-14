// glTF and .glb parsing: JSON, accessors, buffers and data URIs, from bytes.
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>

#include "aura/Core/Gltf/Gltf.h"

#include "FuzzTarget.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    //! An empty directory, so a URI naming an external file finds nothing to read.
    static const std::filesystem::path base = std::filesystem::temp_directory_path() / "aura3d-fuzz-gltf-empty";
    static const bool made = std::filesystem::create_directories(base) || true;
    (void)made;
    (void)aura3d::gltf::parse(std::as_bytes(std::span{data, size}), base);
    return 0;
}
