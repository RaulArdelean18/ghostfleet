#include <doctest/doctest.h>

#include <cstddef>
#include <random>

#include "min_cost_flow.h"

using ghostfleet::MinCostFlow;

TEST_CASE("single edge: flow and cost equal capacity and its unit cost") {
    MinCostFlow solver(2);
    solver.addEdge(0, 1, 5.0, 3.0);

    const auto result = solver.run(0, 1);

    CHECK(result.flow == doctest::Approx(5.0));
    CHECK(result.cost == doctest::Approx(15.0));
}

TEST_CASE("no path from source to sink: zero flow, zero cost") {
    MinCostFlow solver(3);
    solver.addEdge(0, 1, 5.0, 1.0);
    // Node 2 (sink) has no incoming edge.

    const auto result = solver.run(0, 2);

    CHECK(result.flow == doctest::Approx(0.0));
    CHECK(result.cost == doctest::Approx(0.0));
}

TEST_CASE("cheaper of two parallel paths is saturated first") {
    // 0 -> 1 -> 3 costs 1/unit, 0 -> 2 -> 3 costs 10/unit. Each path caps
    // flow at 4, but the true sink is node 4 with a 3->4 cap of 6, so the
    // solver must take all 4 units of the cheap path before spilling 2
    // units onto the expensive one to satisfy that demand.
    MinCostFlow solver(5);
    solver.addEdge(0, 1, 4.0, 0.5);
    solver.addEdge(1, 3, 4.0, 0.5);
    solver.addEdge(0, 2, 4.0, 5.0);
    solver.addEdge(2, 3, 4.0, 5.0);
    solver.addEdge(3, 4, 6.0, 0.0);

    const auto result = solver.run(0, 4);

    CHECK(result.flow == doctest::Approx(6.0));
    // 4 units at cost 1 + 2 units at cost 10.
    CHECK(result.cost == doctest::Approx(4.0 * 1.0 + 2.0 * 10.0));
}

TEST_CASE("bipartite assignment: min-cost perfect matching") {
    // Two vehicles, two riders, source -> vehicle -> rider -> sink, unit
    // capacities throughout. Costs (ETA-like):
    //   v0->r0 = 2, v0->r1 = 9
    //   v1->r0 = 6, v1->r1 = 3
    // Matching v0-r0, v1-r1 costs 5; the crossed matching costs 15, so the
    // solver must find the former.
    MinCostFlow solver(6);
    const std::size_t source = 0, v0 = 1, v1 = 2, r0 = 3, r1 = 4, sink = 5;

    solver.addEdge(source, v0, 1.0, 0.0);
    solver.addEdge(source, v1, 1.0, 0.0);
    solver.addEdge(v0, r0, 1.0, 2.0);
    solver.addEdge(v0, r1, 1.0, 9.0);
    solver.addEdge(v1, r0, 1.0, 6.0);
    solver.addEdge(v1, r1, 1.0, 3.0);
    solver.addEdge(r0, sink, 1.0, 0.0);
    solver.addEdge(r1, sink, 1.0, 0.0);

    const auto result = solver.run(source, sink);

    CHECK(result.flow == doctest::Approx(2.0));
    CHECK(result.cost == doctest::Approx(5.0));
}

TEST_CASE("second augmenting path must route back along a residual edge") {
    // Diamond with a cross edge: 0->1 (cap 1, cost 1), 0->2 (cap 1, cost 2),
    // 1->3 (cap 1, cost 2), 2->3 (cap 1, cost 1), 1->2 (cap 1, cost 0).
    // Cheapest single path is 0->1->3 (cost 3). Second unit must go
    // 0->2->3 (cost 3) directly, since 1->2 doesn't help here — but the
    // point is that the second Dijkstra pass runs with updated potentials
    // and must still find the correct (only remaining) path.
    MinCostFlow solver(4);
    solver.addEdge(0, 1, 1.0, 1.0);
    solver.addEdge(0, 2, 1.0, 2.0);
    solver.addEdge(1, 3, 1.0, 2.0);
    solver.addEdge(2, 3, 1.0, 1.0);
    solver.addEdge(1, 2, 1.0, 0.0);

    const auto result = solver.run(0, 3);

    CHECK(result.flow == doctest::Approx(2.0));
    CHECK(result.cost == doctest::Approx(3.0 + 3.0));
}

TEST_CASE("flowOn reports the flow routed through a specific edge") {
    // True sink is node 4, with a 3->4 cap of 4 driving total demand. The
    // cheap path (0->1->3) can only carry 3 units (the 1->3 cap), so the
    // solver must route the 4th unit through the expensive path to meet
    // that demand.
    MinCostFlow solver(5);
    const auto cheap = solver.addEdge(0, 1, 4.0, 1.0);
    const auto expensive = solver.addEdge(0, 2, 4.0, 10.0);
    solver.addEdge(1, 3, 3.0, 1.0);
    solver.addEdge(2, 3, 4.0, 10.0);
    solver.addEdge(3, 4, 4.0, 0.0);

    const auto result = solver.run(0, 4);

    CHECK(result.flow == doctest::Approx(4.0));
    CHECK(solver.flowOn(cheap) == doctest::Approx(3.0));
    CHECK(solver.flowOn(expensive) == doctest::Approx(1.0));
}

TEST_CASE("run is idempotent once max flow is reached") {
    MinCostFlow solver(2);
    solver.addEdge(0, 1, 3.0, 2.0);

    const auto first = solver.run(0, 1);
    const auto second = solver.run(0, 1);

    CHECK(first.flow == doctest::Approx(3.0));
    CHECK(second.flow == doctest::Approx(0.0));
    CHECK(second.cost == doctest::Approx(0.0));
}

TEST_CASE("large float-cost assignment terminates and saturates the matching") {
    // Regression: with hundreds of augmentations, float cancellation in the
    // Johnson potentials used to produce epsilon-negative reduced costs; a
    // settled node could then be re-relaxed into a PrevNode cycle and the
    // augmenting-path walk would spin forever. Dispatch-shaped instance:
    // complete bipartite, unit capacities, realistic ETA-like costs.
    constexpr std::size_t kSide = 200;
    std::mt19937 rng(42);
    std::uniform_real_distribution<double> etaS(15.0, 2500.0);

    const std::size_t source = 0, sink = 1;
    MinCostFlow solver(2 + 2 * kSide);
    for (std::size_t v = 0; v < kSide; ++v)
        solver.addEdge(source, 2 + v, 1.0, 0.0);
    for (std::size_t r = 0; r < kSide; ++r)
        solver.addEdge(2 + kSide + r, sink, 1.0, 0.0);
    for (std::size_t v = 0; v < kSide; ++v)
        for (std::size_t r = 0; r < kSide; ++r)
            solver.addEdge(2 + v, 2 + kSide + r, 1.0, etaS(rng));

    const auto result = solver.run(source, sink);

    // A perfect matching exists, so max flow must equal kSide.
    CHECK(result.flow == doctest::Approx(static_cast<double>(kSide)));
    CHECK(result.cost > 0.0);
}

TEST_CASE("zero-capacity edge carries no flow") {
    MinCostFlow solver(3);
    solver.addEdge(0, 1, 0.0, 1.0);
    solver.addEdge(0, 2, 5.0, 1.0);

    const auto result = solver.run(0, 2);

    CHECK(result.flow == doctest::Approx(5.0));
}
