#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <random>
#include <tuple>
#include <vector>

#include "kd_tree.h"

using ghostfleet::KdTree;

namespace {

// Mirrors KdTree's projection (same constants) for exact expected distances.
constexpr double kPi = 3.14159265358979323846;
constexpr double kMetersPerDegLat = 111320.0;
constexpr double kReferenceLatDeg = 46.7712;

double metersPerDegLon() {
    return kMetersPerDegLat * std::cos(kReferenceLatDeg * kPi / 180.0);
}

// (lat, lon) offset from (0, 0) landing exactly east_m/north_m away.
std::pair<double, double> offsetDeg(double east_m, double north_m) {
    return {north_m / kMetersPerDegLat, east_m / metersPerDegLon()};
}

using Point = std::tuple<std::uint64_t, double, double>; // (id, lat, lon)

std::vector<KdTree::Neighbor>
bruteForceKNearest(const std::vector<Point> &points, double qlat, double qlon,
                   std::size_t k) {
    const double qx = qlon * metersPerDegLon();
    const double qy = qlat * kMetersPerDegLat;

    std::vector<KdTree::Neighbor> all;
    for (const auto &[id, lat, lon] : points) {
        const double x = lon * metersPerDegLon();
        const double y = lat * kMetersPerDegLat;
        all.push_back(KdTree::Neighbor{id, std::hypot(x - qx, y - qy)});
    }
    std::sort(all.begin(), all.end(), [](const auto &a, const auto &b) {
        return a.distance_m < b.distance_m;
    });
    if (all.size() > k)
        all.resize(k);
    return all;
}

} // namespace

TEST_CASE("kNearest returns points in ascending order of distance") {
    KdTree index;

    const auto [lat1, lon1] = offsetDeg(10.0, 0.0);
    const auto [lat2, lon2] = offsetDeg(0.0, 20.0);
    const auto [lat3, lon3] = offsetDeg(-30.0, 0.0);
    const auto [lat4, lon4] = offsetDeg(0.0, -1000.0);
    index.insert(1, lat1, lon1);
    index.insert(2, lat2, lon2);
    index.insert(3, lat3, lon3);
    index.insert(4, lat4, lon4);

    const auto result = index.kNearest(0.0, 0.0, 3);

    REQUIRE(result.size() == 3);
    CHECK(result[0].id == 1);
    CHECK(result[0].distance_m == doctest::Approx(10.0));
    CHECK(result[1].id == 2);
    CHECK(result[1].distance_m == doctest::Approx(20.0));
    CHECK(result[2].id == 3);
    CHECK(result[2].distance_m == doctest::Approx(30.0));
}

TEST_CASE("k = 0 returns no neighbors") {
    KdTree index;
    const auto [lat, lon] = offsetDeg(5.0, 5.0);
    index.insert(1, lat, lon);

    CHECK(index.kNearest(0.0, 0.0, 0).empty());
}

TEST_CASE("an empty index returns no neighbors") {
    KdTree index;

    CHECK(index.kNearest(0.0, 0.0, 5).empty());
}

TEST_CASE("k larger than the index size returns every point, still sorted") {
    KdTree index;
    const auto [lat1, lon1] = offsetDeg(10.0, 0.0);
    const auto [lat2, lon2] = offsetDeg(0.0, 20.0);
    index.insert(1, lat1, lon1);
    index.insert(2, lat2, lon2);

    const auto result = index.kNearest(0.0, 0.0, 10);

    REQUIRE(result.size() == 2);
    CHECK(result[0].id == 1);
    CHECK(result[1].id == 2);
}

TEST_CASE("remove excludes a point from future queries") {
    KdTree index;
    const auto [lat1, lon1] = offsetDeg(10.0, 0.0);
    const auto [lat2, lon2] = offsetDeg(0.0, 20.0);
    const auto [lat3, lon3] = offsetDeg(-30.0, 0.0);
    index.insert(1, lat1, lon1);
    index.insert(2, lat2, lon2);
    index.insert(3, lat3, lon3);

    index.remove(2);
    const auto result = index.kNearest(0.0, 0.0, 3);

    REQUIRE(result.size() == 2);
    CHECK(result[0].id == 1);
    CHECK(result[1].id == 3);
    CHECK_FALSE(index.contains(2));
    CHECK(index.size() == 2);
}

