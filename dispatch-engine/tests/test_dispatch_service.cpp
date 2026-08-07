#include <doctest/doctest.h>

#include <algorithm>

#include "dispatch_service.h"
#include "graph.h"
#include "grid_index.h"

using ghostfleet::DispatchService;
using ghostfleet::Graph;

namespace {

// speed_kph = 3.6 => 1 m/s, so travel time in seconds equals length_m.
constexpr double kSpeedOneMps = 3.6;

Graph buildLinearGraph() {
    // pickup(100) <-> vehicle(1), 10m apart.
    Graph graph;
    graph.addNode(100, 0.0, 0.0);
    graph.addNode(101, 0.0, 0.0);
    graph.addNode(1, 0.0, 0.0);
    graph.addEdge(1, 100, 10.0, kSpeedOneMps, 1);
    graph.addEdge(100, 1, 10.0, kSpeedOneMps, 2);
    return graph;
}

} // namespace

TEST_CASE("addVehicle/addRequest reject unknown nodes") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    CHECK(service.addVehicle(1, /*node_id=*/999) == DispatchService::AddResult::UnknownNode);
    CHECK(service.addRequest(1, /*node_id=*/999) == DispatchService::AddResult::UnknownNode);
    CHECK(service.addVehicle(1, 1) == DispatchService::AddResult::Ok);
    CHECK(service.addRequest(1, 100) == DispatchService::AddResult::Ok);
}

TEST_CASE("tick matches a pending request to an idle vehicle and updates state") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    service.addVehicle(1, 1);
    service.addRequest(100, 100);

    const auto result = service.tick();
    const auto &assignments = result.assignments;
    REQUIRE(assignments.size() == 1);
    CHECK(assignments[0].vehicle_id == 1);
    CHECK(assignments[0].request_id == 100);
    CHECK(assignments[0].eta_s == doctest::Approx(10.0));

    const auto vehicles = service.vehicles();
    REQUIRE(vehicles.size() == 1);
    CHECK(vehicles[0].status == DispatchService::VehicleStatus::Assigned);
    CHECK(vehicles[0].assigned_request_id == 100);

    const auto requests = service.requests();
    REQUIRE(requests.size() == 1);
    CHECK(requests[0].status == DispatchService::RequestStatus::Assigned);
    CHECK(requests[0].assigned_vehicle_id == 1);
}

TEST_CASE("an assigned vehicle is not offered again on the next tick") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    service.addVehicle(1, 1);
    service.addRequest(100, 100);
    REQUIRE(service.tick().assignments.size() == 1);

    // A second request arrives; the only vehicle is already busy.
    service.addRequest(101, 100);
    CHECK(service.tick().assignments.empty());

    const auto requests = service.requests();
    const auto second = std::find_if(requests.begin(), requests.end(),
                                     [](const auto &r) { return r.request_id == 101; });
    REQUIRE(second != requests.end());
    CHECK(second->status == DispatchService::RequestStatus::Pending);
}

TEST_CASE("an unmatched request stays pending and is retried on the next tick") {
    Graph graph;
    graph.addNode(100, 0.0, 0.0); // pickup, unreachable from anywhere
    graph.addNode(1, 0.0, 0.0);
    // no edges at all

    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);
    service.addVehicle(1, 1);
    service.addRequest(100, 100);

    CHECK(service.tick().assignments.empty());
    const auto requests = service.requests();
    REQUIRE(requests.size() == 1);
    CHECK(requests[0].status == DispatchService::RequestStatus::Pending);

    // Still retried, still unmatched, on a later tick.
    CHECK(service.tick().assignments.empty());
}

TEST_CASE("re-adding an idle vehicle relocates it") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    service.addVehicle(1, 1);
    CHECK(service.addVehicle(1, 100) == DispatchService::AddResult::Ok);

    const auto vehicles = service.vehicles();
    REQUIRE(vehicles.size() == 1);
    CHECK(vehicles[0].node_id == 100);
    CHECK(vehicles[0].status == DispatchService::VehicleStatus::Idle);
}

