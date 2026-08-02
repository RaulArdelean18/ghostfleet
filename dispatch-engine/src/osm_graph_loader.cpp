#include "osm_graph_loader.h"

#include <pugixml.hpp>

#include <cmath>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace ghostfleet {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEarthRadiusM = 6371000.0;

double toRadians(double deg) { return deg * kPi / 180.0; }

double haversineMeters(double lat1, double lon1, double lat2, double lon2) {
    const double dlat = toRadians(lat2 - lat1);
    const double dlon = toRadians(lon2 - lon1);
    const double a = std::sin(dlat / 2) * std::sin(dlat / 2) +
                      std::cos(toRadians(lat1)) * std::cos(toRadians(lat2)) *
                          std::sin(dlon / 2) * std::sin(dlon / 2);
    const double c = 2 * std::atan2(std::sqrt(a), std::sqrt(1 - a));
    return kEarthRadiusM * c;
}

// Highway classes we don't route vehicles over. Kept as a defensive filter
// even though fetch_osm_extract.sh already excludes most of these
// server-side, so the loader stays correct against other extracts too.
bool isRoutableHighway(const std::string &highway) {
    static const std::unordered_set<std::string> kNonRoutable = {
        "footway", "path",         "steps",         "pedestrian",
        "track",   "bridleway",    "cycleway",      "proposed",
        "construction", "raceway", "corridor",      "elevator",
        "platform", "rest_area",   "services",
    };
    return !highway.empty() and kNonRoutable.find(highway) == kNonRoutable.end();
}

double defaultSpeedKph(const std::string &highway) {
    static const std::unordered_map<std::string, double> kDefaults = {
        {"motorway", 100.0},     {"motorway_link", 60.0},
        {"trunk", 90.0},         {"trunk_link", 50.0},
        {"primary", 70.0},       {"primary_link", 40.0},
        {"secondary", 60.0},     {"secondary_link", 35.0},
        {"tertiary", 50.0},      {"tertiary_link", 30.0},
        {"unclassified", 40.0},  {"residential", 30.0},
        {"living_street", 15.0}, {"service", 20.0},
    };
    auto it = kDefaults.find(highway);
    return it != kDefaults.end() ? it->second : 40.0;
}

// Parses a maxspeed tag value like "50", "50 km/h", "30 mph". Returns
// -1 if it can't be interpreted as a numeric speed (e.g. "walk", "none").
double parseMaxspeedKph(const std::string &value) {
    if (value.empty()) return -1.0;
    std::istringstream iss(value);
    double number = 0.0;
    if (!(iss >> number)) return -1.0;
    std::string unit;
    iss >> unit;
    if (unit == "mph") {
        return number * 1.60934;
    }
    return number;
}

struct RawWay {
    std::uint64_t id = 0;
    std::vector<std::uint64_t> refs;
    std::string highway;
    std::string oneway;
    std::string maxspeed;
};

} // namespace

Graph OsmGraphLoader::loadFromFile(const std::string &path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("OsmGraphLoader: cannot open file: " + path);
    }
    return loadFromStream(file);
}

Graph OsmGraphLoader::loadFromStream(std::istream &input) {
    pugi::xml_document doc;
    const pugi::xml_parse_result result = doc.load(input);
    if (!result) {
        throw std::runtime_error(std::string("OsmGraphLoader: XML parse error: ") +
                                  result.description());
    }

    pugi::xml_node osm = doc.child("osm");

    std::unordered_map<std::uint64_t, std::pair<double, double>> raw_nodes;
    for (auto n : osm.children("node")) {
        const std::uint64_t id = n.attribute("id").as_ullong();
        const double lat = n.attribute("lat").as_double();
        const double lon = n.attribute("lon").as_double();
        raw_nodes.emplace(id, std::make_pair(lat, lon));
    }

    std::vector<RawWay> raw_ways;
    for (auto w : osm.children("way")) {
        RawWay way;
        way.id = w.attribute("id").as_ullong();
        for (auto child : w.children()) {
            const std::string name = child.name();
            if (name == "nd") {
                way.refs.push_back(child.attribute("ref").as_ullong());
            } else if (name == "tag") {
                const std::string key = child.attribute("k").as_string();
                const std::string value = child.attribute("v").as_string();
                if (key == "highway") way.highway = value;
                else if (key == "oneway") way.oneway = value;
                else if (key == "maxspeed") way.maxspeed = value;
            }
        }
        if (!isRoutableHighway(way.highway)) continue;
        if (way.refs.size() < 2) continue;
        raw_ways.push_back(std::move(way));
    }

    // A node becomes a graph vertex if it's shared by 2+ ways (an
    // intersection) or it's the first/last node of a way (a dead end, or
    // where the extract's bounding box cuts a way off). Everything else
    // is an intermediate shape point folded into the length of the edge
    // spanning the vertices on either side of it — otherwise Dijkstra/A*
    // later would pay for thousands of degree-2 "intersections" that
    // aren't real decision points.
    std::unordered_map<std::uint64_t, int> ref_count;
    for (const auto &way : raw_ways) {
        for (auto ref : way.refs) {
            ++ref_count[ref];
        }
    }

    auto isIntersection = [&](std::uint64_t node_id) {
        auto it = ref_count.find(node_id);
        return it != ref_count.end() and it->second >= 2;
    };

    Graph graph;
    auto ensureNodeAdded = [&](std::uint64_t node_id) {
        if (graph.hasNode(node_id)) return;
        auto it = raw_nodes.find(node_id);
        if (it == raw_nodes.end()) {
            throw std::runtime_error(
                "OsmGraphLoader: way references unknown node id " +
                std::to_string(node_id));
        }
        graph.addNode(node_id, it->second.first, it->second.second);
    };

    for (const auto &way : raw_ways) {
        const double speed_kph = [&] {
            const double parsed = parseMaxspeedKph(way.maxspeed);
            return parsed > 0.0 ? parsed : defaultSpeedKph(way.highway);
        }();

        // yes/true/1 => travel only in the way's node order; -1/reverse
        // => only against it. Motorways are implicitly oneway even
        // without an explicit tag, per OSM convention.
        bool oneway_forward_only =
            way.oneway == "yes" or way.oneway == "true" or way.oneway == "1";
        const bool oneway_backward_only =
            way.oneway == "-1" or way.oneway == "reverse";
        if (way.oneway.empty() and
            (way.highway == "motorway" or way.highway == "motorway_link")) {
            oneway_forward_only = true;
        }
        const bool forward = !oneway_backward_only;
        const bool backward = !oneway_forward_only;

        std::uint64_t segment_start = way.refs.front();
        double segment_length = 0.0;

        ensureNodeAdded(way.refs.front());

        for (auto it = way.refs.begin() + 1; it != way.refs.end(); ++it) {
            auto prev = *(it - 1);
            auto curr = *it;
            const auto &[prev_lat, prev_lon] = raw_nodes.at(prev);
            const auto &[curr_lat, curr_lon] = raw_nodes.at(curr);
            segment_length += haversineMeters(prev_lat, prev_lon, curr_lat, curr_lon);

            const bool is_way_end = (it + 1 == way.refs.end());
            if (!is_way_end and !isIntersection(curr)) continue;

            ensureNodeAdded(curr);
            if (forward) {
                graph.addEdge(segment_start, curr, segment_length, speed_kph, way.id);
            }
            if (backward) {
                graph.addEdge(curr, segment_start, segment_length, speed_kph, way.id);
            }
            segment_start = curr;
            segment_length = 0.0;
        }
    }

    return graph;
}

} // namespace ghostfleet