TEST_CASE("removing an absent id is a no-op") {
    KdTree index;
    const auto [lat, lon] = offsetDeg(5.0, 5.0);
    index.insert(1, lat, lon);

    index.remove(999);

    CHECK(index.size() == 1);
    CHECK(index.contains(1));
}

TEST_CASE("re-inserting an existing id relocates it instead of duplicating") {
    KdTree index;
    const auto [farLat, farLon] = offsetDeg(0.0, 5000.0);
    const auto [nearLat, nearLon] = offsetDeg(5.0, 0.0);
    index.insert(1, farLat, farLon);
    CHECK(index.size() == 1);

    index.insert(1, nearLat, nearLon);

    CHECK(index.size() == 1);
    const auto result = index.kNearest(0.0, 0.0, 5);
    REQUIRE(result.size() == 1);
    CHECK(result[0].id == 1);
    CHECK(result[0].distance_m == doctest::Approx(5.0));
}

TEST_CASE("contains reflects insert/remove state") {
    KdTree index;
    CHECK_FALSE(index.contains(1));

    const auto [lat, lon] = offsetDeg(1.0, 1.0);
    index.insert(1, lat, lon);
    CHECK(index.contains(1));

    index.remove(1);
    CHECK_FALSE(index.contains(1));
}

TEST_CASE("kNearest matches brute force over many random points and queries") {
    KdTree index;

    std::mt19937 rng(1234);
    std::uniform_real_distribution<double> eastDist(-2000.0, 2000.0);
    std::uniform_real_distribution<double> northDist(-2000.0, 2000.0);

    std::vector<Point> points;
    for (std::uint64_t id = 1; id <= 300; ++id) {
        const auto [lat, lon] = offsetDeg(eastDist(rng), northDist(rng));
        points.emplace_back(id, lat, lon);
        index.insert(id, lat, lon);
    }

    for (int q = 0; q < 20; ++q) {
        const auto [qlat, qlon] = offsetDeg(eastDist(rng), northDist(rng));
        CAPTURE(q);

        const auto expected = bruteForceKNearest(points, qlat, qlon, 7);
        const auto actual = index.kNearest(qlat, qlon, 7);

        REQUIRE(actual.size() == expected.size());
        for (std::size_t i = 0; i < expected.size(); ++i) {
            CAPTURE(i);
            CHECK(actual[i].id == expected[i].id);
            CHECK(actual[i].distance_m ==
                  doctest::Approx(expected[i].distance_m));
        }
    }
}

TEST_CASE("kNearest matches brute force after removals interleaved with "
          "insertions") {
    KdTree index;

    std::mt19937 rng(777);
    std::uniform_real_distribution<double> eastDist(-2000.0, 2000.0);
    std::uniform_real_distribution<double> northDist(-2000.0, 2000.0);

    std::vector<Point> points;
    for (std::uint64_t id = 1; id <= 200; ++id) {
        const auto [lat, lon] = offsetDeg(eastDist(rng), northDist(rng));
        points.emplace_back(id, lat, lon);
        index.insert(id, lat, lon);
    }

    // Remove every third point to force rebuilds over a shrinking, then
    // growing again, point set.
    for (std::uint64_t id = 1; id <= 200; id += 3) {
        index.remove(id);
    }
    points.erase(std::remove_if(points.begin(), points.end(),
                                 [](const Point &p) {
                                     return (std::get<0>(p) - 1) % 3 == 0;
                                 }),
                 points.end());

    for (std::uint64_t id = 201; id <= 220; ++id) {
        const auto [lat, lon] = offsetDeg(eastDist(rng), northDist(rng));
        points.emplace_back(id, lat, lon);
        index.insert(id, lat, lon);
    }

    const auto [qlat, qlon] = offsetDeg(eastDist(rng), northDist(rng));
    const auto expected = bruteForceKNearest(points, qlat, qlon, 7);
    const auto actual = index.kNearest(qlat, qlon, 7);

    REQUIRE(actual.size() == expected.size());
    for (std::size_t i = 0; i < expected.size(); ++i) {
        CAPTURE(i);
        CHECK(actual[i].id == expected[i].id);
        CHECK(actual[i].distance_m == doctest::Approx(expected[i].distance_m));
    }
}
