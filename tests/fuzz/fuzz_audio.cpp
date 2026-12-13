// Audio decoding (AudioClipLoader): WAV headers and chunks, and Ogg Vorbis through stb_vorbis. The loader picks the
// decoder by the first bytes ("RIFF" or "OggS"), so the seeds of both formats reach both.
#include <cstddef>
#include <cstdint>

#include "aura/Core/AudioClipLoader/AudioClipLoader.h"

#include "FuzzTarget.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size)
{
    (void)aura3d::AudioClipLoader::loadPCM(aura3d::fuzz::asFile(data, size, ".audio"));
    return 0;
}
