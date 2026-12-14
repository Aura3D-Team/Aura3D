# C++ checks

LLVM 22: `clang-format-22` and `clang-tidy-22`. Configure with
`-DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DCMAKE_CXX_SCAN_FOR_MODULES=OFF` and build once
so generated headers exist. Module scanning adds GCC flags that clang-tidy
cannot parse. The Linux Debug preset already sets both options.

Inside `vulkan-dev`, from this repository:

```sh
export CLANG_FORMAT=clang-format-22
export CLANG_TIDY=clang-tidy-22

# Apply formatting, then verify
python3 ci/check-cpp.py format --fix
python3 ci/check-cpp.py format

# Run lint
python3 ci/check-cpp.py lint --build build/linux/debug --jobs 6
```

| Option | Scope |
|---|---|
| Default | Changes against `HEAD`, including unstaged and untracked C++ files |
| `--base REV` | Changed lines against a PR base or previous push |
| `--all` | Audit all owned C++ files, including existing style/lint debt |
| Explicit file paths | Check entire named files |

CI checks formatting before the Linux Debug build and lint after it. Diagnostics
fail the job. Header changes analyze all owned translation units in the Linux
compilation database; diagnostics remain limited to changed lines. Platform
sources outside that database are reported separately. Vendor, generated and
build directories are excluded. No repository-wide reformat is required.

The container jobs build pinned Ink 0.6.0 sources for their target ABI with
[setup-ink](../.github/actions/setup-ink/action.yml); the image's older Ink is
insufficient. Put the action's installation prefix first in `CMAKE_PREFIX_PATH`.
[setup-wma](../.github/actions/setup-wma/action.yml) then builds libwma at the
workflow's `WMA_REF` into the same prefix; the jobs that build libwma from source
check out that commit too. Bump `WMA_REF` whenever `cmake/Dependencies.cmake`
asks for a newer wma.

The [format configuration](../.clang-format) uses the requested LLVM/Allman style,
four-space indentation and 120 columns. The [lint configuration](../.clang-tidy)
enables Clang analysis, bug-prone and performance checks; it preserves existing
public enum layouts and omits heuristic parameter-order and unsafe-C-function
checks. No lint fixes are applied automatically.

## Sanitizers

Two presets build the library, the apps and the tests with a sanitizer, at
`RelWithDebInfo` and without LTO:

```sh
cmake --preset linux-tsan && cmake --build build/linux/tsan   # data races
cmake --preset linux-asan && cmake --build build/linux/asan   # memory errors and undefined behaviour
ctest --test-dir build/linux/tsan --output-on-failure
```

`AURA_SANITIZE` is PUBLIC, so every program that links Aura3D gets the runtime
and its own code is instrumented too. libink and libwma are prebuilt without
it: ThreadSanitizer still sees their mutexes, which it intercepts, but not a
race inside them.

ThreadSanitizer needs a memory layout that kernels with 32 bits of mmap ASLR
entropy (Ubuntu 24.04 and later) do not give it. It then tries to restart the
program without ASLR, which a container's default seccomp profile forbids, and
stops with "encountered an incompatible memory layout but was unable to disable
ASLR". On the host, either lower the entropy
until the next reboot, or run one program without ASLR:

```sh
sudo sysctl vm.mmap_rnd_bits=28
setarch "$(uname -m)" -R ./build/linux/tsan/tests/test_gpu_renderer
```

The GPU drivers and wgpu-native are not instrumented either: a report whose
stack is entirely inside `libnvidia-*`, Mesa or `libwgpu_native` is in the
driver, not Aura3D.
[ThreadSanitizer](https://clang.llvm.org/docs/ThreadSanitizer.html),
[AddressSanitizer](https://clang.llvm.org/docs/AddressSanitizer.html),
[GCC instrumentation options](https://gcc.gnu.org/onlinedocs/gcc/Instrumentation-Options.html).

## Fuzzing

Every loader that reads a file a player can supply has a fuzz target in
`tests/fuzz`: glTF and .glb, images, OBJ, and WAV and Ogg Vorbis audio. The
`linux-asan` preset builds them (`AURA_BUILD_FUZZERS`) and CTest runs each over
its seeds plus 2000 mutations, under AddressSanitizer and UBSan:

```sh
ctest --test-dir build/linux/asan -L fuzz --output-on-failure
./build/linux/asan/tests/fuzz/fuzz_image --iterations 50000 build/linux/asan/tests/fuzz/corpus/fuzz_image
```

That driver replays and mutates; it does not search. For a real search, build
with Clang, where the same targets are
[libFuzzer](https://llvm.org/docs/LibFuzzer.html) binaries:

```sh
CXX=clang++-23 CC=clang-23 cmake --preset linux-asan -B build/linux/fuzz && cmake --build build/linux/fuzz
./build/linux/fuzz/tests/fuzz/fuzz_gltf -max_total_time=600 build/linux/fuzz/tests/fuzz/corpus/fuzz_gltf
```

libink and libwma are prebuilt with GCC; if their archives hold GCC LTO
objects, Clang cannot link them, and they need a Clang build of their own
first. An input that fails one of the loaders that read a path is left in the
temporary directory as
`aura3d-fuzz-<pid>.<ext>`: add it to `tests/fuzz/corpus/<loader>/` with the fix,
as `corpus/image/idat-zero-length.png` was.

