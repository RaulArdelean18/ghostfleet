#include "dispatch_service.h"

#include <algorithm>
#include <cmath>

namespace ghostfleet {

namespace {

// Distance in meters from point q to segment [a, b], in the projected local plane.
double pointSegmentDistanceM(std::pair<double, double> q, std::pair<double, double> a,
                              std::pair<double, double> b) {
    const double dx = b.first - a.first;
    const double dy = b.second - a.second;
    const double lengthSq = dx * dx + dy * dy;
    if (lengthSq == 0.0)
        return std::hypot(q.first - a.first, q.second - a.second);

    double t = ((q.first - a.first) * dx + (q.second - a.second) * dy) / lengthSq;
    t = std::clamp(t, 0.0, 1.0);

    const double px = a.first + t * dx;
    const double py = a.second + t * dy;
    return std::hypot(q.first - px, q.second - py);
}

} // namespace

DispatchService::DispatchService(const Graph &graph, double cell_size_m,
                                 std::size_t match_k)
    : RoadGraph(graph), Pipeline(graph, cell_size_m), MatchK(match_k),
      NodeIndex(cell_size_m) {
    for (const auto &[id, node] : graph.nodes())
        NodeIndex.insert(id, node.lat, node.lon);
}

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

std::optional<DispatchService::NearestNode> DispatchService::nearestNode(double lat,
                                                                          double lon) const {
    // Nearby intersections; their incident edges are the segments tested below.
    const auto candidates = NodeIndex.kNearest(lat, lon, /*k=*/8);
    if (candidates.empty())
        return std::nullopt;

    const auto query = GridIndex::project(lat, lon);

    std::uint64_t bestNode = candidates.front().id;
    double bestDistance = candidates.front().distance_m; // fallback: the intersection itself

    for (const auto &candidate : candidates) {
        const auto &fromNode = RoadGraph.node(candidate.id);
        const auto from = GridIndex::project(fromNode.lat, fromNode.lon);

        for (const auto &edge : RoadGraph.neighbors(candidate.id)) {
            const auto &toNode = RoadGraph.node(edge.to);
            const auto to = GridIndex::project(toNode.lat, toNode.lon);

            const double distance = pointSegmentDistanceM(query, from, to);
            if (distance < bestDistance) {
                bestDistance = distance;
                const double distToFrom = std::hypot(query.first - from.first,
                                                      query.second - from.second);
                const double distToTo =
                    std::hypot(query.first - to.first, query.second - to.second);
                bestNode = (distToFrom <= distToTo) ? candidate.id : edge.to;
            }
        }
    }

    return NearestNode{bestNode, bestDistance};
}

} // namespace ghostfleet
