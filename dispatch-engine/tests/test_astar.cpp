#include <doctest/doctest.h>

#include "astar.h"
#include "graph.h"

using ghostfleet::AStar;
using ghostfleet::Graph;

namespace {

// speed_kph = 3.6 => 1 m/s, so travel time in seconds equals length_m
// numerically. All nodes sit at (0,0), so the heuristic is always zero.
constexpr double kSpeedOneMps = 3.6;

// 1 -> 2 : 4
// 1 -> 3 : 1
// 3 -> 2 : 1            (1->3->2 costs 2, cheaper than the direct 1->2 edge)
// 2 -> 4 : 1 and 10      (parallel edges; relaxation must keep the smaller one)
// 3 -> 4 : 5
// 4 -> 5 : 1
// 6 is isolated, unreachable from 1.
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

// Chain 1->2->3->4 with real coordinates, plus a longer direct 1->4 edge.
// ~111.19 m per 0.001 degree of longitude at the equator.
Graph buildGeoFixtureGraph() {
    Graph graph;
    graph.addNode(1, 0.0, 0.000);
    graph.addNode(2, 0.0, 0.001);
    graph.addNode(3, 0.0, 0.002);
    graph.addNode(4, 0.0, 0.003);

    graph.addEdge(1, 2, 115.0, kSpeedOneMps, /*osm_way_id=*/1);
    graph.addEdge(2, 3, 115.0, kSpeedOneMps, /*osm_way_id=*/2);
    graph.addEdge(3, 4, 115.0, kSpeedOneMps, /*osm_way_id=*/3);
    // Direct edge is worse than the chain (345 < 400).
    graph.addEdge(1, 4, 400.0, kSpeedOneMps, /*osm_way_id=*/4);
    return graph;
}

} // namespace

TEST_CASE("distance from source to itself is zero") {
    const Graph graph = buildFixtureGraph();
    AStar solver(graph);
    solver.run(1, 1);

    CHECK(solver.reached());
    CHECK(solver.distance() == 0.0);
    CHECK(solver.path() == std::vector<std::uint64_t>{1});
}

TEST_CASE("shortest path prefers a cheaper indirect route over a heavier direct edge") {
    const Graph graph = buildFixtureGraph();
    AStar solver(graph);
    solver.run(1, 2);

    // 1->3->2 (1+1=2) beats the direct 1->2 edge (4).
    CHECK(solver.distance() == doctest::Approx(2.0));
    CHECK(solver.path() == std::vector<std::uint64_t>{1, 3, 2});
}

TEST_CASE("parallel edges: relaxation keeps the smaller weight") {
    const Graph graph = buildFixtureGraph();
    AStar solver(graph);
    solver.run(1, 4);

    // 4 is reached via 1->3->2->4 (1+1+1=3), not the 2->4 weight-10 edge
    // and not via 3->4 directly (1+5=6).
    CHECK(solver.distance() == doctest::Approx(3.0));
    CHECK(solver.path() == std::vector<std::uint64_t>{1, 3, 2, 4});
}

TEST_CASE("an unreachable target is not marked reached") {
    const Graph graph = buildFixtureGraph();
    AStar solver(graph);
    solver.run(1, 6);

    CHECK_FALSE(solver.reached());
    CHECK(solver.path().empty());
}

TEST_CASE("edge direction is respected") {
    const Graph graph = buildFixtureGraph();
    AStar solver(graph);
    solver.run(2, 1);

    // Only 2->4 (and onward to 5) exist from node 2; nothing routes back to 1.
    CHECK_FALSE(solver.reached());
}

TEST_CASE("run from a nonexistent source reaches nothing") {
    const Graph graph = buildFixtureGraph();
    AStar solver(graph);
    solver.run(999, 1);

    CHECK_FALSE(solver.reached());
}

TEST_CASE("run to a nonexistent target reaches nothing") {
    const Graph graph = buildFixtureGraph();
    AStar solver(graph);
    solver.run(1, 999);

    CHECK_FALSE(solver.reached());
}

TEST_CASE("solver can be rerun for a different source/target pair, replacing prior state") {
    const Graph graph = buildFixtureGraph();
    AStar solver(graph);

    solver.run(1, 2);
    CHECK(solver.reached());
    CHECK(solver.distance() == doctest::Approx(2.0));

    solver.run(2, 4);
    CHECK(solver.reached());
    CHECK(solver.distance() == doctest::Approx(1.0));
    CHECK(solver.path() == std::vector<std::uint64_t>{2, 4});
}

TEST_CASE("straight-line heuristic still finds the true shortest path") {
    const Graph graph = buildGeoFixtureGraph();
    AStar solver(graph);
    solver.run(1, 4);

    CHECK(solver.reached());
    // Chain (115*3=345) beats the direct edge (400).
    CHECK(solver.distance() == doctest::Approx(345.0));
    CHECK(solver.path() == std::vector<std::uint64_t>{1, 2, 3, 4});
}

TEST_CASE("heuristic-guided search never expands more nodes than it has") {
    const Graph graph = buildGeoFixtureGraph();
    AStar solver(graph);
    solver.run(1, 4);

    CHECK(solver.expandedCount() <= graph.nodeCount());
}
