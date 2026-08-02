#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest/doctest.h>

#include "graph.h"
#include "osm_graph_loader.h"

#include <cmath>
#include <sstream>

using ghostfleet::Graph;
using ghostfleet::OsmGraphLoader;

namespace {

// Independent reimplementation of the loader's haversine math, so tests
// can assert on distances without depending on the production formula.
double haversineMeters(double lat1, double lon1, double lat2, double lon2) {
    constexpr double kPi = 3.14159265358979323846;
    constexpr double kEarthRadiusM = 6371000.0;
    auto rad = [&](double deg) { return deg * kPi / 180.0; };
    const double dlat = rad(lat2 - lat1);
    const double dlon = rad(lon2 - lon1);
    const double a = std::sin(dlat / 2) * std::sin(dlat / 2) +
                      std::cos(rad(lat1)) * std::cos(rad(lat2)) *
                          std::sin(dlon / 2) * std::sin(dlon / 2);
    return kEarthRadiusM * 2 * std::atan2(std::sqrt(a), std::sqrt(1 - a));
}

// A small fixture network:
//  - way 100 (residential, two-way): 1 - 2 - 3 - 4. Node 2 is an
//    intermediate shape point (only ever referenced once, not a way
//    endpoint), so it should be collapsed into the 1<->3 edge.
//  - way 200 (secondary, oneway=yes, maxspeed=45): 3 - 5, and way 201
//    (secondary, oneway=yes): 5 - 6. Node 3 is shared with way 100 and
//    node 5 is shared between ways 200/201, making both intersection
//    vertices.
//  - way 300 (footway): 7 - 8. Not routable, should be dropped entirely.
const char *kFixtureOsm = R"osm(<?xml version="1.0" encoding="UTF-8"?>
<osm version="0.6">
  <node id="1" lat="46.7700" lon="23.6000"/>
  <node id="2" lat="46.7712" lon="23.5995"/>
  <node id="3" lat="46.7705" lon="23.6006"/>
  <node id="4" lat="46.7710" lon="23.6010"/>
  <node id="5" lat="46.7715" lon="23.6015"/>
  <node id="6" lat="46.7720" lon="23.6020"/>
  <node id="7" lat="46.7730" lon="23.6030"/>
  <node id="8" lat="46.7732" lon="23.6033"/>
  <way id="100">
    <nd ref="1"/>
    <nd ref="2"/>
    <nd ref="3"/>
    <nd ref="4"/>
    <tag k="highway" v="residential"/>
  </way>
  <way id="200">
    <nd ref="3"/>
    <nd ref="5"/>
    <tag k="highway" v="secondary"/>
    <tag k="oneway" v="yes"/>
    <tag k="maxspeed" v="45"/>
  </way>
  <way id="201">
    <nd ref="5"/>
    <nd ref="6"/>
    <tag k="highway" v="secondary"/>
    <tag k="oneway" v="yes"/>
  </way>
  <way id="300">
    <nd ref="7"/>
    <nd ref="8"/>
    <tag k="highway" v="footway"/>
  </way>
</osm>
)osm";

Graph loadFixture() {
    std::istringstream input(kFixtureOsm);
    return OsmGraphLoader::loadFromStream(input);
}

const ghostfleet::Edge *findEdge(const Graph &graph, std::uint64_t from, std::uint64_t to) {
    for (const auto &edge : graph.neighbors(from)) {
        if (edge.to == to) return &edge;
    }
    return nullptr;
}

} // namespace

TEST_CASE("intermediate shape points are collapsed, intersections kept") {
    const Graph graph = loadFixture();

    CHECK(graph.nodeCount() == 5);
    CHECK(graph.hasNode(1));
    CHECK_FALSE(graph.hasNode(2)); // shape point, folded into the 1<->3 edge
    CHECK(graph.hasNode(3));
    CHECK(graph.hasNode(4));
    CHECK(graph.hasNode(5));
    CHECK(graph.hasNode(6));
}

TEST_CASE("footways and other non-routable highways are dropped") {
    const Graph graph = loadFixture();

    CHECK_FALSE(graph.hasNode(7));
    CHECK_FALSE(graph.hasNode(8));
}

TEST_CASE("two-way way produces edges in both directions") {
    const Graph graph = loadFixture();

    const ghostfleet::Edge *forward = findEdge(graph, 1, 3);
    const ghostfleet::Edge *reverse = findEdge(graph, 3, 1);
    REQUIRE(forward != nullptr);
    REQUIRE(reverse != nullptr);
    CHECK(forward->length_m == doctest::Approx(reverse->length_m));

    // The 1->3 edge folds in node 2, which is off the straight line
    // between 1 and 3, so the accumulated length must exceed the
    // direct great-circle distance.
    const double direct = haversineMeters(46.7700, 23.6000, 46.7705, 23.6006);
    CHECK(forward->length_m > direct);

    CHECK(findEdge(graph, 3, 4) != nullptr);
    CHECK(findEdge(graph, 4, 3) != nullptr);
}

TEST_CASE("oneway=yes only produces edges in way order") {
    const Graph graph = loadFixture();

    CHECK(findEdge(graph, 3, 5) != nullptr);
    CHECK(findEdge(graph, 5, 6) != nullptr);
    CHECK(findEdge(graph, 5, 3) == nullptr);
    CHECK(findEdge(graph, 6, 5) == nullptr);
    CHECK(graph.neighbors(6).empty());
}

TEST_CASE("speed comes from maxspeed tag when present, else highway default") {
    const Graph graph = loadFixture();

    const ghostfleet::Edge *residential_edge = findEdge(graph, 1, 3);
    REQUIRE(residential_edge != nullptr);
    CHECK(residential_edge->speed_kph == doctest::Approx(30.0)); // no maxspeed tag

    const ghostfleet::Edge *secondary_edge = findEdge(graph, 3, 5);
    REQUIRE(secondary_edge != nullptr);
    CHECK(secondary_edge->speed_kph == doctest::Approx(45.0)); // explicit maxspeed=45
}

TEST_CASE("edges carry the source OSM way id") {
    const Graph graph = loadFixture();

    CHECK(findEdge(graph, 1, 3)->osm_way_id == 100);
    CHECK(findEdge(graph, 3, 5)->osm_way_id == 200);
}

TEST_CASE("total edge count matches the collapsed topology") {
    const Graph graph = loadFixture();

    // way 100: segments 1<->3, 3<->4, two-way => 4 directed edges.
    // way 200: segments 3->5, 5->6, oneway => 2 directed edges.
    CHECK(graph.edgeCount() == 6);
}
