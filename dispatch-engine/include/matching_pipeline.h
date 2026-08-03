#pragma once

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "graph.h"
#include "grid_index.h"

namespace ghostfleet {

// Grid k-NN prune -> reversed-Dijkstra ETA -> MCMF -> assignment.
class MatchingPipeline {
  public:
    // cell_size_m tunes the internal vehicle GridIndex.
    MatchingPipeline(const Graph &graph, double cell_size_m);

    // Upsert: relocates `vehicle_id` if already idle elsewhere.
    void addVehicle(std::uint64_t vehicle_id, std::uint64_t node_id);
    void removeVehicle(std::uint64_t vehicle_id);

    struct Request {
        std::uint64_t id;
        std::uint64_t node_id; // pickup location, a road-graph node
    };

    struct Assignment {
        std::uint64_t vehicle_id;
        std::uint64_t request_id;
        double eta_s;
    };

    // Unreachable or unmatched requests/vehicles are simply left out.
    std::vector<Assignment> match(const std::vector<Request> &requests,
                                  std::size_t k);

  private:
    const Graph &RoadGraph;
    GridIndex VehicleIndex;
    std::unordered_map<std::uint64_t, std::uint64_t>
        VehicleNode; // vehicle_id -> node_id
};

} // namespace ghostfleet
