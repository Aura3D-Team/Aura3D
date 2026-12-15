# Fuzz targets for every loader that reads a file a player can supply. See FuzzTarget.h.
#   Clang:  libFuzzer binaries; run one with  ./fuzz_gltf -max_total_time=600 <corpus dir>
#   Others: a built-in driver replays the seeds and mutations of them; CTest runs it briefly.
# https://llvm.org/docs/LibFuzzer.html

set(_aura_seeds ${PROJECT_SOURCE_DIR}/tests/assets)
set(_aura_fuzz_targets
    "fuzz_gltf|${CMAKE_CURRENT_SOURCE_DIR}/corpus/gltf"
    "fuzz_image|${_aura_seeds}/valid_texture.png|${_aura_seeds}/corrupt_texture.png|${CMAKE_CURRENT_SOURCE_DIR}/corpus/image"
    "fuzz_obj|${_aura_seeds}/valid_mesh.obj|${_aura_seeds}/corrupt_mesh.obj"
    "fuzz_audio|${_aura_seeds}/valid_audio.wav|${_aura_seeds}/valid_audio.ogg|${_aura_seeds}/mono8.wav|${_aura_seeds}/float32.wav|${_aura_seeds}/corrupt_audio.wav")

set(_aura_libfuzzer OFF)
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    set(_aura_libfuzzer ON)
endif()

foreach(_entry IN LISTS _aura_fuzz_targets)
    string(REPLACE "|" ";" _parts "${_entry}")
    list(POP_FRONT _parts _name)
    #! One seed directory per target in the build tree: libFuzzer fuzzes only from directories, and adds what it finds
    #! there, which must not land in the source tree.
    set(_corpus ${CMAKE_CURRENT_BINARY_DIR}/corpus/${_name})
    file(MAKE_DIRECTORY ${_corpus})
    foreach(_seed IN LISTS _parts)
        if(IS_DIRECTORY ${_seed})
            file(GLOB _files LIST_DIRECTORIES false ${_seed}/*)
            file(COPY ${_files} DESTINATION ${_corpus})
        else()
            file(COPY ${_seed} DESTINATION ${_corpus})
        endif()
    endforeach()
    if(_aura_libfuzzer)
        add_executable(${_name} ${_name}.cpp)
        target_compile_options(${_name} PRIVATE -fsanitize=fuzzer)
        target_link_options(${_name} PRIVATE -fsanitize=fuzzer)
        add_test(NAME ${_name} COMMAND ${_name} -runs=20000 ${_corpus})
    else()
        add_executable(${_name} ${_name}.cpp StandaloneDriver.cpp)
        add_test(NAME ${_name} COMMAND ${_name} --iterations 2000 ${_corpus})
    endif()
    target_link_libraries(${_name} PRIVATE Aura3D::Aura3D)
    set_tests_properties(${_name} PROPERTIES TIMEOUT 600 LABELS fuzz)
endforeach()
