#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>

#include "graph.h"
#include "matching_pipeline.h"

using ghostfleet::Graph;
using ghostfleet::MatchingPipeline;

namespace {

// speed_kph = 3.6 => 1 m/s, so travel time in seconds equals length_m
// numerically. Keeps expected ETAs readable below.
constexpr double kSpeedOneMps = 3.6;

// Mirrors GridIndex's projection (same constants) so straight-line
// placement of nodes translates into exact, predictable k-NN pruning.
constexpr double kPi = 3.14159265358979323846;
constexpr double kMetersPerDegLat = 111320.0;
constexpr double kReferenceLatDeg = 46.7712;

double metersPerDegLon() {
    return kMetersPerDegLat * std::cos(kReferenceLatDeg * kPi / 180.0);
}

// (lat, lon) offset from (0, 0) landing exactly east_m/north_m away.
std::pair<double, double> offsetDeg(double east_m, double north_m) {
    return {north_m / kMetersPerDegLat, east_m / metersPerDegLon()};
}

bool hasAssignment(const std::vector<MatchingPipeline::Assignment> &assignments,
                    std::uint64_t vehicle_id, std::uint64_t request_id) {
    return std::any_of(assignments.begin(), assignments.end(),
                        [&](const auto &a) {
                            return a.vehicle_id == vehicle_id and a.request_id == request_id;
                        });
}

} // namespace

TEST_CASE("bipartite min-cost assignment picks the globally cheaper pairing") {
    // Two vehicles, two requests, all mutually reachable (k=2 keeps every
    // candidate), so this isolates MCMF's job from the grid prune step.
    // Costs (ETA-like): v0->r0=2, v0->r1=9, v1->r0=6, v1->r1=3. The
    // crossed matching (v0-r1, v1-r0) costs 15 vs. 5 for the correct one.
    Graph graph;
    graph.addNode(200, 0.0, 0.0); // r0
    graph.addNode(201, 0.0, 0.0); // r1
    graph.addNode(10, 0.0, 0.0);  // v0
    graph.addNode(11, 0.0, 0.0);  // v1
    graph.addEdge(10, 200, 2.0, kSpeedOneMps, 1);
    graph.addEdge(10, 201, 9.0, kSpeedOneMps, 2);
    graph.addEdge(11, 200, 6.0, kSpeedOneMps, 3);
    graph.addEdge(11, 201, 3.0, kSpeedOneMps, 4);

    MatchingPipeline pipeline(graph, /*cell_size_m=*/500.0);
    pipeline.addVehicle(0, 10);
    pipeline.addVehicle(1, 11);

    const auto assignments =
        pipeline.match({{100, 200}, {101, 201}}, /*k=*/2);

    REQUIRE(assignments.size() == 2);
    CHECK(hasAssignment(assignments, 0, 100));
    CHECK(hasAssignment(assignments, 1, 101));
}

TEST_CASE("grid k-NN prune limits candidates before ETA/MCMF ever see them") {
    // Vehicle A sits far away in a straight line but has a fast direct
    // edge to the pickup (ETA 50s). Vehicle B sits close in a straight
    // line but only reaches the pickup via a slow edge (ETA 500s).
    Graph graph;
    graph.addNode(100, 0.0, 0.0); // pickup

    const auto [latA, lonA] = offsetDeg(/*east_m=*/5000.0, /*north_m=*/0.0);
    graph.addNode(1, latA, lonA); // vehicle A: far, fast
    graph.addEdge(1, 100, 50.0, kSpeedOneMps, 1);

    const auto [latB, lonB] = offsetDeg(/*east_m=*/100.0, /*north_m=*/0.0);
    graph.addNode(2, latB, lonB); // vehicle B: near, slow
    graph.addEdge(2, 100, 500.0, kSpeedOneMps, 2);

    MatchingPipeline pipeline(graph, /*cell_size_m=*/500.0);
    pipeline.addVehicle(1, 1);
    pipeline.addVehicle(2, 2);

    SUBCASE("k=1 prunes to the spatially nearest vehicle, even though it has the worse ETA") {
        const auto assignments = pipeline.match({{100, 100}}, /*k=*/1);

        REQUIRE(assignments.size() == 1);
        CHECK(assignments[0].vehicle_id == 2);
        CHECK(assignments[0].eta_s == doctest::Approx(500.0));
    }

    SUBCASE("k=2 keeps both candidates, and MCMF picks the real min-ETA vehicle") {
        const auto assignments = pipeline.match({{100, 100}}, /*k=*/2);

        REQUIRE(assignments.size() == 1);
        CHECK(assignments[0].vehicle_id == 1);
        CHECK(assignments[0].eta_s == doctest::Approx(50.0));
    }
}

