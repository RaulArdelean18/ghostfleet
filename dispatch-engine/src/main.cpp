#include "httplib.h"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <string>

#include "dispatch_service.h"
#include "graph.h"
#include "osm_graph_loader.h"

using json = nlohmann::json;
using ghostfleet::DispatchService;
using ghostfleet::Graph;
using ghostfleet::OsmGraphLoader;

namespace {

void writeError(httplib::Response &res, int status, const std::string &message) {
    res.status = status;
    res.set_content(json{{"error", message}}.dump(), "application/json");
}

// Writes the HTTP error and returns false if the field is missing/wrong type.
bool requireUint64(const json &body, const std::string &field,
                    httplib::Response &res, std::uint64_t &out) {
    if (!body.contains(field) or !body[field].is_number_unsigned()) {
        writeError(res, 400, "missing or invalid field: " + field);
        return false;
    }
    out = body[field].get<std::uint64_t>();
    return true;
}

std::string vehicleStatusName(DispatchService::VehicleStatus status) {
    switch (status) {
        case DispatchService::VehicleStatus::Idle: return "idle";
        case DispatchService::VehicleStatus::Assigned: return "assigned";
        case DispatchService::VehicleStatus::Boarding: return "boarding";
        case DispatchService::VehicleStatus::OnTrip: return "on_trip";
        case DispatchService::VehicleStatus::Repositioning: return "repositioning";
    }
    return "idle";
}

std::string requestStatusName(DispatchService::RequestStatus status) {
    switch (status) {
        case DispatchService::RequestStatus::Pending: return "pending";
        case DispatchService::RequestStatus::Assigned: return "assigned";
        case DispatchService::RequestStatus::PickedUp: return "picked_up";
    }
    return "pending";
}

json vehicleToJson(const DispatchService::VehicleState &vehicle, const Graph &graph) {
    const auto &node = graph.node(vehicle.node_id);
    json out{{"vehicle_id", vehicle.vehicle_id},
             {"node_id", vehicle.node_id},
             {"lat", node.lat},
             {"lon", node.lon},
             {"status", vehicleStatusName(vehicle.status)}};
    if (vehicle.status != DispatchService::VehicleStatus::Idle) {
        if (vehicle.status == DispatchService::VehicleStatus::Repositioning)
            out["target_node_id"] = vehicle.reposition_node_id;
        else
            out["request_id"] = vehicle.assigned_request_id;
        out["eta_s"] = vehicle.eta_s;
        out["remaining_s"] = vehicle.remaining_s;

        json path = json::array();
        for (const auto nodeId : vehicle.leg_path_node_ids) {
            const auto &pathNode = graph.node(nodeId);
            path.push_back({pathNode.lon, pathNode.lat});
        }
        out["leg_path"] = path;
    }
    return out;
}

json requestToJson(const DispatchService::RequestState &request, const Graph &graph) {
    const auto &node = graph.node(request.node_id);
    const auto &destination = graph.node(request.destination_node_id);
    json out{{"request_id", request.request_id},
             {"node_id", request.node_id},
             {"lat", node.lat},
             {"lon", node.lon},
             {"destination_node_id", request.destination_node_id},
             {"destination_lat", destination.lat},
             {"destination_lon", destination.lon},
             {"distance_m", request.distance_m},
             {"status", requestStatusName(request.status)}};
    if (request.status != DispatchService::RequestStatus::Pending) {
        out["vehicle_id"] = request.assigned_vehicle_id;
        out["eta_s"] = request.eta_s;
    }
    return out;
}

} // namespace

