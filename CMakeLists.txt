cmake_minimum_required(VERSION 3.16)

project(KaiBench VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(KAIBENCH_BUILD_TESTS "Build host unit tests" ON)
option(KAIBENCH_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer on host builds" OFF)

add_library(kaibench_core STATIC
    src/ui/canvas.cpp
    src/ui/display_coexistence.cpp
)

target_include_directories(kaibench_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_options(kaibench_core PRIVATE
    -Wall
    -Wextra
    -Wpedantic
    -Werror=return-type
)

if(NINTENDO_SWITCH2)
    target_compile_definitions(kaibench_core PUBLIC KAIBENCH_TARGET_NS2=1)

    add_executable(KaiBench
        src/platform/ns2_main.cpp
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
    endif()
endif()
