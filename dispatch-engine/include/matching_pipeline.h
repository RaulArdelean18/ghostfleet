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
        bool ghost = false;    // predicted demand, not a passenger
    };

    struct Assignment {
        std::uint64_t vehicle_id;
        std::uint64_t request_id;
        double eta_s;
        bool ghost = false;
    };

    // Ghosts compete in the same flow network as real requests, but their sink
    // edge carries a fixed penalty. Max-flow-min-cost then serves every real
    // request it can first, and only spare vehicles go to ghosts.
    struct GhostOptions {
        double penalty_s = 3600.0; // must exceed any real-vs-ghost ETA gap
        double max_eta_s = 300.0;  // don't reposition further than this
    };

    // Unreachable or unmatched requests/vehicles are simply left out.
    std::vector<Assignment> match(const std::vector<Request> &requests,
                                  std::size_t k, GhostOptions ghost_options);
    std::vector<Assignment> match(const std::vector<Request> &requests,
                                  std::size_t k);

  private:
    const Graph &RoadGraph;
    GridIndex VehicleIndex;
    std::unordered_map<std::uint64_t, std::uint64_t>
        VehicleNode; // vehicle_id -> node_id
};

} // namespace ghostfleet
