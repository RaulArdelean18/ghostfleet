#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>
#include <random>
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

    enum class AddResult { Ok, UnknownNode, VehicleBusy };

    // Upsert: re-adding an idle vehicle_id relocates it; a busy one (mid-trip) returns VehicleBusy instead.
    AddResult addVehicle(std::uint64_t vehicle_id, std::uint64_t node_id);

    // Without a destination_node_id the service picks a random reachable node.
    AddResult addRequest(std::uint64_t request_id, std::uint64_t node_id,
                         std::optional<std::uint64_t> destination_node_id = std::nullopt);

    // Replaces the set of ghost requests: predicted pickups that spare idle
    // vehicles reposition towards. Unknown nodes are skipped; returns how many
    // were kept. A node may appear more than once (more demand there).
    std::size_t setGhosts(const std::vector<std::uint64_t> &node_ids);

    enum class RemoveResult { Ok, NotFound };

    // Removes vehicle_id outright. If it was mid-trip, its request is freed back to
    // Pending (rather than left dangling) so it can be picked up by another vehicle.
    RemoveResult removeVehicle(std::uint64_t vehicle_id);

    struct ClearResult {
        std::size_t vehicles_removed = 0;
        std::size_t requests_removed = 0;
    };

    // Wipes every vehicle, request and ghost, including trips in progress.
    ClearResult clear();

    // Life cycle once assigned: Assigned (-> pickup) -> Boarding (dwell) -> OnTrip (-> destination) -> Idle.
    // Repositioning: driving empty to a ghost, then Idle there.
    enum class VehicleStatus { Idle, Assigned, Boarding, OnTrip, Repositioning };
    enum class RequestStatus { Pending, Assigned, PickedUp };

    struct VehicleState {
        std::uint64_t vehicle_id;
        std::uint64_t node_id;
        VehicleStatus status;
        std::uint64_t assigned_request_id = 0; // valid iff serving a request
        std::uint64_t reposition_node_id = 0;  // valid iff Repositioning
        double eta_s = 0.0; // total duration of the current leg, set when it starts
        double remaining_s = 0.0; // countdown for the current leg
        std::vector<std::uint64_t> leg_path_node_ids; // current leg's route; empty while idle
    };

    struct RequestState {
        std::uint64_t request_id;
        std::uint64_t node_id; // pickup
        RequestStatus status;
        std::uint64_t assigned_vehicle_id = 0; // valid iff status != Pending
        double eta_s = 0.0;
        std::uint64_t destination_node_id = 0;
        double distance_m = 0.0;   // road-network distance, pickup -> destination
        double dropoff_eta_s = 0.0; // travel time, pickup -> destination
        std::vector<std::uint64_t> destination_path_node_ids; // pickup -> destination route
    };

    struct TickAssignment {
        std::uint64_t vehicle_id;
        std::uint64_t request_id;
        double eta_s;
    };

    // Passenger boarded; vehicle now en route to the destination.
    struct TickPickup {
        std::uint64_t vehicle_id;
        std::uint64_t request_id;
        double eta_s; // dropoff ETA, just started
    };

    // Trip done; the request no longer exists in requests().
    struct TickCompletion {
        std::uint64_t vehicle_id;
        std::uint64_t request_id;
        double distance_m;
    };

    // An idle vehicle sent empty towards a ghost.
    struct TickReposition {
        std::uint64_t vehicle_id;
        std::uint64_t from_node_id;
        std::uint64_t to_node_id;
        double eta_s;
    };

    struct TickResult {
        std::vector<TickAssignment> assignments;
        std::vector<TickPickup> pickups;
        std::vector<TickCompletion> completions;
        std::vector<TickReposition> repositions;
    };

    // Oldest pending requests matched per tick. Bounds how long a tick can hold
    // the service mutex; anything beyond the cap just waits for the next tick.
    static constexpr std::size_t kMaxMatchBatchPerTick = 256;
    static constexpr std::size_t kMaxGhostsPerTick = 256;

    // A ghost this close to an idle vehicle counts as covered: no move needed.
    static constexpr double kGhostCoverEtaS = 60.0;

    // Advances in-progress trips by elapsed_s (wall-clock if not given), then matches pending requests.
    TickResult tick(std::optional<double> elapsed_s = std::nullopt);

    std::vector<VehicleState> vehicles() const;
    std::vector<RequestState> requests() const;

    struct NearestNode {
        std::uint64_t node_id;
        double distance_m;
    };

    // Snaps a map click to the closest road-graph node; nullopt iff the graph has no nodes.
    std::optional<NearestNode> nearestNode(double lat, double lon) const;

    // A uniformly random node from the whole graph, for bulk-placing vehicles/requests
    // without a click point; nullopt iff the graph has no nodes.
    std::optional<std::uint64_t> randomNode() const;

  private:
    struct DestinationPick {
        std::uint64_t node_id;
        double distance_m;
        double eta_s;
        std::vector<std::uint64_t> path_node_ids; // pickup -> destination route
    };

    // Random reachable node within an in-city radius of pickup_node_id; falls back to straight-line estimate.
    DestinationPick pickDestination(std::uint64_t pickup_node_id);

    // Route to a given destination; straight-line estimate if unreachable.
    DestinationPick routeTo(std::uint64_t pickup_node_id, std::uint64_t destination_node_id);

    // Ghosts not already claimed by a vehicle repositioning towards them.
    std::vector<std::uint64_t> openGhosts() const;

    const Graph &RoadGraph;
    MatchingPipeline Pipeline;
    std::size_t MatchK;
    GridIndex NodeIndex;
    std::size_t NodeCount;
    std::vector<std::uint64_t> AllNodeIds; // for randomNode()
    mutable std::mt19937 Rng;

    std::chrono::steady_clock::time_point LastTickTime;
    bool HasTicked = false;

    std::unordered_map<std::uint64_t, VehicleState> Vehicles;
    std::unordered_map<std::uint64_t, RequestState> Requests;
    std::vector<std::uint64_t> Ghosts; // node ids, repeats allowed

    mutable std::mutex Mutex;
};

} // namespace ghostfleet