int main() {
    const char *osm_path_env = std::getenv("DISPATCH_ENGINE_OSM_PATH");
    const std::string osm_path = osm_path_env ? osm_path_env : "data/cluj-napoca.osm";

    std::cout << "loading road graph from " << osm_path << "..." << std::endl;
    const Graph graph = OsmGraphLoader::loadFromFile(osm_path);
    std::cout << "loaded " << graph.nodeCount() << " nodes, "
              << graph.edgeCount() << " directed edges" << std::endl;

    DispatchService service(graph, /*cell_size_m=*/200.0, /*match_k=*/10);

    httplib::Server server;

    server.Get("/health", [](const httplib::Request &, httplib::Response &res) {
        res.set_content(R"({"status":"ok","service":"dispatch-engine"})", "application/json");
    });

    server.Post("/vehicle", [&](const httplib::Request &req, httplib::Response &res) {
        json body;
        try {
            body = json::parse(req.body);
        } catch (const json::parse_error &) {
            writeError(res, 400, "invalid JSON body");
            return;
        }

        std::uint64_t vehicle_id = 0, node_id = 0;
        if (!requireUint64(body, "vehicle_id", res, vehicle_id)) return;
        if (!requireUint64(body, "node_id", res, node_id)) return;

        switch (service.addVehicle(vehicle_id, node_id)) {
            case DispatchService::AddResult::UnknownNode:
                writeError(res, 400, "unknown node_id");
                return;
            case DispatchService::AddResult::VehicleBusy:
                writeError(res, 409, "vehicle is currently on a trip");
                return;
            case DispatchService::AddResult::Ok:
                break;
        }

        res.set_content(json{{"vehicle_id", vehicle_id}, {"node_id", node_id}, {"status", "idle"}}.dump(),
                         "application/json");
    });

    server.Post("/request", [&](const httplib::Request &req, httplib::Response &res) {
        json body;
        try {
            body = json::parse(req.body);
        } catch (const json::parse_error &) {
            writeError(res, 400, "invalid JSON body");
            return;
        }

        std::uint64_t request_id = 0, node_id = 0;
        if (!requireUint64(body, "request_id", res, request_id)) return;
        if (!requireUint64(body, "node_id", res, node_id)) return;

        std::optional<std::uint64_t> destination;
        if (body.contains("destination_node_id")) {
            std::uint64_t destination_node_id = 0;
            if (!requireUint64(body, "destination_node_id", res, destination_node_id)) return;
            destination = destination_node_id;
        }

        if (service.addRequest(request_id, node_id, destination) ==
            DispatchService::AddResult::UnknownNode) {
            writeError(res, 400, "unknown node_id or destination_node_id");
            return;
        }

        // Round-trip through requests() so the response matches what tick()/state() will see.
        const auto requests = service.requests();
        const auto match = std::find_if(requests.begin(), requests.end(),
                                        [&](const auto &r) { return r.request_id == request_id; });

        res.set_content(requestToJson(*match, graph).dump(), "application/json");
    });

    server.Delete("/vehicle", [&](const httplib::Request &req, httplib::Response &res) {
        json body;
        try {
            body = json::parse(req.body);
        } catch (const json::parse_error &) {
            writeError(res, 400, "invalid JSON body");
            return;
        }

        std::uint64_t vehicle_id = 0;
        if (!requireUint64(body, "vehicle_id", res, vehicle_id)) return;

        if (service.removeVehicle(vehicle_id) == DispatchService::RemoveResult::NotFound) {
            writeError(res, 404, "unknown vehicle_id");
            return;
        }

        res.set_content(json{{"vehicle_id", vehicle_id}, {"removed", true}}.dump(),
                         "application/json");
    });

    server.Post("/clear", [&](const httplib::Request &, httplib::Response &res) {
        const auto cleared = service.clear();
        res.set_content(json{{"vehicles_removed", cleared.vehicles_removed},
                             {"requests_removed", cleared.requests_removed}}
                             .dump(),
                         "application/json");
    });

    server.Get("/random-node", [&](const httplib::Request &, httplib::Response &res) {
        const auto picked = service.randomNode();
        if (!picked.has_value()) {
            writeError(res, 404, "graph has no nodes");
            return;
        }

        const auto &node = graph.node(*picked);
        res.set_content(json{{"node_id", *picked}, {"lat", node.lat}, {"lon", node.lon}}.dump(),
                         "application/json");
    });

    server.Post("/ghosts", [&](const httplib::Request &req, httplib::Response &res) {
        json body;
        try {
            body = json::parse(req.body);
        } catch (const json::parse_error &) {
            writeError(res, 400, "invalid JSON body");
            return;
        }
        if (!body.contains("node_ids") or !body["node_ids"].is_array()) {
            writeError(res, 400, "missing or invalid field: node_ids");
            return;
        }
        std::vector<std::uint64_t> nodeIds;
        for (const auto &value : body["node_ids"]) {
            if (!value.is_number_unsigned()) {
                writeError(res, 400, "node_ids must be unsigned integers");
                return;
            }
            nodeIds.push_back(value.get<std::uint64_t>());
        }
        const std::size_t kept = service.setGhosts(nodeIds);
        res.set_content(json{{"ghosts", kept}, {"skipped", nodeIds.size() - kept}}.dump(),
                         "application/json");
    });

    // Optional {"elapsed_s": x} advances simulated time instead of wall-clock time.
    server.Post("/tick", [&](const httplib::Request &req, httplib::Response &res) {
        std::optional<double> elapsed;
        if (!req.body.empty()) {
            json body;
            try {
                body = json::parse(req.body);
            } catch (const json::parse_error &) {
                writeError(res, 400, "invalid JSON body");
                return;
            }
            if (body.contains("elapsed_s")) {
                if (!body["elapsed_s"].is_number() or body["elapsed_s"].get<double>() < 0.0) {
                    writeError(res, 400, "elapsed_s must be a non-negative number");
                    return;
                }
                elapsed = body["elapsed_s"].get<double>();
            }
        }
        const auto result = service.tick(elapsed);

        json assignmentsJson = json::array();
        for (const auto &assignment : result.assignments) {
            assignmentsJson.push_back({{"vehicle_id", assignment.vehicle_id},
                                       {"request_id", assignment.request_id},
                                       {"eta_s", assignment.eta_s}});
        }

        json pickupsJson = json::array();
        for (const auto &pickup : result.pickups) {
            pickupsJson.push_back({{"vehicle_id", pickup.vehicle_id},
                                   {"request_id", pickup.request_id},
                                   {"eta_s", pickup.eta_s}});
        }

        json completionsJson = json::array();
        for (const auto &completion : result.completions) {
            completionsJson.push_back({{"vehicle_id", completion.vehicle_id},
                                       {"request_id", completion.request_id},
                                       {"distance_m", completion.distance_m}});
        }

        json repositionsJson = json::array();
        for (const auto &move : result.repositions) {
            repositionsJson.push_back({{"vehicle_id", move.vehicle_id},
                                       {"from_node_id", move.from_node_id},
                                       {"to_node_id", move.to_node_id},
                                       {"eta_s", move.eta_s}});
        }

        res.set_content(json{{"assignments", assignmentsJson},
                             {"pickups", pickupsJson},
                             {"completions", completionsJson},
                             {"repositions", repositionsJson}}
                             .dump(),
                         "application/json");
    });

    server.Get("/nearest-node", [&](const httplib::Request &req, httplib::Response &res) {
        if (!req.has_param("lat") or !req.has_param("lon")) {
            writeError(res, 400, "missing query param: lat and lon are required");
            return;
        }

        double lat = 0.0, lon = 0.0;
        try {
            lat = std::stod(req.get_param_value("lat"));
            lon = std::stod(req.get_param_value("lon"));
        } catch (const std::exception &) {
            writeError(res, 400, "lat and lon must be numbers");
            return;
        }

        const auto nearest = service.nearestNode(lat, lon);
        if (!nearest.has_value()) {
            writeError(res, 404, "graph has no nodes");
            return;
        }

        const auto &node = graph.node(nearest->node_id);
        res.set_content(json{{"node_id", nearest->node_id},
                             {"lat", node.lat},
                             {"lon", node.lon},
                             {"distance_m", nearest->distance_m}}
                             .dump(),
                         "application/json");
    });

    server.Get("/state", [&](const httplib::Request &, httplib::Response &res) {
        json vehiclesJson = json::array();
        for (const auto &vehicle : service.vehicles())
            vehiclesJson.push_back(vehicleToJson(vehicle, graph));

        json requestsJson = json::array();
        for (const auto &request : service.requests())
            requestsJson.push_back(requestToJson(request, graph));

        res.set_content(json{{"vehicles", vehiclesJson}, {"requests", requestsJson}}.dump(),
                         "application/json");
    });

    const char *port_env = std::getenv("DISPATCH_ENGINE_PORT");
    const int port = port_env ? std::atoi(port_env) : 8080;

    std::cout << "dispatch-engine listening on http://0.0.0.0:" << port << std::endl;

    if (!server.listen("0.0.0.0", port)) {
        std::cerr << "failed to bind to port " << port << std::endl;
        return 1;
    }

    return 0;
}
