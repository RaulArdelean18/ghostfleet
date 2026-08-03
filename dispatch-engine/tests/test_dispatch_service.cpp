#include <doctest/doctest.h>

#include <algorithm>

#include "dispatch_service.h"
#include "graph.h"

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

    const auto assignments = service.tick();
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
    REQUIRE(service.tick().size() == 1);

    // A second request arrives; the only vehicle is already busy.
    service.addRequest(101, 100);
    CHECK(service.tick().empty());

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

    CHECK(service.tick().empty());
    const auto requests = service.requests();
    REQUIRE(requests.size() == 1);
    CHECK(requests[0].status == DispatchService::RequestStatus::Pending);

    // Still retried, still unmatched, on a later tick.
    CHECK(service.tick().empty());
}

TEST_CASE("re-adding a vehicle makes it idle again, e.g. after a trip completes") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);

    service.addVehicle(1, 1);
    service.addRequest(100, 100);
    REQUIRE(service.tick().size() == 1);

    service.addVehicle(1, 1); // trip complete, vehicle redeployed
    const auto vehicles = service.vehicles();
    REQUIRE(vehicles.size() == 1);
    CHECK(vehicles[0].status == DispatchService::VehicleStatus::Idle);

    service.addRequest(101, 100);
    const auto assignments = service.tick();
    REQUIRE(assignments.size() == 1);
    CHECK(assignments[0].vehicle_id == 1);
    CHECK(assignments[0].request_id == 101);
}

TEST_CASE("tick with no pending requests is a no-op") {
    const Graph graph = buildLinearGraph();
    DispatchService service(graph, /*cell_size_m=*/500.0, /*match_k=*/5);
    service.addVehicle(1, 1);

    CHECK(service.tick().empty());
}