TEST_CASE("a vehicle mid-trip can't be pulled off its passenger by re-adding it") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    service.addVehicle(1, 1);
    service.addRequest(100, 100);
    REQUIRE(service.tick().assignments.size() == 1); // vehicle 1 now Assigned to request 100

    CHECK(service.addVehicle(1, 1) == DispatchService::AddResult::VehicleBusy);

    // Untouched: still working the same trip, not reset to Idle.
    const auto vehicles = service.vehicles();
    REQUIRE(vehicles.size() == 1);
    CHECK(vehicles[0].status == DispatchService::VehicleStatus::Assigned);
    CHECK(vehicles[0].assigned_request_id == 100);

    // A second vehicle is still free to take a different request.
    service.addVehicle(2, 1);
    service.addRequest(101, 100);
    const auto assignments = service.tick().assignments;
    REQUIRE(assignments.size() == 1);
    CHECK(assignments[0].vehicle_id == 2);
    CHECK(assignments[0].request_id == 101);
}

TEST_CASE("tick with no pending requests is a no-op") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);
    service.addVehicle(1, 1);

    CHECK(service.tick().assignments.empty());
}

TEST_CASE("a full trip advances Assigned -> Boarding -> PickedUp -> completed, freeing the vehicle") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    service.addVehicle(1, 1);
    service.addRequest(100, 100);

    const auto assignResult = service.tick(/*elapsed_s=*/0.0);
    REQUIRE(assignResult.assignments.size() == 1);
    CHECK(assignResult.pickups.empty());
    CHECK(assignResult.completions.empty());

    const double pickupEtaS = assignResult.assignments[0].eta_s;
    const auto requestsBeforePickup = service.requests();
    REQUIRE(requestsBeforePickup.size() == 1);
    const double dropoffEtaS = requestsBeforePickup[0].dropoff_eta_s;
    const std::uint64_t destinationNodeId = requestsBeforePickup[0].destination_node_id;

    const auto vehiclesAssigned = service.vehicles();
    REQUIRE(vehiclesAssigned.size() == 1);
    REQUIRE_FALSE(vehiclesAssigned[0].leg_path_node_ids.empty());
    CHECK(vehiclesAssigned[0].leg_path_node_ids.front() == 1); // vehicle's own node
    CHECK(vehiclesAssigned[0].leg_path_node_ids.back() == 100); // pickup

    // Vehicle arrives and starts boarding — no pickup event yet.
    const auto arriveResult = service.tick(pickupEtaS);
    CHECK(arriveResult.assignments.empty());
    CHECK(arriveResult.pickups.empty());
    CHECK(arriveResult.completions.empty());

    const auto vehiclesBoarding = service.vehicles();
    REQUIRE(vehiclesBoarding.size() == 1);
    CHECK(vehiclesBoarding[0].status == DispatchService::VehicleStatus::Boarding);
    CHECK(vehiclesBoarding[0].node_id == 100); // physically at pickup
    CHECK(vehiclesBoarding[0].leg_path_node_ids.empty()); // stationary, nothing to animate

    const auto requestsBoarding = service.requests();
    REQUIRE(requestsBoarding.size() == 1);
    CHECK(requestsBoarding[0].status == DispatchService::RequestStatus::Assigned);

    // A large elapsed_s guarantees crossing the boarding dwell without knowing its exact duration.
    const auto pickupResult = service.tick(/*elapsed_s=*/100000.0);
    CHECK(pickupResult.assignments.empty());
    REQUIRE(pickupResult.pickups.size() == 1);
    CHECK(pickupResult.pickups[0].vehicle_id == 1);
    CHECK(pickupResult.pickups[0].request_id == 100);
    CHECK(pickupResult.completions.empty());

    const auto vehiclesOnTrip = service.vehicles();
    REQUIRE(vehiclesOnTrip.size() == 1);
    CHECK(vehiclesOnTrip[0].status == DispatchService::VehicleStatus::OnTrip);
    CHECK(vehiclesOnTrip[0].eta_s == doctest::Approx(dropoffEtaS));
    REQUIRE_FALSE(vehiclesOnTrip[0].leg_path_node_ids.empty());
    CHECK(vehiclesOnTrip[0].leg_path_node_ids.front() == 100); // pickup
    CHECK(vehiclesOnTrip[0].leg_path_node_ids.back() == destinationNodeId);

    const auto requestsPickedUp = service.requests();
    REQUIRE(requestsPickedUp.size() == 1);
    CHECK(requestsPickedUp[0].status == DispatchService::RequestStatus::PickedUp);

    // Advance to dropoff: trip completes, request disappears, vehicle is idle again.
    const auto completeResult = service.tick(dropoffEtaS);
    CHECK(completeResult.assignments.empty());
    CHECK(completeResult.pickups.empty());
    REQUIRE(completeResult.completions.size() == 1);
    CHECK(completeResult.completions[0].vehicle_id == 1);
    CHECK(completeResult.completions[0].request_id == 100);
    CHECK(completeResult.completions[0].distance_m >= 0.0);

    CHECK(service.requests().empty());
    const auto vehiclesIdle = service.vehicles();
    REQUIRE(vehiclesIdle.size() == 1);
    CHECK(vehiclesIdle[0].status == DispatchService::VehicleStatus::Idle);
    CHECK(vehiclesIdle[0].leg_path_node_ids.empty());
}

