# mh4u-rpi4: MH4U for ARM SBCs on Linux (Raspberry Pi 4). A wrapper around mh4n/native, as app_native/ is for Android
# and Windows: everything that is only for these boards goes here, so no other build ever sees it.
# Build it with scripts/build_rpi4.sh.
cmake_minimum_required(VERSION 3.25)
project(mh4u_rpi4 C CXX ASM)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (NOT CMAKE_SYSTEM_NAME STREQUAL "Linux" OR NOT CMAKE_SYSTEM_PROCESSOR STREQUAL "aarch64")
    message(FATAL_ERROR "rpi4/ is only for Linux on aarch64 (this is ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR})")
endif()

# The program looks for libSDL3.so.0 beside itself: Debian 13 has 3.2.10 and the app needs 3.4.18.
set(CMAKE_BUILD_WITH_INSTALL_RPATH ON)
set(CMAKE_INSTALL_RPATH "$ORIGIN")
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

set(MH4N_APP ON CACHE BOOL "" FORCE)
set(MH4N_TESTS OFF CACHE BOOL "")
find_package(SDL3 3.4.18 CONFIG REQUIRED)
add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../mh4n/native" mh4n)

add_executable(mh4u-rpi4 main.cpp depth_clear.cpp early_z.cpp gpu_driver.cpp shadow_gather.cpp)
target_link_libraries(mh4u-rpi4 PRIVATE mh4n::app SDL3::SDL3)
target_compile_options(mh4u-rpi4 PRIVATE -Wall -Wextra)

# lobby.cpp's Json holds a vector<pair<string, Json>> of itself. In C++20 libstdc++'s vector destructor is constexpr and
# is instantiated while Json is still incomplete, an error; libc++ (the Android and Windows builds) accepts it. In
# C++17 it is not constexpr. Only this file, only here.
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/../mh4n/native/src/net/lobby.cpp"
                            TARGET_DIRECTORY mh4n_net PROPERTIES COMPILE_OPTIONS -std=c++17)
