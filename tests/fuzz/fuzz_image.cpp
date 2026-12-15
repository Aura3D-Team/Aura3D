// Image decoding (stb_image through ImageLoader): PNG, JPEG, BMP and whatever else the header claims.
#include <cstddef>
#include <cstdint>

#include "aura/Core/ImageLoader/ImageLoader.h"

#include "FuzzTarget.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    (void)aura3d::ImageLoader::loadRGBA(aura3d::fuzz::asFile(data, size, ".png"));
    return 0;
}