TEST_CASE("addRequest picks a destination distinct from the pickup node") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    service.addRequest(100, 100);
    const auto requests = service.requests();
    REQUIRE(requests.size() == 1);
    CHECK(requests[0].destination_node_id != requests[0].node_id);
    CHECK(requests[0].distance_m >= 0.0);
    CHECK(requests[0].dropoff_eta_s >= 0.0);
}

TEST_CASE("nearestNode snaps a coordinate to the closest graph node") {
    Graph graph;
    graph.addNode(1, 46.770, 23.590);
    graph.addNode(2, 46.780, 23.600);
    graph.addNode(3, 46.760, 23.580);
    DispatchService service(graph, /*cell_size_m=*/200.0, /*match_k=*/5);

    const auto nearest = service.nearestNode(46.7701, 23.5901);
    REQUIRE(nearest.has_value());
    CHECK(nearest->node_id == 1);
    CHECK(nearest->distance_m > 0.0);
}

TEST_CASE("removeVehicle removes an idle vehicle") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    service.addVehicle(1, 1);
    CHECK(service.removeVehicle(1) == DispatchService::RemoveResult::Ok);
    CHECK(service.vehicles().empty());
}

TEST_CASE("removeVehicle reports NotFound for an unknown vehicle_id") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    CHECK(service.removeVehicle(999) == DispatchService::RemoveResult::NotFound);
}

TEST_CASE("removeVehicle frees a mid-trip vehicle's request back to Pending") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    service.addVehicle(1, 1);
    service.addRequest(100, 100);
    REQUIRE(service.tick().assignments.size() == 1); // vehicle 1 now Assigned to request 100

    CHECK(service.removeVehicle(1) == DispatchService::RemoveResult::Ok);
    CHECK(service.vehicles().empty());

    const auto requests = service.requests();
    REQUIRE(requests.size() == 1);
    CHECK(requests[0].status == DispatchService::RequestStatus::Pending);
    CHECK(requests[0].assigned_vehicle_id == 0);

    // The freed request is matchable again by another vehicle.
    service.addVehicle(2, 1);
    const auto assignments = service.tick().assignments;
    REQUIRE(assignments.size() == 1);
    CHECK(assignments[0].vehicle_id == 2);
    CHECK(assignments[0].request_id == 100);
}

TEST_CASE("removed idle vehicle is not offered a match on the next tick") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    service.addVehicle(1, 1);
    CHECK(service.removeVehicle(1) == DispatchService::RemoveResult::Ok);

    service.addRequest(100, 100);
    CHECK(service.tick().assignments.empty());
}

