cmake_minimum_required(VERSION 3.16)
project(dispatch_engine CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# cpp-httplib is fetched at configure time into build/_deps (gitignored),
# not vendored into the source tree.
include(FetchContent)

set(HTTPLIB_USE_OPENSSL_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_ZLIB_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_BROTLI_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
set(HTTPLIB_USE_ZSTD_IF_AVAILABLE OFF CACHE BOOL "" FORCE)
# This MinGW/UCRT64 toolchain's Windows SDK headers don't expose
# GetAddrInfoExCancel, which the non-blocking path requires.
set(HTTPLIB_USE_NON_BLOCKING_GETADDRINFO OFF CACHE BOOL "" FORCE)

FetchContent_Declare(
    httplib
    GIT_REPOSITORY https://github.com/yhirose/cpp-httplib.git
    GIT_TAG v0.51.0
)
FetchContent_MakeAvailable(httplib)

add_executable(dispatch_engine
    src/main.cpp
)

target_link_libraries(dispatch_engine PRIVATE httplib::httplib)

if(WIN32)
    target_link_libraries(dispatch_engine PRIVATE ws2_32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(dispatch_engine PRIVATE Threads::Threads)
endif()
