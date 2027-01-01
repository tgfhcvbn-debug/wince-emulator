cmake_minimum_required(VERSION 3.22.1)
project("winceemu")

option(USE_UNICORN "Enable Unicorn Engine ARMv4T/Thumb backend" OFF)

add_library(winceemu SHARED
    native-lib.cpp
    pe_loader.cpp
    arm_cpu.cpp
    hle_runtime.cpp
    unicorn_backend.cpp
)

if(USE_UNICORN)
    # Place Unicorn Engine source under app/src/main/cpp/third_party/unicorn
    set(UNICORN_ARCH "arm" CACHE STRING "" FORCE)
    set(UNICORN_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    add_subdirectory(third_party/unicorn)
    target_compile_definitions(winceemu PRIVATE WINCE_USE_UNICORN=1)
    target_include_directories(winceemu PRIVATE third_party/unicorn/include)
    target_link_libraries(winceemu unicorn)
endif()

find_library(log-lib log)
find_library(jnigraphics-lib jnigraphics)

target_link_libraries(winceemu
    ${log-lib}
    ${jnigraphics-lib}
)
