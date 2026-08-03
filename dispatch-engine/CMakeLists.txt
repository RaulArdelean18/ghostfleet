cmake_minimum_required(VERSION 3.16)
project(dispatch_engine CXX)

# pugixml/doctest (fetched below) declare a cmake_minimum_required below
# what CMake >= 4.0 accepts at all; this only relaxes the policy floor
# for those subprojects, it doesn't change our own required version.
set(CMAKE_POLICY_VERSION_MINIMUM 3.5)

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

set(PUGIXML_NO_XPATH ON CACHE BOOL "" FORCE)
FetchContent_Declare(
    pugixml
    GIT_REPOSITORY https://github.com/zeux/pugixml.git
    GIT_TAG v1.14
)
FetchContent_MakeAvailable(pugixml)

# Header-only JSON lib, used only by main.cpp's HTTP layer.
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
)
FetchContent_MakeAvailable(nlohmann_json)

# Graph / OSM-loading code shared between the dispatch_engine executable
# and the test binary, so both link the same compiled objects.
add_library(dispatch_core STATIC
    src/graph.cpp
    src/osm_graph_loader.cpp
    src/dijkstra.cpp
    src/reversed_dijkstra.cpp
    src/astar.cpp
    src/landmarks.cpp
    src/astar_alt.cpp
    src/grid_index.cpp
    src/kd_tree.cpp
    src/min_cost_flow.cpp
    src/matching_pipeline.cpp
    src/dispatch_service.cpp
)
target_include_directories(dispatch_core PUBLIC include)
target_link_libraries(dispatch_core PUBLIC pugixml::pugixml)

add_executable(dispatch_engine
    src/main.cpp
)

target_link_libraries(dispatch_engine PRIVATE dispatch_core httplib::httplib nlohmann_json::nlohmann_json)

if(WIN32)
    target_link_libraries(dispatch_engine PRIVATE ws2_32)
else()
    find_package(Threads REQUIRED)
    target_link_libraries(dispatch_engine PRIVATE Threads::Threads)
endif()

# Manual verification tool (see tools/graph_stats.cpp), not part of the
# automated test suite.
add_executable(graph_stats tools/graph_stats.cpp)
target_link_libraries(graph_stats PRIVATE dispatch_core)

# Manual benchmark harness (see tools/benchmark_dijkstra.cpp): correctness
# vs. brute force on small graphs, plus timing. Not part of the automated
# test suite.
add_executable(benchmark_dijkstra tools/benchmark_dijkstra.cpp)
target_link_libraries(benchmark_dijkstra PRIVATE dispatch_core)

# Manual benchmark harness (see tools/benchmark_astar.cpp): A* correctness
# vs. Dijkstra plus timing/nodes-expanded comparison. Not part of the
# automated test suite.
add_executable(benchmark_astar tools/benchmark_astar.cpp)
target_link_libraries(benchmark_astar PRIVATE dispatch_core)

# Manual benchmark harness (see tools/benchmark_spatial_index.cpp): grid vs.
# k-d tree agreement plus build/update/query timing. Not part of the
# automated test suite.
add_executable(benchmark_spatial_index tools/benchmark_spatial_index.cpp)
target_link_libraries(benchmark_spatial_index PRIVATE dispatch_core)

enable_testing()

FetchContent_Declare(
    doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG v2.4.11
)
FetchContent_MakeAvailable(doctest)

add_executable(dispatch_engine_tests
    tests/test_osm_graph_loader.cpp
    tests/test_dijkstra.cpp
    tests/test_reversed_dijkstra.cpp
    tests/test_astar.cpp
    tests/test_landmarks.cpp
    tests/test_astar_alt.cpp
    tests/test_grid_index.cpp
    tests/test_kd_tree.cpp
    tests/test_min_cost_flow.cpp
    tests/test_matching_pipeline.cpp
    tests/test_matching_e2e.cpp
    tests/test_dispatch_service.cpp
)
target_link_libraries(dispatch_engine_tests PRIVATE dispatch_core doctest::doctest)

include(${doctest_SOURCE_DIR}/scripts/cmake/doctest.cmake)
doctest_discover_tests(dispatch_engine_tests)