TEST_CASE("a spatially near but unreachable vehicle is left unmatched") {
    // The only edge between vehicle and pickup runs pickup -> vehicle, so
    // the vehicle can never reach the pickup; it must not be assigned.
    Graph graph;
    graph.addNode(100, 0.0, 0.0); // pickup
    graph.addNode(1, 0.0, 0.0);   // vehicle, co-located
    graph.addEdge(100, 1, 10.0, kSpeedOneMps, 1);

    MatchingPipeline pipeline(graph, /*cell_size_m=*/500.0);
    pipeline.addVehicle(1, 1);

    const auto assignments = pipeline.match({{100, 100}}, /*k=*/1);

    CHECK(assignments.empty());
}

TEST_CASE("a vehicle can only be assigned to one request") {
    // Both requests are only reachable from the same vehicle; the cheaper
    // request (r1, ETA 3) must win the single unit of vehicle capacity.
    Graph graph;
    graph.addNode(200, 0.0, 0.0); // r0
    graph.addNode(201, 0.0, 0.0); // r1
    graph.addNode(10, 0.0, 0.0);  // v0
    graph.addEdge(10, 200, 5.0, kSpeedOneMps, 1);
    graph.addEdge(10, 201, 3.0, kSpeedOneMps, 2);

    MatchingPipeline pipeline(graph, /*cell_size_m=*/500.0);
    pipeline.addVehicle(0, 10);

    const auto assignments =
        pipeline.match({{100, 200}, {101, 201}}, /*k=*/2);

    REQUIRE(assignments.size() == 1);
    CHECK(assignments[0].vehicle_id == 0);
    CHECK(assignments[0].request_id == 101);
}

TEST_CASE("removed vehicles are excluded from matching") {
    Graph graph;
    graph.addNode(100, 0.0, 0.0);
    graph.addNode(1, 0.0, 0.0);
    graph.addEdge(1, 100, 10.0, kSpeedOneMps, 1);

    MatchingPipeline pipeline(graph, /*cell_size_m=*/500.0);
    pipeline.addVehicle(1, 1);
    pipeline.removeVehicle(1);

    const auto assignments = pipeline.match({{100, 100}}, /*k=*/1);

    CHECK(assignments.empty());
}

TEST_CASE("no vehicles, no requests, or k=0 all produce an empty match") {
    Graph graph;
    graph.addNode(100, 0.0, 0.0);
    graph.addNode(1, 0.0, 0.0);
    graph.addEdge(1, 100, 10.0, kSpeedOneMps, 1);

    MatchingPipeline pipeline(graph, /*cell_size_m=*/500.0);

    CHECK(pipeline.match({{100, 100}}, /*k=*/1).empty()); // no vehicles

    pipeline.addVehicle(1, 1);
    CHECK(pipeline.match({}, /*k=*/1).empty());     // no requests
    CHECK(pipeline.match({{100, 100}}, /*k=*/0).empty()); // k=0
}

TEST_CASE("a ghost's sink penalty makes real requests win the vehicle") {
    // One vehicle: the ghost is 5 s away, the real request 50 s.
    Graph graph;
    graph.addNode(10, 0.0, 0.0);  // vehicle
    graph.addNode(200, 0.0, 0.0); // real request
    graph.addNode(201, 0.0, 0.0); // ghost
    graph.addEdge(10, 200, 50.0, kSpeedOneMps, 1);
    graph.addEdge(10, 201, 5.0, kSpeedOneMps, 2);

    MatchingPipeline pipeline(graph, /*cell_size_m=*/500.0);
    pipeline.addVehicle(0, 10);

    const auto assignments = pipeline.match({{100, 200}, {101, 201, /*ghost=*/true}}, /*k=*/2);
    REQUIRE(assignments.size() == 1);
    CHECK(assignments[0].request_id == 100);
    CHECK_FALSE(assignments[0].ghost);
}

TEST_CASE("ghosts farther than max_eta_s get no candidates") {
    Graph graph;
    graph.addNode(10, 0.0, 0.0);
    graph.addNode(201, 0.0, 0.0);
    graph.addEdge(10, 201, 400.0, kSpeedOneMps, 1);

    MatchingPipeline pipeline(graph, /*cell_size_m=*/500.0);
    pipeline.addVehicle(0, 10);

    CHECK(pipeline.match({{101, 201, true}}, 1, {/*penalty_s=*/3600.0, /*max_eta_s=*/300.0}).empty());
    const auto near = pipeline.match({{101, 201, true}}, 1, {3600.0, 500.0});
    REQUIRE(near.size() == 1);
    CHECK(near[0].ghost);
}
