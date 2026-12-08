cmake_minimum_required(VERSION 3.16)
project(robust_psd_c VERSION 0.1.0 LANGUAGES C)

include(CTest)
set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
option(RPSD_SANITIZE "Enable address and undefined behavior sanitizers" OFF)

if(MSVC)
    add_compile_options(/std:c11 /W4 /WX /fp:precise /utf-8)
    # MSVC's security deprecation warning applies to the portable C test tools.
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
elseif(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra -Werror -pedantic -ffp-contract=off)
endif()

if(RPSD_SANITIZE)
    if(NOT CMAKE_C_COMPILER_ID MATCHES "GNU|Clang" OR MSVC)
        message(FATAL_ERROR "RPSD_SANITIZE requires GCC or Clang")
    endif()
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined -fno-sanitize-recover=all)
    add_compile_options(-fno-sanitize-recover=all)
endif()

set(RPSD_SOURCES
    src/rpsd.c src/ring.c src/fft_radix2.c src/periodogram.c
    src/welch.c src/blind_mad.c src/abi.c
)
add_library(rpsd_static STATIC ${RPSD_SOURCES})
add_library(rpsd_shared SHARED ${RPSD_SOURCES})
set_target_properties(rpsd_shared PROPERTIES
    OUTPUT_NAME rpsd
    VERSION ${PROJECT_VERSION}
    SOVERSION 1
)
set_target_properties(rpsd_static PROPERTIES OUTPUT_NAME rpsd_static)
if(WIN32)
    set_target_properties(rpsd_shared PROPERTIES PREFIX "")
else()
    set_target_properties(rpsd_shared PROPERTIES C_VISIBILITY_PRESET hidden)
endif()
target_compile_definitions(rpsd_shared PRIVATE RPSD_BUILD_SHARED INTERFACE RPSD_USE_SHARED)
foreach(target rpsd_static rpsd_shared)
    target_include_directories(${target} PUBLIC include)
    if(NOT MSVC)
        target_link_libraries(${target} PUBLIC m)
    endif()
endforeach()

add_executable(bench_rpsd bench/bench_rpsd.c)
target_link_libraries(bench_rpsd PRIVATE rpsd_static)
if(BUILD_TESTING)
    add_executable(test_unit tests/unit/test_unit.c)
    add_executable(test_hil tests/hil/test_hil.c)
    target_link_libraries(test_unit PRIVATE rpsd_static)
    target_link_libraries(test_hil PRIVATE rpsd_static)
    add_test(NAME unit COMMAND test_unit)
    add_test(NAME hil COMMAND test_hil --out-dir ${CMAKE_CURRENT_BINARY_DIR}/hil)
endif()
