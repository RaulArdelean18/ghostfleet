#include "matching_pipeline.h"

#include <unordered_set>

#include "min_cost_flow.h"
#include "reversed_dijkstra.h"

namespace ghostfleet {

MatchingPipeline::MatchingPipeline(const Graph &graph, double cell_size_m)
    : RoadGraph(graph), VehicleIndex(cell_size_m) {}

void MatchingPipeline::addVehicle(std::uint64_t vehicle_id,
                                  std::uint64_t node_id) {
    const Node &node = RoadGraph.node(node_id);
    VehicleIndex.insert(vehicle_id, node.lat, node.lon);
    VehicleNode[vehicle_id] = node_id;
}

void MatchingPipeline::removeVehicle(std::uint64_t vehicle_id) {
    VehicleIndex.remove(vehicle_id);
    VehicleNode.erase(vehicle_id);
}

namespace {
struct CandidateEdge {
    std::size_t requestIndex;
    std::uint64_t vehicleId;
    double etaS;
};
} // namespace

std::vector<MatchingPipeline::Assignment>
MatchingPipeline::match(const std::vector<Request> &requests, std::size_t k) {
    return match(requests, k, GhostOptions{});
}

std::vector<MatchingPipeline::Assignment>
MatchingPipeline::match(const std::vector<Request> &requests, std::size_t k,
                        GhostOptions ghost_options) {
    std::vector<Assignment> assignments;
    if (requests.empty() or VehicleIndex.size() == 0 or k == 0)
        return assignments;

    ReversedDijkstra eta(RoadGraph);
    std::vector<CandidateEdge> candidateEdges;

    for (std::size_t i = 0; i < requests.size(); ++i) {
        const Request &request = requests[i];
        if (!RoadGraph.hasNode(request.node_id))
            continue;

        const Node &pickup = RoadGraph.node(request.node_id);
        const auto nearest = VehicleIndex.kNearest(pickup.lat, pickup.lon, k);
        if (nearest.empty())
            continue;

        std::unordered_set<std::uint64_t> candidateNodes;
        for (const auto &neighbor : nearest) {
            candidateNodes.insert(VehicleNode.at(neighbor.id));
        }
        eta.run(request.node_id, candidateNodes, candidateNodes.size());

        for (const auto &neighbor : nearest) {
            const std::uint64_t vehicleNode = VehicleNode.at(neighbor.id);
            if (!eta.reached(vehicleNode))
                continue;
            const double etaS = eta.distanceTo(vehicleNode);
            if (request.ghost and etaS > ghost_options.max_eta_s)
                continue;

            candidateEdges.push_back({i, neighbor.id, etaS});
        }
    }

    if (candidateEdges.empty())
        return assignments;

    // 0 = source, 1 = sink, then one node per distinct vehicle/request.
    constexpr std::size_t source = 0, sink = 1;
    std::size_t nextNode = 2;
    std::unordered_map<std::uint64_t, std::size_t> vehicleFlowNode;
    std::unordered_map<std::size_t, std::size_t>
        requestFlowNode; // request index -> flow node

    for (const auto &edge : candidateEdges) {
        if (vehicleFlowNode.find(edge.vehicleId) == vehicleFlowNode.end())
            vehicleFlowNode[edge.vehicleId] = nextNode++;
        if (requestFlowNode.find(edge.requestIndex) == requestFlowNode.end())
            requestFlowNode[edge.requestIndex] = nextNode++;
    }

    MinCostFlow flow(nextNode);
    for (const auto &[vehicleId, node] : vehicleFlowNode)
        flow.addEdge(source, node, 1.0, 0.0);
    for (const auto &[requestIndex, node] : requestFlowNode)
        flow.addEdge(node, sink, 1.0,
                     requests[requestIndex].ghost ? ghost_options.penalty_s : 0.0);

    std::vector<MinCostFlow::EdgeHandle> handles;
    handles.reserve(candidateEdges.size());
    for (const auto &edge : candidateEdges) {
        handles.push_back(flow.addEdge(vehicleFlowNode.at(edge.vehicleId),
                                       requestFlowNode.at(edge.requestIndex),
                                       1.0, edge.etaS));
    }

    flow.run(source, sink);

    for (std::size_t i = 0; i < candidateEdges.size(); ++i) {
        if (flow.flowOn(handles[i]) > 0.5) {
            const auto &edge = candidateEdges[i];
            const Request &request = requests[edge.requestIndex];
            assignments.push_back(
                Assignment{edge.vehicleId, request.id, edge.etaS, request.ghost});
        }
    }

    return assignments;
}

} // namespace ghostfleet
