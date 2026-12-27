#include "overmap_walk.h"

#include "engine_client/calculation.h"
#include "overmap.h"
#include "overmapbuffer.h"
#include "simple_pathfinding.h"
#include "travel_score.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

using nlohmann::json;

namespace {

constexpr auto request_name = "overmap.walk/1";
constexpr auto travel_request_name = "overmap.travel/1";
/// The protocol bounds both the rectangle and the previous route.
constexpr auto limit = 1 << 16;

auto distance(const int a, const int b) -> std::int64_t { return std::abs(std::int64_t{a} - b); }

auto json_of(const tripoint_abs_omt& p) -> json { return {p.x(), p.y(), p.z()}; }

auto json_of(const tripoint_abs_ms& p) -> json { return {p.x(), p.y(), p.z()}; }

auto json_of(const std::vector<tripoint_abs_omt>& way) -> json {
    auto points = json::array();
    for (const auto& p : way) { points.push_back(json_of(p)); }
    return points;
}

auto ms_of(const json& at) -> tripoint_abs_ms {
    if (!at.is_array() || at.size() != 3
        || !std::ranges::all_of(at, [](const json& n) { return n.is_number_integer(); })) {
        throw std::runtime_error("invalid travel target coordinates");
    }
    const auto p = tripoint_abs_ms(at.at(0).get<int>(), at.at(1).get<int>(), at.at(2).get<int>());
    if (json_of(p) != at) { throw std::runtime_error("invalid travel target coordinates"); }
    return p;
}

auto place_of(const json& at) -> tripoint_abs_omt {
    if (!at.is_array() || at.size() != 3
        || !std::ranges::all_of(at, [](const json& n) { return n.is_number_integer(); })) {
        throw std::runtime_error("invalid coordinates of a square");
    }
    const auto p = tripoint_abs_omt(at.at(0).get<int>(), at.at(1).get<int>(), at.at(2).get<int>());
    if (json_of(p) != at) { throw std::runtime_error("invalid coordinates of a square"); }
    return p;
}

/// Weighted routes can take more steps to avoid expensive terrain.
auto read_way(const json& answer, const overmap_walk::choice& walk)
    -> std::vector<tripoint_abs_omt> {
    const auto& route = answer.at("route").get_ref<const json::array_t&>();
    auto way = std::vector<tripoint_abs_omt>{};
    for (const auto& at : route) { way.push_back(place_of(at)); }
    const auto is_gap = [](const auto& a, const auto& b) {
        return a.z() != b.z() || distance(a.x(), b.x()) + distance(a.y(), b.y()) != 1;
    };
    if (way.empty() || way.front() != walk.destination || way.back() != walk.start
        || std::ranges::adjacent_find(way, is_gap) != way.end()) {
        throw std::runtime_error("invalid walking route");
    }
    if (answer.at("confirm").get<bool>() != (way == walk.previous)) {
        throw std::runtime_error("confirm does not match the previous way");
    }
    return way;
}

} // namespace

auto overmap_walk::params_for(const oter_id& destination, const bool on_swimmable_ground)
    -> overmap_path_params {
    auto params = overmap_path_params::for_player();
    if (on_swimmable_ground || is_river_or_lake(destination)) { params.water_cost = 100; }
    return params;
}

auto overmap_walk::ask(overmapbuffer& overmaps, const choice& walk)
    -> std::optional<std::vector<tripoint_abs_omt>> {
    const auto& [start, destination, previous, params] = walk;
    if (calculation::configured_server().port == 0 || start.z() != 0 || destination.z() != 0
        || start == destination || previous.size() > limit) {
        return std::nullopt;
    }
    const auto dx = distance(start.x(), destination.x());
    const auto dy = distance(start.y(), destination.y());
    if (dx > travel_score::radius || dy > travel_score::radius || (dx + 1) * (dy + 1) > limit) {
        return std::nullopt;
    }

    // Leave room for detours on every side. An unresolved edge makes the server defer to us.
    auto padding = std::clamp<std::int64_t>((dx + dy) / 2, 12, 64);
    while ((dx + 1 + 2 * padding) * (dy + 1 + 2 * padding) > limit) { --padding; }
    const auto width = dx + 1 + 2 * padding;
    const auto height = dy + 1 + 2 * padding;
    const auto west = std::min(start.x(), destination.x()) - padding;
    const auto north = std::min(start.y(), destination.y()) - padding;
    if (west < std::numeric_limits<int>::min() || north < std::numeric_limits<int>::min()
        || west + width - 1 > std::numeric_limits<int>::max()
        || north + height - 1 > std::numeric_limits<int>::max()) {
        return std::nullopt;
    }

    const auto score = travel_score{
        .overmaps = overmaps, .params = params, .start = start, .destination = destination};
    // The server never looks up the start, so it cannot notice a ramp there.
    if (score(start).allow_z_change) { return std::nullopt; }
    auto squares = std::string{};
    auto costs = std::vector<std::uint32_t>{};
    squares.reserve(width * height);
    costs.reserve(width * height);
    for (auto y = north; y < north + height; ++y) {
        for (auto x = west; x < west + width; ++x) {
            const auto p = tripoint_abs_omt(static_cast<int>(x), static_cast<int>(y), 0);
            const auto tile = score(p);
            if (tile.node_cost < 0) {
                squares += overmaps.seen(p) ? '#' : '?';
                costs.push_back(0);
            } else if (tile.allow_z_change) {
                squares += '!';
                costs.push_back(0);
            } else {
                squares += '.';
                costs.push_back(tile.node_cost);
            }
        }
    }
    const auto input = json{
        {"start", json_of(start)},
        {"destination", json_of(destination)},
        {"previous", json_of(previous)},
        {"area",
         {{"west", west},
          {"north", north},
          {"width", width},
          {"squares", squares},
          {"costs", costs}}},
    };
    auto way = std::optional<std::vector<tripoint_abs_omt>>{};
    calculation::demand(request_name, input, [&](const json& answer) {
        const auto status = answer.at("status").get<std::string>();
        if (status == "unsupported") { return; }
        if (status == "clear") {
            way.emplace();
            return;
        }
        if (status != "selected") { throw std::runtime_error("unknown status " + status); }
        way = read_way(answer, walk);
    });
    return way;
}

auto overmap_walk::advance_travel(const travel_step& step) -> std::optional<travel_answer> {
    if (calculation::configured_server().port == 0 || step.route.size() > limit) {
        return std::nullopt;
    }
    const auto input = json{
        {"position", json_of(step.position)},
        {"route", json_of(step.route)},
        {"interrupted", step.interrupted},
        {"leg_done", step.leg_done},
    };
    auto out = travel_answer{};
    auto next_route = std::vector<tripoint_abs_omt>{};
    calculation::demand(travel_request_name, input, [&](const json& answer) {
        const auto status = answer.at("status").get<std::string>();
        const auto& route = answer.at("route").get_ref<const json::array_t&>();
        if (route.size() > step.route.size()) {
            throw std::runtime_error("travel route grew");
        }
        next_route.clear();
        next_route.reserve(route.size());
        for (const auto& at : route) { next_route.push_back(place_of(at)); }
        if (status == "target") {
            out.target = ms_of(answer.at("target"));
            out.arrived = false;
        } else if (status == "arrived" || status == "idle") {
            out.target.reset();
            out.arrived = true;
        } else if (status == "interrupted") {
            out.target.reset();
            out.arrived = false;
        } else {
            throw std::runtime_error("unknown travel status " + status);
        }
    });
    step.route = std::move(next_route);
    return out;
}