TEST_CASE("clear wipes all vehicles and requests, including trips in progress") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    service.addVehicle(1, 1);
    service.addVehicle(2, 1);
    service.addRequest(100, 100);
    REQUIRE(service.tick().assignments.size() == 1); // one trip now in progress

    const auto cleared = service.clear();
    CHECK(cleared.vehicles_removed == 2);
    CHECK(cleared.requests_removed == 1);
    CHECK(service.vehicles().empty());
    CHECK(service.requests().empty());

    // Cleared vehicles are gone from the matching pipeline too: a fresh request
    // finds no one until a fresh vehicle is added.
    service.addRequest(101, 100);
    CHECK(service.tick().assignments.empty());
    service.addVehicle(3, 1);
    const auto assignments = service.tick().assignments;
    REQUIRE(assignments.size() == 1);
    CHECK(assignments[0].vehicle_id == 3);
}

TEST_CASE("a huge pending backlog is matched in bounded batches across ticks, oldest first") {
    // A long two-way chain: one vehicle and one request per node, so every
    // request has an adjacent idle vehicle and all of them are matchable.
    constexpr std::size_t kCount = DispatchService::kMaxMatchBatchPerTick + 40;
    Graph graph;
    for (std::uint64_t i = 0; i < kCount; ++i)
        graph.addNode(i, 46.7 + i * 0.0001, 23.6);
    for (std::uint64_t i = 0; i + 1 < kCount; ++i) {
        graph.addEdge(i, i + 1, 10.0, kSpeedOneMps, 1);
        graph.addEdge(i + 1, i, 10.0, kSpeedOneMps, 1);
    }

    DispatchService service(graph, /*cell_size_m=*/200.0, /*match_k=*/5);
    for (std::uint64_t i = 0; i < kCount; ++i) {
        REQUIRE(service.addVehicle(1000 + i, i) == DispatchService::AddResult::Ok);
        REQUIRE(service.addRequest(2000 + i, i) == DispatchService::AddResult::Ok);
    }

    const auto first = service.tick(0.0);
    CHECK(first.assignments.size() <= DispatchService::kMaxMatchBatchPerTick);
    CHECK(first.assignments.size() > 0);
    // Oldest requests (smallest ids) go first.
    for (const auto &assignment : first.assignments)
        CHECK(assignment.request_id < 2000 + DispatchService::kMaxMatchBatchPerTick);

    // Later ticks drain the rest of the backlog.
    std::size_t assigned = first.assignments.size();
    for (int i = 0; i < 5 and assigned < kCount; ++i)
        assigned += service.tick(0.0).assignments.size();
    CHECK(assigned == kCount);
}

TEST_CASE("randomNode returns a node id from the graph") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    const auto picked = service.randomNode();
    REQUIRE(picked.has_value());
    CHECK(graph.hasNode(*picked));
}

TEST_CASE("randomNode returns nullopt for an empty graph") {
    const Graph graph;
    DispatchService service(graph, /*cell_size_m=*/200.0, /*match_k=*/5);

    CHECK_FALSE(service.randomNode().has_value());
}

TEST_CASE("nearestNode returns nullopt for an empty graph") {
    const Graph graph;
    DispatchService service(graph, /*cell_size_m=*/200.0, /*match_k=*/5);

    CHECK_FALSE(service.nearestNode(46.77, 23.59).has_value());
}

TEST_CASE("nearestNode measures distance to the nearest road segment, not the nearest intersection") {
    Graph graph;
    // A ~200m east-west street; like real OSM data, only the endpoints are nodes,
    // there's no vertex modeling any point in between.
    graph.addNode(1, 46.7700, 23.5900);
    graph.addNode(2, 46.7700, 23.5926198);
    graph.addEdge(1, 2, 200.0, 50.0, /*osm_way_id=*/1);
    graph.addEdge(2, 1, 200.0, 50.0, /*osm_way_id=*/1);

    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    // Midblock, right on the street: far from both intersections (~100m each)
    // but essentially on the road.
    const auto onStreet = service.nearestNode(46.7700, 23.5913099);
    REQUIRE(onStreet.has_value());
    CHECK(onStreet->distance_m < 1.0);

    // ~30m off the street, e.g. inside a building set back from the road.
    const auto offStreet = service.nearestNode(46.7702695, 23.5913099);
    REQUIRE(offStreet.has_value());
    CHECK(offStreet->distance_m == doctest::Approx(30.0).epsilon(0.05));
}
