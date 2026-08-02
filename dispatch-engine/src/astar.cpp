#include "astar.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <tuple>

namespace ghostfleet {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kEarthRadiusM = 6371000.0;
} // namespace

double AStar::travelTime(const Edge &edge) {
    if (edge.speed_kph <= 0.0) return std::numeric_limits<double>::infinity();
    const double speed_mps = edge.speed_kph * 1000.0 / 3600.0;
    return edge.length_m / speed_mps;
}

double AStar::haversineMeters(double lat1, double lon1, double lat2, double lon2) {
    const auto toRadians = [](double deg) { return deg * kPi / 180.0; };
    const double dlat = toRadians(lat2 - lat1);
    const double dlon = toRadians(lon2 - lon1);
    const double a = std::sin(dlat / 2) * std::sin(dlat / 2) +
                      std::cos(toRadians(lat1)) * std::cos(toRadians(lat2)) *
                          std::sin(dlon / 2) * std::sin(dlon / 2);
    const double c = 2 * std::atan2(std::sqrt(a), std::sqrt(1 - a));
    return kEarthRadiusM * c;
}

AStar::AStar(const Graph &graph) : SourceGraph(graph) {
    // Max speed in the graph, so the heuristic stays admissible.
    for (const auto &[id, node] : graph.nodes()) {
        for (const auto &edge : graph.neighbors(id)) {
            MaxSpeedKph = std::max(MaxSpeedKph, edge.speed_kph);
        }
    }
}

double AStar::heuristic(std::uint64_t from, std::uint64_t to) const {
    if (MaxSpeedKph <= 0.0) return 0.0;
    const auto &a = SourceGraph.node(from);
    const auto &b = SourceGraph.node(to);
    const double dist_m = haversineMeters(a.lat, a.lon, b.lat, b.lon);
    const double max_speed_mps = MaxSpeedKph * 1000.0 / 3600.0;
    return dist_m / max_speed_mps;
}

void AStar::run(std::uint64_t source, std::uint64_t target) {
    Distance.clear();
    Parent.clear();
    Source = source;
    Target = target;
    Reached = false;
    TargetDistance = std::numeric_limits<double>::infinity();
    Expanded = 0;

    if (!SourceGraph.hasNode(source) or !SourceGraph.hasNode(target)) return;

    // (f, g, node); g is carried alongside to detect stale entries.
    using tpl = std::tuple<double, double, std::uint64_t>;
    std::priority_queue<tpl, std::vector<tpl>, std::greater<>> open;

    Distance[source] = 0.0;
    open.emplace(heuristic(source, target), 0.0, source);

    while (!open.empty()) {
        const auto [f, g, node] = open.top();
        open.pop();

        const auto settled = Distance.find(node);
        if (settled != Distance.end() and g > settled->second) continue;

        if (node == target) {
            Reached = true;
            TargetDistance = g;
            break;
        }

        ++Expanded;

        for (const auto &edge : SourceGraph.neighbors(node)) {
            const double newDist = g + travelTime(edge);
            const auto existing = Distance.find(edge.to);
            if (existing == Distance.end() or newDist < existing->second) {
                Distance[edge.to] = newDist;
                Parent[edge.to] = node;
                open.emplace(newDist + heuristic(edge.to, target), newDist, edge.to);
            }
        }
    }
}

double AStar::distance() const { return TargetDistance; }

bool AStar::reached() const { return Reached; }

std::vector<std::uint64_t> AStar::path() const {
    if (!Reached) return {};

    std::vector<std::uint64_t> result;
    std::uint64_t current = Target;
    result.push_back(current);
    while (current != Source) {
        const auto parent = Parent.find(current);
        if (parent == Parent.end()) return {};
        current = parent->second;
        result.push_back(current);
    }

    std::reverse(result.begin(), result.end());
    return result;
}

} // namespace ghostfleet
