cmake_minimum_required(VERSION 3.16)

project(KaiBench VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(KAIBENCH_BUILD_TESTS "Build host unit tests" ON)
option(KAIBENCH_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer on host builds" OFF)
option(KAIBENCH_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

if(NINTENDO_SWITCH2)
    find_path(KAIBENCH_ZSTD_INCLUDE_DIR zstd.h HINTS /opt/devkitpro/portlibs/switch/include)
    find_library(KAIBENCH_ZSTD_LIBRARY NAMES zstd libzstd HINTS /opt/devkitpro/portlibs/switch/lib)
else()
    find_path(KAIBENCH_ZSTD_INCLUDE_DIR zstd.h HINTS /opt/homebrew/opt/zstd/include)
    find_library(KAIBENCH_ZSTD_LIBRARY NAMES zstd libzstd HINTS /opt/homebrew/opt/zstd/lib)
endif()
if(NOT KAIBENCH_ZSTD_INCLUDE_DIR OR NOT KAIBENCH_ZSTD_LIBRARY)
    message(FATAL_ERROR "libzstd (zstd.h + libzstd) is required for KaiBench CPU compression workloads")
endif()

add_library(kaibench_core STATIC
    src/bench/cpu_workloads.cpp
    src/bench/gpu_workloads.cpp
    src/bench/memory_workloads.cpp
    src/bench/runner.cpp
    src/bench/stats.cpp
    src/gpu/vulkan_backend.cpp
    src/gpu/vulkan_probe.cpp
    src/platform/system_probes.cpp
    src/report/comparison.cpp
    src/report/json_v1.cpp
    src/report/report_store.cpp
    src/ui/app_state.cpp
    src/ui/canvas.cpp
    src/ui/display_coexistence.cpp
    src/ui/font.cpp
    src/ui/renderer.cpp
)

target_include_directories(kaibench_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/shaders/generated"
    "${KAIBENCH_ZSTD_INCLUDE_DIR}"
)

target_link_libraries(kaibench_core PUBLIC
    "${KAIBENCH_ZSTD_LIBRARY}"
)

target_compile_options(kaibench_core PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Werror=return-type
    $<$<BOOL:${KAIBENCH_WARNINGS_AS_ERRORS}>:-Werror>
)

if(NINTENDO_SWITCH2)
    target_compile_definitions(kaibench_core PUBLIC KAIBENCH_TARGET_NS2=1 KAIBENCH_HAS_FREETYPE=1)
    target_include_directories(kaibench_core PUBLIC
        "/opt/devkitpro/portlibs/switch2/include"
        "/opt/devkitpro/portlibs/switch/include/freetype2"
        "/opt/devkitpro/portlibs/switch/include"
    )

    find_library(KAIBENCH_FREETYPE_LIBRARY NAMES freetype HINTS /opt/devkitpro/portlibs/switch/lib REQUIRED)
    find_library(KAIBENCH_HARFBUZZ_LIBRARY NAMES harfbuzz HINTS /opt/devkitpro/portlibs/switch/lib REQUIRED)
    find_library(KAIBENCH_PNG16_LIBRARY NAMES png16 HINTS /opt/devkitpro/portlibs/switch/lib REQUIRED)
    find_library(KAIBENCH_BZ2_LIBRARY NAMES bz2 HINTS /opt/devkitpro/portlibs/switch/lib REQUIRED)
    find_library(KAIBENCH_Z_LIBRARY NAMES z HINTS /opt/devkitpro/portlibs/switch/lib REQUIRED)

    target_link_libraries(kaibench_core PUBLIC
        -Wl,--start-group
        "${KAIBENCH_FREETYPE_LIBRARY}"
        "${KAIBENCH_HARFBUZZ_LIBRARY}"
        -Wl,--end-group
        "${KAIBENCH_PNG16_LIBRARY}"
        "${KAIBENCH_BZ2_LIBRARY}"
        "${KAIBENCH_Z_LIBRARY}"
    )

    add_executable(KaiBench
        src/platform/ns2_main.cpp
        src/platform/ns2_probes.cpp
    )

    target_include_directories(KaiBench PRIVATE
        "/opt/devkitpro/portlibs/switch2/include"
    )

    target_link_libraries(KaiBench PRIVATE
        kaibench_core
        vulkan
        nx
    )

    target_compile_options(KaiBench PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Werror=return-type
        $<$<BOOL:${KAIBENCH_WARNINGS_AS_ERRORS}>:-Werror>
    )

    nx_generate_nacp(
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/KaiBench.nacp"
        NAME "KaiBench"
        AUTHOR "KaiBench Contributors"
        VERSION "${PROJECT_VERSION}"
    )

    nx_create_nro(KaiBench
        OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/KaiBench.nro"
        NACP "${CMAKE_CURRENT_BINARY_DIR}/KaiBench.nacp"
    )
else()
    find_package(Freetype QUIET)
    if(Freetype_FOUND)
        target_link_libraries(kaibench_core PUBLIC Freetype::Freetype)
        target_compile_definitions(kaibench_core PUBLIC KAIBENCH_HAS_FREETYPE=1)
    endif()

    if(KAIBENCH_ENABLE_SANITIZERS)
        target_compile_options(kaibench_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(kaibench_core PUBLIC -fsanitize=address,undefined)
    endif()

    if(KAIBENCH_BUILD_TESTS)
        enable_testing()

        function(kaibench_add_test test_name target_name source_file)
            add_executable("${target_name}" "${source_file}")
            target_link_libraries("${target_name}" PRIVATE kaibench_core)
            target_compile_options("${target_name}" PRIVATE
                -Wall
                -Wextra
                -Wpedantic
                -Werror=return-type
                $<$<BOOL:${KAIBENCH_WARNINGS_AS_ERRORS}>:-Werror>
            )
            add_test(NAME "${test_name}" COMMAND "${target_name}")
        endfunction()

        kaibench_add_test(coexistence_tests kaibench_tests tests/coexistence_tests.cpp)
        kaibench_add_test(canvas_tests kaibench_canvas_tests tests/canvas_tests.cpp)
        kaibench_add_test(probes_tests kaibench_probes_tests tests/probes_tests.cpp)
        kaibench_add_test(navigation_tests kaibench_navigation_tests tests/navigation_tests.cpp)
        kaibench_add_test(renderer_tests kaibench_renderer_tests tests/renderer_tests.cpp)
        kaibench_add_test(stats_tests kaibench_stats_tests tests/stats_tests.cpp)
        kaibench_add_test(json_v1_tests kaibench_json_v1_tests tests/json_v1_tests.cpp)
        target_compile_definitions(kaibench_json_v1_tests PRIVATE
            KAIBENCH_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        )
        kaibench_add_test(cpu_workloads_tests kaibench_cpu_workloads_tests tests/cpu_workloads_tests.cpp)
        kaibench_add_test(memory_workloads_tests kaibench_memory_workloads_tests tests/memory_workloads_tests.cpp)
        kaibench_add_test(runner_tests kaibench_runner_tests tests/runner_tests.cpp)
        kaibench_add_test(ui_bench_tests kaibench_ui_bench_tests tests/ui_bench_tests.cpp)
        kaibench_add_test(gpu_probe_tests kaibench_gpu_probe_tests tests/gpu_probe_tests.cpp)
        kaibench_add_test(gpu_workloads_tests kaibench_gpu_workloads_tests tests/gpu_workloads_tests.cpp)
        kaibench_add_test(gpu_json_tests kaibench_gpu_json_tests tests/gpu_json_tests.cpp)
        kaibench_add_test(gpu_ui_tests kaibench_gpu_ui_tests tests/gpu_ui_tests.cpp)
        kaibench_add_test(gpu_graphics_tests kaibench_gpu_graphics_tests tests/gpu_graphics_tests.cpp)
        kaibench_add_test(history_store_tests kaibench_history_store_tests tests/history_store_tests.cpp)
        kaibench_add_test(full_benchmark_tests kaibench_full_benchmark_tests tests/full_benchmark_tests.cpp)
        kaibench_add_test(comparison_tests kaibench_comparison_tests tests/comparison_tests.cpp)
        kaibench_add_test(history_ui_tests kaibench_history_ui_tests tests/history_ui_tests.cpp)
        kaibench_add_test(visual_parity_tests kaibench_visual_parity_tests tests/visual_parity_tests.cpp)
    endif()
endif()
