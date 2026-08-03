#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

#include "graph.h"
#include "grid_index.h"
#include "matching_pipeline.h"

namespace ghostfleet {

// Stateful wrapper around MatchingPipeline: tracks vehicle/request status
// across ticks, which the pipeline itself doesn't do.
class DispatchService {
  public:
    DispatchService(const Graph &graph, double cell_size_m,
                     std::size_t match_k);

    enum class AddResult { Ok, UnknownNode };

    // Upsert: re-adding a vehicle_id marks it idle at the new node.
    AddResult addVehicle(std::uint64_t vehicle_id, std::uint64_t node_id);
    AddResult addRequest(std::uint64_t request_id, std::uint64_t node_id);

    enum class VehicleStatus { Idle, Assigned };
    enum class RequestStatus { Pending, Assigned };

    struct VehicleState {
        std::uint64_t vehicle_id;
        std::uint64_t node_id;
        VehicleStatus status;
        std::uint64_t assigned_request_id = 0; // valid iff status == Assigned
        double eta_s = 0.0;
    };

    struct RequestState {
        std::uint64_t request_id;
        std::uint64_t node_id;
        RequestStatus status;
        std::uint64_t assigned_vehicle_id = 0; // valid iff status == Assigned
        double eta_s = 0.0;
    };

    struct TickAssignment {
        std::uint64_t vehicle_id;
        std::uint64_t request_id;
        double eta_s;
    };

    // Matches pending requests against idle vehicles; unmatched requests retry next tick.
    std::vector<TickAssignment> tick();

    std::vector<VehicleState> vehicles() const;
    std::vector<RequestState> requests() const;

    struct NearestNode {
        std::uint64_t node_id;
        double distance_m;
    };

    // Snaps a map click to the closest road-graph node; nullopt iff the graph has no nodes.
    std::optional<NearestNode> nearestNode(double lat, double lon) const;

  private:
    const Graph &RoadGraph;
    MatchingPipeline Pipeline;
    std::size_t MatchK;
    GridIndex NodeIndex;

    std::unordered_map<std::uint64_t, VehicleState> Vehicles;
    std::unordered_map<std::uint64_t, RequestState> Requests;
};

} // namespace ghostfleet
