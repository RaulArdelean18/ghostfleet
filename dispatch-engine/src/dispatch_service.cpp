#include "dispatch_service.h"

#include <algorithm>
#include <cmath>
#include <random>

#include "dijkstra.h"

namespace ghostfleet {

namespace {

constexpr double kEarthRadiusM = 6371000.0;
constexpr double kDegToRad = 3.14159265358979323846 / 180.0;

constexpr double kFallbackSpeedMps = 8.3; // ~30 km/h, for an unreachable destination fallback

constexpr int kDestinationPickAttempts = 20;

constexpr double kBoardingDwellS = 3.0; // pickup dwell before departing; request stays visible until then

constexpr double kMaxDestinationRadiusM = 8000.0; // ~8 km, keeps generated trips in-city
constexpr std::size_t kDestinationPoolCap = 2000;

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

double haversineM(double lat1, double lon1, double lat2, double lon2) {
    const double dLat = (lat2 - lat1) * kDegToRad;
    const double dLon = (lon2 - lon1) * kDegToRad;
    const double a = std::sin(dLat / 2) * std::sin(dLat / 2) +
                      std::cos(lat1 * kDegToRad) * std::cos(lat2 * kDegToRad) *
                          std::sin(dLon / 2) * std::sin(dLon / 2);
    return 2 * kEarthRadiusM * std::asin(std::sqrt(a));
}

// Sums edge length_m along a path (a node id sequence from Dijkstra::pathTo).
double pathDistanceM(const Graph &graph, const std::vector<std::uint64_t> &path) {
    double total = 0.0;
    for (std::size_t i = 0; i + 1 < path.size(); ++i) {
        for (const auto &edge : graph.neighbors(path[i])) {
            if (edge.to == path[i + 1]) {
                total += edge.length_m;
                break;
            }
        }
    }
    return total;
}

} // namespace

DispatchService::DispatchService(const Graph &graph, double cell_size_m,
                                 std::size_t match_k)
    : RoadGraph(graph), Pipeline(graph, cell_size_m), MatchK(match_k),
      NodeIndex(cell_size_m), NodeCount(graph.nodeCount()), Rng(std::random_device{}()) {
    AllNodeIds.reserve(NodeCount);
    for (const auto &[id, node] : graph.nodes()) {
        NodeIndex.insert(id, node.lat, node.lon);
        AllNodeIds.push_back(id);
    }
}

DispatchService::DestinationPick
DispatchService::pickDestination(std::uint64_t pickup_node_id) {
    const Node &origin = RoadGraph.node(pickup_node_id);

    const std::size_t poolCap = std::min(kDestinationPoolCap, NodeCount);
    const auto nearby = NodeIndex.kNearest(origin.lat, origin.lon, poolCap);

    // Ascending by distance, so this is just a prefix of `nearby`.
    std::vector<std::uint64_t> candidates;
    for (const auto &neighbor : nearby) {
        if (neighbor.id == pickup_node_id)
            continue;
        if (neighbor.distance_m > kMaxDestinationRadiusM)
            break;
        candidates.push_back(neighbor.id);
    }
    // Nothing in radius (edge of the loaded map): fall back to the nearest node at all.
    if (candidates.empty()) {
        for (const auto &neighbor : nearby) {
            if (neighbor.id != pickup_node_id) {
                candidates.push_back(neighbor.id);
                break;
            }
        }
    }

    Dijkstra dijkstra(RoadGraph);
    dijkstra.run(pickup_node_id);

    std::uint64_t candidate = pickup_node_id;
    if (!candidates.empty()) {
        std::uniform_int_distribution<std::size_t> dist(0, candidates.size() - 1);
        for (int attempt = 0; attempt < kDestinationPickAttempts; ++attempt) {
            candidate = candidates[dist(Rng)];
            if (dijkstra.reached(candidate)) {
                auto path = dijkstra.pathTo(candidate);
                const double distanceM = pathDistanceM(RoadGraph, path);
                const double etaS = dijkstra.distanceTo(candidate);
                return {candidate, distanceM, etaS, std::move(path)};
            }
        }
    }

    // No reachable candidate: estimate via straight-line distance and a straight two-point path.
    const Node &dest = RoadGraph.node(candidate);
    const double straightLineM = haversineM(origin.lat, origin.lon, dest.lat, dest.lon);
    return {candidate, straightLineM, straightLineM / kFallbackSpeedMps,
            {pickup_node_id, candidate}};
}

DispatchService::AddResult
DispatchService::addVehicle(std::uint64_t vehicle_id, std::uint64_t node_id) {
    if (!RoadGraph.hasNode(node_id))
        return AddResult::UnknownNode;

    std::lock_guard<std::mutex> lock(Mutex);
    const auto existing = Vehicles.find(vehicle_id);
    if (existing != Vehicles.end() and existing->second.status != VehicleStatus::Idle)
        return AddResult::VehicleBusy;

    Pipeline.addVehicle(vehicle_id, node_id);
    Vehicles[vehicle_id] = VehicleState{vehicle_id, node_id, VehicleStatus::Idle};
    return AddResult::Ok;
}

DispatchService::DestinationPick
DispatchService::routeTo(std::uint64_t pickup_node_id, std::uint64_t destination_node_id) {
    Dijkstra dijkstra(RoadGraph);
    dijkstra.run(pickup_node_id, destination_node_id);
    if (dijkstra.reached(destination_node_id)) {
        auto path = dijkstra.pathTo(destination_node_id);
        const double distanceM = pathDistanceM(RoadGraph, path);
        return {destination_node_id, distanceM, dijkstra.distanceTo(destination_node_id),
                std::move(path)};
    }
    const Node &origin = RoadGraph.node(pickup_node_id);
    const Node &dest = RoadGraph.node(destination_node_id);
    const double straightLineM = haversineM(origin.lat, origin.lon, dest.lat, dest.lon);
    return {destination_node_id, straightLineM, straightLineM / kFallbackSpeedMps,
            {pickup_node_id, destination_node_id}};
}

DispatchService::AddResult
DispatchService::addRequest(std::uint64_t request_id, std::uint64_t node_id,
                            std::optional<std::uint64_t> destination_node_id) {
    if (!RoadGraph.hasNode(node_id))
        return AddResult::UnknownNode;
    if (destination_node_id.has_value() and !RoadGraph.hasNode(*destination_node_id))
        return AddResult::UnknownNode;

    std::lock_guard<std::mutex> lock(Mutex);
    const DestinationPick destination = destination_node_id.has_value()
                                            ? routeTo(node_id, *destination_node_id)
                                            : pickDestination(node_id);

    RequestState request{request_id, node_id, RequestStatus::Pending};
    request.destination_node_id = destination.node_id;
    request.distance_m = destination.distance_m;
    request.dropoff_eta_s = destination.eta_s;
    request.destination_path_node_ids = destination.path_node_ids;
    Requests[request_id] = request;
    return AddResult::Ok;
}

std::size_t DispatchService::setGhosts(const std::vector<std::uint64_t> &node_ids) {
    std::lock_guard<std::mutex> lock(Mutex);
    Ghosts.clear();
    for (const auto nodeId : node_ids) {
        if (RoadGraph.hasNode(nodeId))
            Ghosts.push_back(nodeId);
    }
    return Ghosts.size();
}

std::vector<std::uint64_t> DispatchService::openGhosts() const {
    std::unordered_map<std::uint64_t, std::size_t> claimed;
    for (const auto &[id, vehicle] : Vehicles) {
        if (vehicle.status == VehicleStatus::Repositioning)
            ++claimed[vehicle.reposition_node_id];
    }
    std::vector<std::uint64_t> open;
    for (const auto nodeId : Ghosts) {
        auto it = claimed.find(nodeId);
        if (it != claimed.end() and it->second > 0) {
            --it->second;
            continue;
        }
        open.push_back(nodeId);
    }
    return open;
}

DispatchService::RemoveResult DispatchService::removeVehicle(std::uint64_t vehicle_id) {
    std::lock_guard<std::mutex> lock(Mutex);
    const auto it = Vehicles.find(vehicle_id);
    if (it == Vehicles.end())
        return RemoveResult::NotFound;

    if (it->second.status != VehicleStatus::Idle and
        it->second.status != VehicleStatus::Repositioning) {
        // Free its request rather than leaving it assigned to a vehicle that no longer exists.
        const auto reqIt = Requests.find(it->second.assigned_request_id);
        if (reqIt != Requests.end()) {
            reqIt->second.status = RequestStatus::Pending;
            reqIt->second.assigned_vehicle_id = 0;
            reqIt->second.eta_s = 0.0;
        }
    }

    Pipeline.removeVehicle(vehicle_id);
    Vehicles.erase(it);
    return RemoveResult::Ok;
}

DispatchService::ClearResult DispatchService::clear() {
    std::lock_guard<std::mutex> lock(Mutex);
    ClearResult result{Vehicles.size(), Requests.size()};
    for (const auto &[id, vehicle] : Vehicles)
        Pipeline.removeVehicle(id);
    Vehicles.clear();
    Requests.clear();
    Ghosts.clear();
    return result;
}

DispatchService::TickResult DispatchService::tick(std::optional<double> elapsed_s_override) {
    std::lock_guard<std::mutex> lock(Mutex);
    double elapsed_s = 0.0;
    if (elapsed_s_override.has_value()) {
        elapsed_s = *elapsed_s_override;
    } else {
        const auto now = std::chrono::steady_clock::now();
        if (HasTicked)
            elapsed_s = std::chrono::duration<double>(now - LastTickTime).count();
        LastTickTime = now;
        HasTicked = true;
    }

    TickResult result;

    // Advance in-progress trips first, so a vehicle freed up this tick can be re-matched below.
    for (auto &[id, vehicle] : Vehicles) {
        if (vehicle.status == VehicleStatus::Idle)
            continue;

        vehicle.remaining_s -= elapsed_s;
        if (vehicle.remaining_s > 0.0)
            continue;

        if (vehicle.status == VehicleStatus::Repositioning) {
            vehicle.node_id = vehicle.reposition_node_id;
            vehicle.status = VehicleStatus::Idle;
            vehicle.reposition_node_id = 0;
            vehicle.eta_s = 0.0;
            vehicle.remaining_s = 0.0;
            vehicle.leg_path_node_ids.clear();
            Pipeline.addVehicle(vehicle.vehicle_id, vehicle.node_id);
            continue;
        }

        auto &request = Requests.at(vehicle.assigned_request_id);
        if (vehicle.status == VehicleStatus::Assigned) {
            // Arrived at pickup: dwell before departing; request stays Assigned until then.
            vehicle.node_id = request.node_id;
            vehicle.status = VehicleStatus::Boarding;
            vehicle.remaining_s = kBoardingDwellS;
            vehicle.eta_s = kBoardingDwellS;
            vehicle.leg_path_node_ids.clear();
        } else if (vehicle.status == VehicleStatus::Boarding) {
            vehicle.status = VehicleStatus::OnTrip;
            vehicle.remaining_s = request.dropoff_eta_s;
            vehicle.eta_s = request.dropoff_eta_s; // now the current (dropoff) leg's total
            vehicle.leg_path_node_ids = request.destination_path_node_ids;

            request.status = RequestStatus::PickedUp;

            result.pickups.push_back({vehicle.vehicle_id, request.request_id, request.dropoff_eta_s});
        } else { // OnTrip -> arrived at destination
            const std::uint64_t requestId = request.request_id;
            const double distanceM = request.distance_m;

            vehicle.node_id = request.destination_node_id;
            vehicle.status = VehicleStatus::Idle;
            vehicle.assigned_request_id = 0;
            vehicle.eta_s = 0.0;
            vehicle.remaining_s = 0.0;
            vehicle.leg_path_node_ids.clear();
            Pipeline.addVehicle(vehicle.vehicle_id, vehicle.node_id); // idle again

            Requests.erase(requestId);
            result.completions.push_back({vehicle.vehicle_id, requestId, distanceM});
        }
    }

    std::vector<MatchingPipeline::Request> pending;
    for (const auto &[id, request] : Requests) {
        if (request.status == RequestStatus::Pending)
            pending.push_back({id, request.node_id});
    }

    // Oldest first (ids are monotonically assigned by clients), capped so one
    // giant backlog can't stall the whole service behind a single tick.
    if (pending.size() > kMaxMatchBatchPerTick) {
        std::sort(pending.begin(), pending.end(),
                  [](const auto &a, const auto &b) { return a.id < b.id; });
        pending.resize(kMaxMatchBatchPerTick);
    }

    // Ghosts join the same batch; their id is an index into `ghosts`.
    std::vector<std::uint64_t> ghosts = openGhosts();
    if (ghosts.size() > kMaxGhostsPerTick)
        ghosts.resize(kMaxGhostsPerTick);
    for (std::size_t g = 0; g < ghosts.size(); ++g)
        pending.push_back({g, ghosts[g], /*ghost=*/true});

    if (pending.empty())
        return result;

    const auto assignments = Pipeline.match(pending, MatchK);
    result.assignments.reserve(assignments.size());
    for (const auto &assignment : assignments) {
        auto &vehicle = Vehicles.at(assignment.vehicle_id);

        if (assignment.ghost) {
            if (assignment.eta_s <= kGhostCoverEtaS)
                continue; // already there: stays idle, covering the ghost
            const std::uint64_t target = ghosts[assignment.request_id];
            const DestinationPick route = routeTo(vehicle.node_id, target);
            result.repositions.push_back(
                {vehicle.vehicle_id, vehicle.node_id, target, assignment.eta_s});
            vehicle.status = VehicleStatus::Repositioning;
            vehicle.reposition_node_id = target;
            vehicle.eta_s = assignment.eta_s;
            vehicle.remaining_s = assignment.eta_s;
            vehicle.leg_path_node_ids = route.path_node_ids;
            Pipeline.removeVehicle(assignment.vehicle_id); // busy until it arrives
            continue;
        }

        auto &request = Requests.at(assignment.request_id);

        Dijkstra pickupRoute(RoadGraph);
        pickupRoute.run(vehicle.node_id, request.node_id);

        vehicle.status = VehicleStatus::Assigned;
        vehicle.assigned_request_id = assignment.request_id;
        vehicle.eta_s = assignment.eta_s;
        vehicle.remaining_s = assignment.eta_s;
        vehicle.leg_path_node_ids = pickupRoute.reached(request.node_id)
                                        ? pickupRoute.pathTo(request.node_id)
                                        : std::vector<std::uint64_t>{vehicle.node_id, request.node_id};

        request.status = RequestStatus::Assigned;
        request.assigned_vehicle_id = assignment.vehicle_id;
        request.eta_s = assignment.eta_s;

        Pipeline.removeVehicle(assignment.vehicle_id); // no longer idle

        result.assignments.push_back({assignment.vehicle_id, assignment.request_id, assignment.eta_s});
    }

    return result;
}

std::vector<DispatchService::VehicleState> DispatchService::vehicles() const {
    std::lock_guard<std::mutex> lock(Mutex);
    std::vector<VehicleState> result;
    result.reserve(Vehicles.size());
    for (const auto &[id, vehicle] : Vehicles)
        result.push_back(vehicle);
    return result;
}

std::vector<DispatchService::RequestState> DispatchService::requests() const {
    std::lock_guard<std::mutex> lock(Mutex);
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

std::optional<std::uint64_t> DispatchService::randomNode() const {
    std::lock_guard<std::mutex> lock(Mutex);
    if (AllNodeIds.empty())
        return std::nullopt;
    std::uniform_int_distribution<std::size_t> dist(0, AllNodeIds.size() - 1);
    return AllNodeIds[dist(Rng)];
}

} // namespace ghostfleet
