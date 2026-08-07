#include <doctest/doctest.h>

#include "dijkstra.h"
#include "graph.h"

using ghostfleet::Dijkstra;
using ghostfleet::Graph;

namespace {

// speed_kph = 3.6 => 1 m/s, so travel time in seconds equals length_m
// numerically. Keeps expected weights readable below.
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

} // namespace

TEST_CASE("distance from source to itself is zero") {
    const Graph graph = buildFixtureGraph();
    Dijkstra solver(graph);
    solver.run(1);

    CHECK(solver.reached(1));
    CHECK(solver.distanceTo(1) == 0.0);
}

TEST_CASE("shortest path prefers a cheaper indirect route over a heavier "
          "direct edge") {
    const Graph graph = buildFixtureGraph();
    Dijkstra solver(graph);
    solver.run(1);

    // 1->3->2 (1+1=2) beats the direct 1->2 edge (4).
    CHECK(solver.distanceTo(2) == doctest::Approx(2.0));
    CHECK(solver.distanceTo(3) == doctest::Approx(1.0));
}

TEST_CASE("parallel edges: relaxation keeps the smaller weight") {
    const Graph graph = buildFixtureGraph();
    Dijkstra solver(graph);
    solver.run(1);

    // 4 is reached via 1->3->2->4 (1+1+1=3), not the 2->4 weight-10 edge
    // and not via 3->4 directly (1+5=6).
    CHECK(solver.distanceTo(4) == doctest::Approx(3.0));
    CHECK(solver.distanceTo(5) == doctest::Approx(4.0));
}

TEST_CASE("unreachable nodes are not marked reached") {
    const Graph graph = buildFixtureGraph();
    Dijkstra solver(graph);
    solver.run(1);

    CHECK_FALSE(solver.reached(6));
}

TEST_CASE("edge direction is respected") {
    const Graph graph = buildFixtureGraph();
    Dijkstra solver(graph);
    solver.run(2);

    // Only 2->4 (and onward to 5) exist from node 2; nothing routes
    // back to 1 or 3.
    CHECK_FALSE(solver.reached(1));
    CHECK_FALSE(solver.reached(3));
    CHECK(solver.distanceTo(4) == doctest::Approx(1.0));
    CHECK(solver.distanceTo(5) == doctest::Approx(2.0));
}

TEST_CASE("pathTo returns the full node sequence along the shortest route") {
    const Graph graph = buildFixtureGraph();
    Dijkstra solver(graph);
    solver.run(1);

    CHECK(solver.pathTo(4) == std::vector<std::uint64_t>{1, 3, 2, 4});
}

TEST_CASE("pathTo for source to itself is a single-node path") {
    const Graph graph = buildFixtureGraph();
    Dijkstra solver(graph);
    solver.run(1);

    CHECK(solver.pathTo(1) == std::vector<std::uint64_t>{1});
}

TEST_CASE("pathTo is empty for an unreachable target") {
    const Graph graph = buildFixtureGraph();
    Dijkstra solver(graph);
    solver.run(1);

    CHECK(solver.pathTo(6).empty());
}

TEST_CASE("run from a nonexistent source reaches nothing") {
    const Graph graph = buildFixtureGraph();
    Dijkstra solver(graph);
    solver.run(999);

    CHECK_FALSE(solver.reached(999));
    CHECK_FALSE(solver.reached(1));
}

TEST_CASE("targeted run gives the same distance and path as a full run") {
    const Graph graph = buildFixtureGraph();
    Dijkstra full(graph);
    full.run(1);

    Dijkstra targeted(graph);
    targeted.run(1, /*target=*/4);

    CHECK(targeted.reached(4));
    CHECK(targeted.distanceTo(4) == doctest::Approx(full.distanceTo(4)));
    CHECK(targeted.pathTo(4) == full.pathTo(4));
    CHECK(targeted.expandedCount() <= full.expandedCount());
}

TEST_CASE("targeted run with an unreachable target explores without error") {
    const Graph graph = buildFixtureGraph();
    Dijkstra solver(graph);
    solver.run(1, /*target=*/6);

    CHECK_FALSE(solver.reached(6));
    CHECK(solver.pathTo(6).empty());
    // Everything actually reachable was still settled along the way.
    CHECK(solver.reached(5));
}

TEST_CASE(
    "solver can be rerun from a different source, replacing prior state") {
    const Graph graph = buildFixtureGraph();
    Dijkstra solver(graph);

    solver.run(1);
    CHECK(solver.reached(2));

    solver.run(2);
    CHECK_FALSE(
        solver.reached(1)); // stale result from the first run must not linger
    CHECK(solver.distanceTo(4) == doctest::Approx(1.0));
}
