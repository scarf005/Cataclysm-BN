#include "overmap_walk.h"

#include "engine_client/calculation.h"
#include "mapgen/map_extras.h"
#include "math/line.h"
#include "omdata.h"
#include "overmap.h"
#include "overmapbuffer.h"
#include "type_id.h"

#include <algorithm>
#include <cstddef>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

using nlohmann::json;

namespace {

constexpr auto request_name = "overmap.walk/1";
/// Longer ways stay in the game. The squares that can matter grow with the square of the length.
constexpr auto longest_walk = 8;
/// exp-server has the same limit.
constexpr auto longest_previous = size_t{1} << 16;

/// How far beside a straight way over fields another way could still be as cheap. A field costs 15,
/// and the start and the destination nothing. The cheapest square is a road, which costs 10, or 7
/// on a turn. A way that goes `d` squares aside enters at least `length + 2 * d - 1` squares
/// between its ends, so it is dearer if 7 * (length + 2 * d - 1) > 15 * (length - 1). The server
/// also wants the squares beside the way. A way that first goes `e` squares back, or passes the
/// destination, still has to go aside, so it needs one square less room there.
constexpr auto margin_of(const int length) -> int { return std::max(1, 4 * (length - 1) / 7); }

/// Whether get_travel_path() lets a walker enter the square at the cost of a field and no other.
auto is_plain_field(overmapbuffer& overmaps, const tripoint_abs_omt& p) -> bool {
    return overmaps.seen(p) && is_ot_match("field", overmaps.ter_existing(p), ot_match_type::type)
        && !overmaps.is_marked_dangerous(p) && !overmaps.is_path(p);
}

/// Most extras, such as tall grass, cost a walker nothing.
auto has_free_extra(overmapbuffer& overmaps, const tripoint_abs_omt& p) -> bool {
    const auto extra = overmaps.extra(p);
    return extra.is_null() || !extra.is_valid() || extra->pathing_cost.on_foot == 0;
}

auto json_of(const tripoint_abs_omt& p) -> json { return {p.x(), p.y(), p.z()}; }

auto json_of(const std::vector<tripoint_abs_omt>& way) -> json {
    auto points = json::array();
    for (const auto& p : way) { points.push_back(json_of(p)); }
    return points;
}

auto place_of(const json& at) -> tripoint_abs_omt {
    const auto p = tripoint_abs_omt(at.at(0).get<int>(), at.at(1).get<int>(), at.at(2).get<int>());
    if (json_of(p) != at) { throw std::runtime_error("invalid coordinates of a square"); }
    return p;
}

/// Throws if the answer is not the shortest way between the two ends.
auto read_way(const json& answer, const overmap_walk::choice& walk)
    -> std::vector<tripoint_abs_omt> {
    auto way = std::vector<tripoint_abs_omt>{};
    for (const auto& at : answer.at("route")) { way.push_back(place_of(at)); }
    const auto length = manhattan_dist(walk.start.xy(), walk.destination.xy());
    const auto is_gap = [](const auto& a, const auto& b) {
        return a.z() != b.z() || manhattan_dist(a.xy(), b.xy()) != 1;
    };
    if (std::ssize(way) != length + 1 || way.front() != walk.destination || way.back() != walk.start
        || std::ranges::adjacent_find(way, is_gap) != way.end()) {
        throw std::runtime_error("not the straight way to the destination");
    }
    if (answer.at("confirm").get<bool>() != (way == walk.previous)) {
        throw std::runtime_error("confirm does not match the previous way");
    }
    return way;
}

} // namespace

auto overmap_walk::ask(overmapbuffer& overmaps, const choice& walk)
    -> std::optional<std::vector<tripoint_abs_omt>> {
    const auto& [start, destination, previous] = walk;
    const auto length = manhattan_dist(start.xy(), destination.xy());
    if (calculation::configured_server().port == 0 || start.z() != 0 || destination.z() != 0
        || (start.x() != destination.x() && start.y() != destination.y()) || length < 1
        || length > longest_walk
        || previous.size() > longest_previous
        // A ramp leads to other levels.
        || is_ot_match("bridgehead", overmaps.ter_existing(start), ot_match_type::prefix)) {
        return std::nullopt;
    }
    const auto beside = margin_of(length);
    const auto beyond = beside - 1;
    const auto is_level = start.y() == destination.y();
    const auto margin = is_level ? point(beyond, beside) : point(beside, beyond);
    const auto west = std::min(start.x(), destination.x()) - margin.x;
    const auto east = std::max(start.x(), destination.x()) + margin.x;
    const auto north = std::min(start.y(), destination.y()) - margin.y;
    const auto south = std::max(start.y(), destination.y()) + margin.y;
    auto squares = std::string{};
    for (auto y = north; y <= south; ++y) {
        for (auto x = west; x <= east; ++x) {
            const auto p = tripoint_abs_omt(x, y, 0);
            // The game ignores the extra of the destination, so that it can be chosen.
            const auto plain =
                is_plain_field(overmaps, p) && (p == destination || has_free_extra(overmaps, p));
            // Leaving the start costs nothing, whatever is there.
            if (!plain && p != start) { return std::nullopt; }
            squares += plain ? '.' : '!';
        }
    }
    const auto input = json{
        {"start", json_of(start)},
        {"destination", json_of(destination)},
        {"previous", json_of(previous)},
        {"area",
         {{"west", west}, {"north", north}, {"width", east - west + 1}, {"squares", squares}}},
    };
    auto way = std::optional<std::vector<tripoint_abs_omt>>{};
    calculation::demand(request_name, input, [&](const json& answer) {
        const auto status = answer.at("status").get<std::string>();
        // It says nothing about the way, so get_travel_path() decides.
        if (status == "unsupported") { return; }
        if (status != "selected") {
            throw std::runtime_error("status " + status + " for an open way");
        }
        way = read_way(answer, walk);
    });
    return way;
}
