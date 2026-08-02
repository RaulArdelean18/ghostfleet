#include <doctest/doctest.h>

#include <unordered_set>

#include "graph.h"
#include "reversed_dijkstra.h"

using ghostfleet::Graph;
using ghostfleet::ReversedDijkstra;

namespace {

// speed_kph = 3.6 => 1 m/s, so travel time in seconds equals length_m
// numerically. Keeps expected weights readable below.
constexpr double kSpeedOneMps = 3.6;

// Directed, one-way edges (mirrors real road directionality) so that
// forward-reachability and reverse-reachability genuinely differ:
//
// 1 -> 3 : 1
// 1 -> 2 : 4
// 3 -> 2 : 1            (1->3->2 costs 2, cheaper than the direct 1->2 edge)
// 2 -> 4 : 1 and 10      (parallel edges; relaxation must keep the smaller one)
// 3 -> 4 : 5
// 4 -> 5 : 1             (one-way out of 4; nothing can reach 4 via 5)
// 7 -> 4 : 2             (7 has no incoming edges, so it can reach 4 but
//                          nothing can reach 7)
// 6 is fully isolated.
//
// Forward shortest travel time *to* node 4:
//   from 1: 1->3->2->4 = 1+1+1 = 3
//   from 2: 2->4 (parallel, min)  = 1
//   from 3: 3->2->4 = 1+1 = 2
//   from 7: 7->4 = 2
//   from 5: unreachable (no path from 5 to 4)
//   from 6: unreachable (isolated)
Graph buildFixtureGraph() {
    Graph graph;
    for (std::uint64_t id = 1; id <= 7; ++id) {
        graph.addNode(id, 0.0, 0.0);
    }
    graph.addEdge(1, 3, 1.0, kSpeedOneMps, /*osm_way_id=*/1);
    graph.addEdge(1, 2, 4.0, kSpeedOneMps, /*osm_way_id=*/2);
    graph.addEdge(3, 2, 1.0, kSpeedOneMps, /*osm_way_id=*/3);
    graph.addEdge(2, 4, 1.0, kSpeedOneMps, /*osm_way_id=*/4);
    graph.addEdge(2, 4, 10.0, kSpeedOneMps, /*osm_way_id=*/4);
    graph.addEdge(3, 4, 5.0, kSpeedOneMps, /*osm_way_id=*/5);
    graph.addEdge(4, 5, 1.0, kSpeedOneMps, /*osm_way_id=*/6);
    graph.addEdge(7, 4, 2.0, kSpeedOneMps, /*osm_way_id=*/7);
    return graph;
}

} // namespace

TEST_CASE("distance to the client from itself is zero") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);
    solver.run(4, {4}, /*k=*/1);

    CHECK(solver.reached(4));
    CHECK(solver.distanceTo(4) == 0.0);
}

TEST_CASE("distances are the forward travel time *to* the client, not from it") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);
    const std::unordered_set<std::uint64_t> candidates{1, 2, 3, 7};
    solver.run(4, candidates, /*k=*/candidates.size());

    CHECK(solver.distanceTo(2) == doctest::Approx(1.0));
    CHECK(solver.distanceTo(3) == doctest::Approx(2.0));
    CHECK(solver.distanceTo(7) == doctest::Approx(2.0));
    CHECK(solver.distanceTo(1) == doctest::Approx(3.0));
}

TEST_CASE("parallel edges: relaxation keeps the smaller weight") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);
    solver.run(4, {2}, /*k=*/1);

    // 2->4 exists at weight 1 and weight 10; the reverse search must settle
    // on the cheaper one.
    CHECK(solver.distanceTo(2) == doctest::Approx(1.0));
}

TEST_CASE("a one-way edge out of the client cannot be used to reach it") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);
    // 4->5 is one-way; there is no path from 5 back to 4.
    solver.run(4, {5}, /*k=*/1);

    CHECK_FALSE(solver.reached(5));
}

TEST_CASE("a node with no incoming edges is reachable but never a predecessor") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);
    // 7 can reach the client (7->4) even though nothing reaches 7.
    solver.run(4, {7}, /*k=*/1);

    CHECK(solver.reached(7));
    CHECK(solver.distanceTo(7) == doctest::Approx(2.0));
}

TEST_CASE("an isolated node is never reached") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);
    solver.run(4, {1, 2, 3, 5, 6, 7}, /*k=*/6);

    CHECK_FALSE(solver.reached(6));
}

TEST_CASE("run stops once k candidates are settled, in ascending distance order") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);
    const std::unordered_set<std::uint64_t> candidates{1, 2, 3, 5, 6, 7};
    solver.run(4, candidates, /*k=*/3);

    // Distances to 4: 2 -> 1, 3 -> 2, 7 -> 2, 1 -> 3. Ties break by node id,
    // so 3 (dist 2) settles before 7 (dist 2).
    const auto &settled = solver.settledCandidates();
    REQUIRE(settled.size() == 3);
    CHECK(settled[0] == std::pair<std::uint64_t, double>{2, 1.0});
    CHECK(settled[1] == std::pair<std::uint64_t, double>{3, 2.0});
    CHECK(settled[2] == std::pair<std::uint64_t, double>{7, 2.0});
}

TEST_CASE("a larger k settles every reachable candidate, still in ascending order") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);
    const std::unordered_set<std::uint64_t> candidates{1, 2, 3, 7};
    solver.run(4, candidates, /*k=*/candidates.size());

    const auto &settled = solver.settledCandidates();
    REQUIRE(settled.size() == 4);
    CHECK(settled[0] == std::pair<std::uint64_t, double>{2, 1.0});
    CHECK(settled[1] == std::pair<std::uint64_t, double>{3, 2.0});
    CHECK(settled[2] == std::pair<std::uint64_t, double>{7, 2.0});
    CHECK(settled[3] == std::pair<std::uint64_t, double>{1, 3.0});
}

TEST_CASE("k larger than the number of reachable candidates settles all of them") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);
    // 5 and 6 can never be settled (unreachable), so the search exhausts
    // the reachable graph instead of hanging or over-counting.
    const std::unordered_set<std::uint64_t> candidates{1, 2, 3, 5, 6, 7};
    solver.run(4, candidates, /*k=*/candidates.size());

    CHECK(solver.settledCandidates().size() == 4);
}

TEST_CASE("k = 0 settles nothing") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);
    solver.run(4, {2, 3}, /*k=*/0);

    CHECK(solver.settledCandidates().empty());
}

TEST_CASE("run from a nonexistent client reaches nothing") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);
    solver.run(999, {1, 2}, /*k=*/2);

    CHECK_FALSE(solver.reached(999));
    CHECK(solver.settledCandidates().empty());
}

TEST_CASE("solver can be rerun from a different client, replacing prior state") {
    const Graph graph = buildFixtureGraph();
    ReversedDijkstra solver(graph);

    solver.run(4, {2}, /*k=*/1);
    CHECK(solver.reached(2));
    CHECK(solver.distanceTo(2) == doctest::Approx(1.0));

    solver.run(2, {4}, /*k=*/1);
    // From 2's perspective as client: what can reach 2 is 1 (via 1->2) and
    // 3 (via 3->2); 4 cannot reach 2 at all (2->4 is one-way).
    CHECK_FALSE(solver.reached(4));
    CHECK(solver.settledCandidates().empty());
}
