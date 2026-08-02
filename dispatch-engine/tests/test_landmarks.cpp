#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_set>

#include "dijkstra.h"
#include "graph.h"
#include "landmarks.h"

using ghostfleet::Dijkstra;
using ghostfleet::Graph;
using ghostfleet::Landmarks;

namespace {

// speed_kph = 3.6 => 1 m/s, so travel time in seconds equals length_m
// numerically. Keeps expected weights readable below.
constexpr double kSpeedOneMps = 3.6;

// Directed graph, mirroring real one-way road directionality:
//
// 1 -> 3 : 1
// 1 -> 2 : 4
// 3 -> 2 : 1
// 2 -> 4 : 1
// 4 -> 5 : 1             (one-way out of 4; nothing can reach 4 via 5)
// 7 -> 4 : 2             (7 has no incoming edges: reachable from nowhere)
// 6 is fully isolated.
Graph buildFixtureGraph() {
    Graph graph;
    for (std::uint64_t id = 1; id <= 7; ++id) {
        graph.addNode(id, 0.0, 0.0);
    }
    graph.addEdge(1, 3, 1.0, kSpeedOneMps, /*osm_way_id=*/1);
    graph.addEdge(1, 2, 4.0, kSpeedOneMps, /*osm_way_id=*/2);
    graph.addEdge(3, 2, 1.0, kSpeedOneMps, /*osm_way_id=*/3);
    graph.addEdge(2, 4, 1.0, kSpeedOneMps, /*osm_way_id=*/4);
    graph.addEdge(4, 5, 1.0, kSpeedOneMps, /*osm_way_id=*/5);
    graph.addEdge(7, 4, 2.0, kSpeedOneMps, /*osm_way_id=*/6);
    return graph;
}

// Bidirectional ring, every node mutually reachable, so farthest-point
// selection can never run dry regardless of which node ends up as the
// (unspecified-order) seed landmark.
Graph buildStronglyConnectedGraph() {
    Graph graph;
    for (std::uint64_t id = 1; id <= 5; ++id) {
        graph.addNode(id, 0.0, 0.0);
    }
    for (std::uint64_t id = 1; id <= 5; ++id) {
        const std::uint64_t next = id % 5 + 1;
        graph.addEdge(id, next, 1.0, kSpeedOneMps, /*osm_way_id=*/id);
        graph.addEdge(next, id, 1.0, kSpeedOneMps, /*osm_way_id=*/id);
    }
    return graph;
}

// doctest::Approx compares via subtraction, which turns inf == inf into a
// NaN and reports a spurious mismatch; unreachable nodes need a plain
// equality check instead.
bool sameDistance(double a, double b) {
    if (std::isinf(a) or std::isinf(b)) return a == b;
    return a == doctest::Approx(b);
}

} // namespace

TEST_CASE("select(0) picks no landmarks") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(0);

    CHECK(landmarks.landmarkCount() == 0);
}

TEST_CASE("select on an empty graph picks no landmarks") {
    const Graph graph;
    Landmarks landmarks(graph);
    landmarks.select(3);

    CHECK(landmarks.landmarkCount() == 0);
}

TEST_CASE("select picks the requested number of distinct landmarks") {
    const Graph graph = buildStronglyConnectedGraph();
    Landmarks landmarks(graph);
    landmarks.select(3);

    REQUIRE(landmarks.landmarkCount() == 3);
    const auto &ids = landmarks.landmarkIds();
    CHECK(std::unordered_set<std::uint64_t>(ids.begin(), ids.end()).size() == 3);
}

TEST_CASE("selection stops early once no reachable, unpicked node remains") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    // Node 6 is isolated and 7 has no incoming edges, so farthest-point
    // selection from a forward-reachable seed can never pick either as a
    // *later* landmark; the walk runs dry before reaching the requested 7.
    landmarks.select(7);

    CHECK(landmarks.landmarkCount() < 7);
}

TEST_CASE("precomputed forward distances match a plain Dijkstra run from the landmark") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(1);
    REQUIRE(landmarks.landmarkCount() == 1);
    const auto landmark = landmarks.landmarkIds()[0];

    Dijkstra dijkstra(graph);
    dijkstra.run(landmark);

    for (std::uint64_t node = 1; node <= 7; ++node) {
        CAPTURE(node);
        CHECK(sameDistance(landmarks.distanceFrom(0, node), dijkstra.distanceTo(node)));
    }
}

TEST_CASE("precomputed backward distances match travel time *into* the landmark") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(1);
    REQUIRE(landmarks.landmarkCount() == 1);
    const auto landmark = landmarks.landmarkIds()[0];

    // distanceTo(landmark, node) is shortest travel time node->landmark;
    // cross-check it against a plain Dijkstra run rooted at each node.
    for (std::uint64_t node = 1; node <= 7; ++node) {
        CAPTURE(node);
        Dijkstra dijkstra(graph);
        dijkstra.run(node);
        CHECK(sameDistance(landmarks.distanceTo(0, node), dijkstra.distanceTo(landmark)));
    }
}

TEST_CASE("an unreachable node reports infinite distance from a landmark") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(1);
    REQUIRE(landmarks.landmarkCount() == 1);

    // Whatever node 1 selects as the seed landmark, node 6 is isolated and
    // can be reached from nowhere.
    CHECK(landmarks.distanceFrom(0, 6) == std::numeric_limits<double>::infinity());
    CHECK(landmarks.distanceTo(0, 6) == std::numeric_limits<double>::infinity());
}

TEST_CASE("out-of-range landmark index throws") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(1);

    CHECK_THROWS_AS(landmarks.distanceFrom(5, 1), std::out_of_range);
    CHECK_THROWS_AS(landmarks.distanceTo(5, 1), std::out_of_range);
}

TEST_CASE("landmarks can be reselected, replacing prior state") {
    const Graph graph = buildStronglyConnectedGraph();
    Landmarks landmarks(graph);

    landmarks.select(4);
    CHECK(landmarks.landmarkCount() == 4);

    landmarks.select(2);
    CHECK(landmarks.landmarkCount() == 2);
}
