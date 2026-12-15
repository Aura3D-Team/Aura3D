// What the fuzz targets share: the libFuzzer entry point they define, and a file to hand path-only loaders.
//
// Each target defines LLVMFuzzerTestOneInput(). Built with Clang and -fsanitize=fuzzer, libFuzzer drives it; built
// otherwise, StandaloneDriver.cpp does, replaying seed files and mutations of them, so the GCC sanitizer build can run
// the same targets under CTest. https://llvm.org/docs/LibFuzzer.html#fuzz-target
#ifndef AURA_TEST_FUZZ_TARGET_H
#define AURA_TEST_FUZZ_TARGET_H

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>

#include <unistd.h>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data, std::size_t size);

namespace aura3d::fuzz
{

/// @p data written to a file of this process with extension @p extension, for loaders that only take a path. The file
/// is rewritten on every call and removed at exit, so a crash leaves the input that caused it behind.
inline std::string asFile(const std::uint8_t *data, std::size_t size, const char *extension)
{
    static const std::filesystem::path path =
        std::filesystem::temp_directory_path() / ("aura3d-fuzz-" + std::to_string(::getpid()) + extension);
    static const struct Remove
    {
        ~Remove()
        {
            std::error_code ignored;
            std::filesystem::remove(path, ignored);
        }
    } remove;
    std::ofstream(path, std::ios::binary | std::ios::trunc)
        .write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size));
    return path.string();
}

} // namespace aura3d::fuzz

#endif // AURA_TEST_FUZZ_TARGET_H
