cmake_minimum_required(VERSION 3.16)

project(KaiBench VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(KAIBENCH_BUILD_TESTS "Build host unit tests" ON)
option(KAIBENCH_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer on host builds" OFF)
option(KAIBENCH_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

find_path(KAIBENCH_ZSTD_INCLUDE_DIR zstd.h
    HINTS /opt/devkitpro/portlibs/switch/include /opt/homebrew/opt/zstd/include /usr/local/include /usr/include
)
find_library(KAIBENCH_ZSTD_LIBRARY NAMES zstd libzstd
    HINTS /opt/devkitpro/portlibs/switch/lib /opt/homebrew/opt/zstd/lib /usr/local/lib /usr/lib
)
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
    target_compile_definitions(kaibench_core PUBLIC KAIBENCH_TARGET_NS2=1)
    target_include_directories(kaibench_core PUBLIC "/opt/devkitpro/portlibs/switch2/include")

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
    if(KAIBENCH_ENABLE_SANITIZERS)
        target_compile_options(kaibench_core PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(kaibench_core PUBLIC -fsanitize=address,undefined)
    endif()

    if(KAIBENCH_BUILD_TESTS)
        enable_testing()
        add_executable(kaibench_tests
            tests/coexistence_tests.cpp
        )
        target_link_libraries(kaibench_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME coexistence_tests COMMAND kaibench_tests)

        add_executable(kaibench_canvas_tests
            tests/canvas_tests.cpp
        )
        target_link_libraries(kaibench_canvas_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_canvas_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME canvas_tests COMMAND kaibench_canvas_tests)

        add_executable(kaibench_probes_tests
            tests/probes_tests.cpp
        )
        target_link_libraries(kaibench_probes_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_probes_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME probes_tests COMMAND kaibench_probes_tests)

        add_executable(kaibench_navigation_tests
            tests/navigation_tests.cpp
        )
        target_link_libraries(kaibench_navigation_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_navigation_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME navigation_tests COMMAND kaibench_navigation_tests)

        add_executable(kaibench_renderer_tests
            tests/renderer_tests.cpp
        )
        target_link_libraries(kaibench_renderer_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_renderer_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME renderer_tests COMMAND kaibench_renderer_tests)

        add_executable(kaibench_stats_tests
            tests/stats_tests.cpp
        )
        target_link_libraries(kaibench_stats_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_stats_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME stats_tests COMMAND kaibench_stats_tests)

        add_executable(kaibench_json_v1_tests
            tests/json_v1_tests.cpp
        )
        target_link_libraries(kaibench_json_v1_tests PRIVATE kaibench_core)
        target_compile_definitions(kaibench_json_v1_tests PRIVATE
            KAIBENCH_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        )
        target_compile_options(kaibench_json_v1_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME json_v1_tests COMMAND kaibench_json_v1_tests)

        add_executable(kaibench_cpu_workloads_tests
            tests/cpu_workloads_tests.cpp
        )
        target_link_libraries(kaibench_cpu_workloads_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_cpu_workloads_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME cpu_workloads_tests COMMAND kaibench_cpu_workloads_tests)

        add_executable(kaibench_memory_workloads_tests
            tests/memory_workloads_tests.cpp
        )
        target_link_libraries(kaibench_memory_workloads_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_memory_workloads_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME memory_workloads_tests COMMAND kaibench_memory_workloads_tests)

        add_executable(kaibench_runner_tests
            tests/runner_tests.cpp
        )
        target_link_libraries(kaibench_runner_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_runner_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME runner_tests COMMAND kaibench_runner_tests)

        add_executable(kaibench_ui_bench_tests
            tests/ui_bench_tests.cpp
        )
        target_link_libraries(kaibench_ui_bench_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_ui_bench_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME ui_bench_tests COMMAND kaibench_ui_bench_tests)

        add_executable(kaibench_gpu_probe_tests
            tests/gpu_probe_tests.cpp
        )
        target_link_libraries(kaibench_gpu_probe_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_gpu_probe_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME gpu_probe_tests COMMAND kaibench_gpu_probe_tests)

        add_executable(kaibench_gpu_workloads_tests
            tests/gpu_workloads_tests.cpp
        )
        target_link_libraries(kaibench_gpu_workloads_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_gpu_workloads_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME gpu_workloads_tests COMMAND kaibench_gpu_workloads_tests)

        add_executable(kaibench_gpu_json_tests
            tests/gpu_json_tests.cpp
        )
        target_link_libraries(kaibench_gpu_json_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_gpu_json_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME gpu_json_tests COMMAND kaibench_gpu_json_tests)

        add_executable(kaibench_gpu_ui_tests
            tests/gpu_ui_tests.cpp
        )
        target_link_libraries(kaibench_gpu_ui_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_gpu_ui_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME gpu_ui_tests COMMAND kaibench_gpu_ui_tests)

        add_executable(kaibench_gpu_graphics_tests
            tests/gpu_graphics_tests.cpp
        )
        target_link_libraries(kaibench_gpu_graphics_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_gpu_graphics_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME gpu_graphics_tests COMMAND kaibench_gpu_graphics_tests)

        add_executable(kaibench_history_store_tests
            tests/history_store_tests.cpp
        )
        target_link_libraries(kaibench_history_store_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_history_store_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME history_store_tests COMMAND kaibench_history_store_tests)

        add_executable(kaibench_full_benchmark_tests
            tests/full_benchmark_tests.cpp
        )
        target_link_libraries(kaibench_full_benchmark_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_full_benchmark_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME full_benchmark_tests COMMAND kaibench_full_benchmark_tests)

        add_executable(kaibench_comparison_tests
            tests/comparison_tests.cpp
        )
        target_link_libraries(kaibench_comparison_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_comparison_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME comparison_tests COMMAND kaibench_comparison_tests)

        add_executable(kaibench_history_ui_tests
            tests/history_ui_tests.cpp
        )
        target_link_libraries(kaibench_history_ui_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_history_ui_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
        )
        add_test(NAME history_ui_tests COMMAND kaibench_history_ui_tests)

        add_executable(kaibench_visual_parity_tests
            tests/visual_parity_tests.cpp
        )
        target_link_libraries(kaibench_visual_parity_tests PRIVATE kaibench_core)
        target_compile_options(kaibench_visual_parity_tests PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            -Werror=return-type
            $<$<BOOL:${KAIBENCH_WARNINGS_AS_ERRORS}>:-Werror>
        )
        add_test(NAME visual_parity_tests COMMAND kaibench_visual_parity_tests)
    endif()
endif()
