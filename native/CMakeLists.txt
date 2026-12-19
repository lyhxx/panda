cmake_minimum_required(VERSION 3.24)

project(PandaNative LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(PANDA_NATIVE_BUILD_TESTS "Build native host tests" ON)

get_filename_component(_panda_repo_root "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
if(EXISTS "${_panda_repo_root}/.tools/libtorch/share/cmake/Torch/TorchConfig.cmake")
    list(APPEND CMAKE_PREFIX_PATH "${_panda_repo_root}/.tools/libtorch")
endif()
find_package(Torch REQUIRED)
set(PANDA_ORT_ROOT "${_panda_repo_root}/.tools/ref/ort/extracted/onnxruntime-win-x64-1.22.0" CACHE PATH "ONNX Runtime C++ SDK (Windows x64)")
if(NOT EXISTS "${PANDA_ORT_ROOT}/include/onnxruntime_cxx_api.h" OR NOT EXISTS "${PANDA_ORT_ROOT}/lib/onnxruntime.lib")
    message(FATAL_ERROR "ONNX Runtime C++ SDK not found under ${PANDA_ORT_ROOT}. Extract the Windows x64 SDK (1.22.0) there or pass -DPANDA_ORT_ROOT=<dir>.")
endif()
if(EXISTS "${_panda_repo_root}/.tools/libtorch/lib")
    set(PANDA_NATIVE_TORCH_LIB_DIR "${_panda_repo_root}/.tools/libtorch/lib")
elseif(DEFINED TORCH_INSTALL_PREFIX)
    set(PANDA_NATIVE_TORCH_LIB_DIR "${TORCH_INSTALL_PREFIX}/lib")
endif()

add_library(panda_native_infer STATIC
    src/inference/safetensors.cpp
    src/inference/wav_io.cpp
    src/inference/meanvc2_runner.cpp
)
target_include_directories(panda_native_infer
    PUBLIC include
    PRIVATE third_party "${_panda_repo_root}/third_party/nlohmann"
)
target_compile_features(panda_native_infer PUBLIC cxx_std_20)
target_link_libraries(panda_native_infer PUBLIC "${TORCH_LIBRARIES}")
if(MSVC)
    target_compile_options(panda_native_infer PRIVATE /W3 /permissive- /utf-8)
    target_compile_definitions(panda_native_infer PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

# Everything except the CLI entry point and the realtime host translation unit.
# The tail regression test includes realtime_host.cpp directly so it can drive
# the otherwise file-private RealtimeSession with a simulated audio clock.
add_library(panda_host_support STATIC
    src/audio/audio_engine.cpp
    src/core/dsp.cpp
    src/core/jitter_buffer.cpp
    src/core/denoise.cpp
    ${_panda_repo_root}/core/src/version.cpp
)
target_include_directories(panda_host_support PUBLIC include third_party "${_panda_repo_root}/core/include" "${_panda_repo_root}/third_party/nlohmann" "${PANDA_ORT_ROOT}/include")
target_link_libraries(panda_host_support PUBLIC panda_native_infer "${TORCH_LIBRARIES}" "${PANDA_ORT_ROOT}/lib/onnxruntime.lib")
if(WIN32)
    target_link_libraries(panda_host_support PUBLIC ole32 winmm shell32)
endif()
if(MSVC)
    target_compile_options(panda_host_support PUBLIC /W3 /permissive- /utf-8)
    target_compile_definitions(panda_host_support PUBLIC _CRT_SECURE_NO_WARNINGS NOMINMAX)
endif()

add_executable(panda_host
    src/main.cpp
    src/host/realtime_host.cpp
)
target_link_libraries(panda_host PRIVATE panda_host_support)
add_custom_command(TARGET panda_host POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${PANDA_ORT_ROOT}/lib/onnxruntime.dll"
        "$<TARGET_FILE_DIR:panda_host>/onnxruntime.dll"
)

if(PANDA_NATIVE_BUILD_TESTS)
    enable_testing()
    add_executable(panda_native_core_tests tests/core_tests.cpp)
    target_link_libraries(panda_native_core_tests PRIVATE panda_native_infer "${TORCH_LIBRARIES}")
    target_include_directories(panda_native_core_tests PRIVATE include third_party "${_panda_repo_root}/third_party/nlohmann")
    add_test(NAME panda_native_core_tests COMMAND panda_native_core_tests)
    if(WIN32 AND PANDA_NATIVE_TORCH_LIB_DIR)
        set_tests_properties(panda_native_core_tests PROPERTIES
            ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PANDA_NATIVE_TORCH_LIB_DIR}"
        )
    endif()

    add_executable(panda_native_dsp_tests
        tests/dsp_tests.cpp
        src/core/dsp.cpp
        src/core/jitter_buffer.cpp
    )
    target_include_directories(panda_native_dsp_tests PRIVATE include)
    if(MSVC)
        target_compile_options(panda_native_dsp_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME panda_native_dsp_tests COMMAND panda_native_dsp_tests)

    add_executable(panda_native_denoise_tests
        tests/denoise_tests.cpp
        src/core/denoise.cpp
    )
    target_include_directories(panda_native_denoise_tests PRIVATE include third_party "${PANDA_ORT_ROOT}/include")
    target_link_libraries(panda_native_denoise_tests PRIVATE "${PANDA_ORT_ROOT}/lib/onnxruntime.lib")
    if(WIN32)
        target_link_libraries(panda_native_denoise_tests PRIVATE ole32 winmm shell32)
    endif()
    if(MSVC)
        target_compile_options(panda_native_denoise_tests PRIVATE /W3 /permissive- /utf-8)
        target_compile_definitions(panda_native_denoise_tests PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
    endif()
    add_custom_command(TARGET panda_native_denoise_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${PANDA_ORT_ROOT}/lib/onnxruntime.dll"
            "$<TARGET_FILE_DIR:panda_native_denoise_tests>/onnxruntime.dll"
    )
    add_test(NAME panda_native_denoise_tests COMMAND panda_native_denoise_tests)
    set_tests_properties(panda_native_denoise_tests PROPERTIES
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PANDA_ORT_ROOT}/lib"
    )

    # End-to-end tail regression: real MeanVC2 runner + real RealtimeSession,
    # driven by a simulated 48 kHz audio clock (no devices are opened). The
    # test skips itself (exit 77) when the development model/voice fixtures are
    # not present on the machine.
    add_executable(panda_native_tail_tests tests/realtime_tail_tests.cpp)
    target_link_libraries(panda_native_tail_tests PRIVATE panda_host_support)
    target_compile_definitions(panda_native_tail_tests PRIVATE PANDA_TEST_REPO_ROOT="${_panda_repo_root}")
    add_custom_command(TARGET panda_native_tail_tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${PANDA_ORT_ROOT}/lib/onnxruntime.dll"
            "$<TARGET_FILE_DIR:panda_native_tail_tests>/onnxruntime.dll"
    )
    add_test(NAME panda_native_tail_tests COMMAND panda_native_tail_tests)
    set_tests_properties(panda_native_tail_tests PROPERTIES
        SKIP_RETURN_CODE 77
        TIMEOUT 300
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${PANDA_NATIVE_TORCH_LIB_DIR}"
    )
endif()
