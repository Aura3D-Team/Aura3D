// Runs a fuzz target without libFuzzer: every seed file given, then mutations of each, deterministically.
//
//   fuzz_image [--iterations N] <file or directory>...
//
// It finds what a sanitizer reports on the inputs it tries; it does not search the way libFuzzer's coverage-guided
// mutator does, so it is the CTest smoke run and libFuzzer (Clang, AURA_BUILD_FUZZERS) is the real search.
// The mutations follow libFuzzer's simplest ones: https://llvm.org/docs/LibFuzzer.html#mutators
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "FuzzTarget.h"

namespace
{

//! xorshift64: the same mutations on every run, so a failure reproduces.
struct Random
{
    std::uint64_t state;
    std::uint64_t next()
    {
        state ^= state << 13U;
        state ^= state >> 7U;
        state ^= state << 17U;
        return state;
    }
    std::size_t below(std::size_t bound)
    {
        return bound == 0 ? 0 : static_cast<std::size_t>(next() % bound);
    }
};

void mutate(std::vector<std::uint8_t> &bytes, Random &random)
{
    switch (random.below(5))
    {
    case 0: // flip a bit
        if (!bytes.empty())
            bytes[random.below(bytes.size())] ^= static_cast<std::uint8_t>(1U << random.below(8));
        break;
    case 1: // an interesting byte: 0, 0xFF, 0x7F, 0x80
        if (!bytes.empty())
        {
            static constexpr std::uint8_t kInteresting[] = {0x00, 0xFF, 0x7F, 0x80};
            bytes[random.below(bytes.size())] = kInteresting[random.below(4)];
        }
        break;
    case 2: // insert a random byte
        bytes.insert(bytes.begin() + static_cast<std::ptrdiff_t>(random.below(bytes.size() + 1)),
                     static_cast<std::uint8_t>(random.next()));
        break;
    case 3: // erase a byte
        if (!bytes.empty())
            bytes.erase(bytes.begin() + static_cast<std::ptrdiff_t>(random.below(bytes.size())));
        break;
    default: // truncate
        bytes.resize(random.below(bytes.size() + 1));
        break;
    }
}

std::vector<std::uint8_t> read(const std::filesystem::path &path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

} // namespace

int main(int argc, char **argv)
{
    std::size_t iterations = 1000;
    std::vector<std::filesystem::path> seeds;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view argument = argv[i];
        if (argument == "--iterations" && i + 1 < argc)
            iterations = std::strtoull(argv[++i], nullptr, 10);
        else if (std::filesystem::is_directory(argument))
            for (const auto &entry : std::filesystem::directory_iterator(argument))
            {
                if (entry.is_regular_file())
                    seeds.push_back(entry.path());
            }
        else
            seeds.emplace_back(argument);
    }
    if (seeds.empty())
    {
        std::fprintf(stderr, "usage: %s [--iterations N] <seed file or directory>...\n", argv[0]);
        return 2;
    }

    Random random{0x9E3779B97F4A7C15ULL};
    std::size_t runs = 0;
    for (const std::filesystem::path &seed : seeds)
    {
        const std::vector<std::uint8_t> original = read(seed);
        LLVMFuzzerTestOneInput(original.data(), original.size());
        ++runs;
        std::vector<std::uint8_t> bytes = original;
        for (std::size_t i = 0; i < iterations; ++i)
        {
            //! Mostly a few mutations stacked on the last input; now and then back to the seed.
            if (random.below(16) == 0)
                bytes = original;
            for (std::size_t m = 1 + random.below(4); m > 0; --m)
                mutate(bytes, random);
            LLVMFuzzerTestOneInput(bytes.data(), bytes.size());
            ++runs;
        }
    }
    std::printf("%zu inputs from %zu seeds, no failure\n", runs, seeds.size());
    return 0;
}
