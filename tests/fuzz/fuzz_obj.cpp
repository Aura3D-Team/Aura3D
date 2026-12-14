// Wavefront OBJ parsing (MeshLoader): numbers, faces and indices out of range.
#include <cstddef>
#include <cstdint>

#include "aura/Core/MeshLoader/MeshLoader.h"

#include "FuzzTarget.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    (void)aura3d::MeshLoader::loadOBJ(aura3d::fuzz::asFile(data, size, ".obj"));
    return 0;
}
