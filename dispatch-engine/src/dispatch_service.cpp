#include "dispatch_service.h"

namespace ghostfleet {

DispatchService::DispatchService(const Graph &graph, double cell_size_m,
                                 std::size_t match_k)
    : RoadGraph(graph), Pipeline(graph, cell_size_m), MatchK(match_k) {}

DispatchService::AddResult
DispatchService::addVehicle(std::uint64_t vehicle_id, std::uint64_t node_id) {
    if (!RoadGraph.hasNode(node_id))
        return AddResult::UnknownNode;

    Pipeline.addVehicle(vehicle_id, node_id);
    Vehicles[vehicle_id] = VehicleState{vehicle_id, node_id, VehicleStatus::Idle};
    return AddResult::Ok;
}

DispatchService::AddResult
DispatchService::addRequest(std::uint64_t request_id, std::uint64_t node_id) {
    if (!RoadGraph.hasNode(node_id))
        return AddResult::UnknownNode;

    Requests[request_id] = RequestState{request_id, node_id, RequestStatus::Pending};
    return AddResult::Ok;
}

std::vector<DispatchService::TickAssignment> DispatchService::tick() {
    std::vector<MatchingPipeline::Request> pending;
    for (const auto &[id, request] : Requests) {
        if (request.status == RequestStatus::Pending)
            pending.push_back({id, request.node_id});
    }

    std::vector<TickAssignment> results;
    if (pending.empty())
        return results;

    const auto assignments = Pipeline.match(pending, MatchK);
    results.reserve(assignments.size());
    for (const auto &assignment : assignments) {
        auto &vehicle = Vehicles.at(assignment.vehicle_id);
        vehicle.status = VehicleStatus::Assigned;
        vehicle.assigned_request_id = assignment.request_id;
        vehicle.eta_s = assignment.eta_s;

        auto &request = Requests.at(assignment.request_id);
        request.status = RequestStatus::Assigned;
        request.assigned_vehicle_id = assignment.vehicle_id;
        request.eta_s = assignment.eta_s;

        Pipeline.removeVehicle(assignment.vehicle_id); // no longer idle

        results.push_back({assignment.vehicle_id, assignment.request_id, assignment.eta_s});
    }

    return results;
}

std::vector<DispatchService::VehicleState> DispatchService::vehicles() const {
    std::vector<VehicleState> result;
    result.reserve(Vehicles.size());
    for (const auto &[id, vehicle] : Vehicles)
        result.push_back(vehicle);
    return result;
}

std::vector<DispatchService::RequestState> DispatchService::requests() const {
    std::vector<RequestState> result;
    result.reserve(Requests.size());
    for (const auto &[id, request] : Requests)
        result.push_back(request);
    return result;
}

} // namespace ghostfleet
