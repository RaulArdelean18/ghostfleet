#include <doctest/doctest.h>

#include "astar_alt.h"
#include "graph.h"
#include "landmarks.h"

using ghostfleet::AStarALT;
using ghostfleet::Graph;
using ghostfleet::Landmarks;

namespace {

// speed_kph = 3.6 => 1 m/s, so travel time in seconds equals length_m.
constexpr double kSpeedOneMps = 3.6;

Graph buildFixtureGraph() {
    Graph graph;
    for (std::uint64_t id = 1; id <= 6; ++id) {
        graph.addNode(id, 0.0, 0.0);
    }
    graph.addEdge(1, 2, 4.0, kSpeedOneMps, /*osm_way_id=*/1);
    graph.addEdge(1, 3, 1.0, kSpeedOneMps, /*osm_way_id=*/2);
    graph.addEdge(3, 2, 1.0, kSpeedOneMps, /*osm_way_id=*/3);
    graph.addEdge(2, 4, 1.0, kSpeedOneMps, /*osm_way_id=*/4);
    graph.addEdge(2, 4, 10.0, kSpeedOneMps, /*osm_way_id=*/4);
    graph.addEdge(3, 4, 5.0, kSpeedOneMps, /*osm_way_id=*/5);
    graph.addEdge(4, 5, 1.0, kSpeedOneMps, /*osm_way_id=*/6);
    return graph;
}

Graph buildStronglyConnectedGraph() {
    Graph graph;
    for (std::uint64_t id = 1; id <= 8; ++id) {
        graph.addNode(id, 0.0, 0.0);
    }
    for (std::uint64_t id = 1; id <= 8; ++id) {
        const std::uint64_t next = id % 8 + 1;
        graph.addEdge(id, next, 1.0, kSpeedOneMps, /*osm_way_id=*/id);
        graph.addEdge(next, id, 1.0, kSpeedOneMps, /*osm_way_id=*/id);
    }
    return graph;
}

} // namespace

TEST_CASE("distance from source to itself is zero") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(2);
    AStarALT solver(graph, landmarks);
    solver.run(1, 1);

    CHECK(solver.reached());
    CHECK(solver.distance() == 0.0);
    CHECK(solver.path() == std::vector<std::uint64_t>{1});
}

TEST_CASE("shortest path prefers a cheaper indirect route over a heavier direct edge") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(2);
    AStarALT solver(graph, landmarks);
    solver.run(1, 2);

    CHECK(solver.distance() == doctest::Approx(2.0));
    CHECK(solver.path() == std::vector<std::uint64_t>{1, 3, 2});
}

TEST_CASE("parallel edges: relaxation keeps the smaller weight") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(2);
    AStarALT solver(graph, landmarks);
    solver.run(1, 4);

    CHECK(solver.distance() == doctest::Approx(3.0));
    CHECK(solver.path() == std::vector<std::uint64_t>{1, 3, 2, 4});
}

TEST_CASE("an unreachable target is not marked reached") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(2);
    AStarALT solver(graph, landmarks);
    solver.run(1, 6);

    CHECK_FALSE(solver.reached());
    CHECK(solver.path().empty());
}

TEST_CASE("edge direction is respected") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(2);
    AStarALT solver(graph, landmarks);
    solver.run(2, 1);

    CHECK_FALSE(solver.reached());
}

TEST_CASE("run from a nonexistent source reaches nothing") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(2);
    AStarALT solver(graph, landmarks);
    solver.run(999, 1);

    CHECK_FALSE(solver.reached());
}

TEST_CASE("run to a nonexistent target reaches nothing") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(2);
    AStarALT solver(graph, landmarks);
    solver.run(1, 999);

    CHECK_FALSE(solver.reached());
}

TEST_CASE("solver can be rerun for a different source/target pair, replacing prior state") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(2);
    AStarALT solver(graph, landmarks);

    solver.run(1, 2);
    CHECK(solver.reached());
    CHECK(solver.distance() == doctest::Approx(2.0));

    solver.run(2, 4);
    CHECK(solver.reached());
    CHECK(solver.distance() == doctest::Approx(1.0));
    CHECK(solver.path() == std::vector<std::uint64_t>{2, 4});
}

TEST_CASE("zero landmarks degrades to a correct (unguided) search") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(0);
    REQUIRE(landmarks.landmarkCount() == 0);

    AStarALT solver(graph, landmarks);
    solver.run(1, 4);

    CHECK(solver.reached());
    CHECK(solver.distance() == doctest::Approx(3.0));
}

TEST_CASE("ALT heuristic never expands more nodes than it has, on a larger connected graph") {
    const Graph graph = buildStronglyConnectedGraph();
    Landmarks landmarks(graph);
    landmarks.select(3);

    AStarALT solver(graph, landmarks);
    solver.run(1, 5);

    CHECK(solver.reached());
    CHECK(solver.expandedCount() <= graph.nodeCount());
}

TEST_CASE("out-of-range landmark index does not crash a landmark-free run") {
    const Graph graph = buildFixtureGraph();
    Landmarks landmarks(graph);
    landmarks.select(0);

    AStarALT solver(graph, landmarks);
    solver.run(1, 5);

    CHECK(solver.reached());
    CHECK(solver.distance() == doctest::Approx(4.0));
}
