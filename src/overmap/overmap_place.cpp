#include "overmap_place.h"

#include "cached_options.h"
#include "debug.h"
#include "engine_client/calculation.h"
#include "game.h"
#include "game/map_constants.h"
#include "json.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/submap_load_manager.h"
#include "mapgen/mapgen_server.h"
#include "options.h"
#include "overmap.h"
#include "overmap_store.h"
#include "overmapbuffer.h"
#include "rng.h"
#include "utils/enum_conversions.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <array>
#include <limits>
#include <memory>
#include <nlohmann/json.hpp>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <utility>

using nlohmann::json;

namespace {

constexpr auto request_name = "overmap.place/1";
constexpr auto square_count = OMAPX * OMAPY * OVERMAP_LAYERS;
/// Leave room for the other fields of a request, which may have 16 MiB in all.
constexpr auto full_request = size_t{12} * 1024 * 1024;

/// What a placement adds to one overmap.
struct addition {
    overmap* om = nullptr;
    std::vector<std::pair<tripoint_om_omt, oter_id>> tiles = {};
    /// The number of new mapgen arguments, and which of them each tile has.
    int arguments = 0;
    std::vector<std::pair<tripoint_om_omt, int>> owners = {};
    std::vector<overmap_special_id> unique_specials = {};
    std::vector<std::string> faults = {};
    /// The rest, in the format of the save.
    json rest = {};
};

auto place_of(const json& at) -> tripoint {
    if (!at.is_array() || at.size() != 3 || !std::ranges::all_of(at, [](const json& n) {
            return n.is_number_unsigned()
                     ? std::in_range<int>(n.get<json::number_unsigned_t>())
                     : n.is_number_integer() && std::in_range<int>(n.get<json::number_integer_t>());
        })) {
        throw std::runtime_error("invalid tile coordinates");
    }
    return {at.at(0).get<int>(), at.at(1).get<int>(), at.at(2).get<int>()};
}

auto json_of(const tripoint_abs_omt& p) -> json { return {p.x(), p.y(), p.z()}; }

auto read_save(overmap& om, const json& part) -> void {
    auto save = std::istringstream(part.dump());
    om.unserialize(save, request_name);
}

/// Take what the answer says about one overmap. Throws if the engine cannot use it all.
auto read_addition(overmap& om, json change) -> addition {
    const auto& arguments = change.at("arguments");
    if (!arguments.is_number_integer() || arguments < 0 || arguments > square_count) {
        throw std::runtime_error("invalid count of mapgen arguments");
    }
    auto result = addition{
        .om = &om,
        .arguments = arguments.get<int>(),
        .faults = change.at("faults").get<std::vector<std::string>>(),
    };
    for (const auto& tile : change.at("tiles")) {
        const auto p = tripoint_om_omt(place_of(tile.at(0)));
        const auto id = oter_str_id(tile.at(1).get<std::string>());
        if (!overmap::inbounds(p) || !id.is_valid()) {
            throw std::runtime_error("no terrain " + id.str() + " at " + p.to_string());
        }
        result.tiles.emplace_back(p, id.id());
    }
    for (const auto& owner : change.at("mapgen_arg_index")) {
        const auto p = tripoint_om_omt(place_of(owner.at(0)));
        const auto& index = owner.at(1);
        if (!overmap::inbounds(p) || !index.is_number_integer() || index < 0
            || index >= result.arguments) {
            throw std::runtime_error("no mapgen arguments for a tile");
        }
        result.owners.emplace_back(p, index.get<int>());
    }
    for (const auto& name : change.at("unique_specials")) {
        const auto id = overmap_special_id(name.get<std::string>());
        if (!id.is_valid()) { throw std::runtime_error("unknown unique special"); }
        result.unique_specials.push_back(id);
    }
    for (const auto* const name :
         {"position", "tiles", "arguments", "mapgen_arg_index", "unique_specials", "faults"}) {
        change.erase(name);
    }
    // The save reader also accepts complete layers, NPCs and argument storage. None of those
    // may be replaced by an addition, even while checking it on a trial overmap.
    constexpr auto lists = std::array{
        "monster_groups", "overmap_special_placements", "electric_grid_connections",
        "fluid_grid_connections", "joins_used"};
    if (change.size() != lists.size() + 1 || !change.at("connections_out").is_object()
        || !std::ranges::all_of(lists, [&](const auto* key) {
               return change.at(key).is_array();
           })) {
        throw std::runtime_error("unexpected overmap save fields");
    }
    result.rest = change;
    // An overmap that nobody sees shows whether the rest can be read.
    const auto trial = std::make_unique<overmap>(om.pos(), om.get_dimension_id());
    read_save(*trial, change);
    return result;
}

/// The squares that have a map in memory. Some of them may not be in the world yet.
auto squares_in_memory(const dimension_id& dim) -> std::set<tripoint_abs_omt> {
    auto result = std::set<tripoint_abs_omt>{};
    if (auto* const buffer = MAPBUFFER_REGISTRY.find(dim)) {
        buffer->for_each_submap([&](const auto& entry) {
            result.insert(project_to<coords::omt>(entry.first));
        });
    }
    return result;
}

/// An overmap as its save has it, with the places in `mapped` that have a map.
auto in_play(const overmap& om, const std::set<tripoint_abs_omt>& in_memory) -> json {
    auto land = std::ostringstream();
    auto out = JsonOut(land);
    out.start_object();
    om.serialize_land(out);
    out.end_object();
    auto result = json::parse(land.view());
    result["position"] = {om.pos().x(), om.pos().y()};
    const auto* const world = g->get_active_world();
    auto mapped =
        world ? world->made_map_omts(om.get_dimension_id().str(), om.pos()) : std::string{};
    // One bit per OMT, x first, starting at the lowest level and the low bit of each hex digit.
    constexpr auto digits = std::string_view("0123456789abcdef");
    constexpr auto length = square_count / 4;
    static_assert(square_count % 4 == 0);
    if (!mapped.empty()
        && (mapped.size() != length || mapped.find_first_not_of(digits) != std::string::npos)) {
        throw std::runtime_error("invalid map coverage in world.squares");
    }
    for (const auto& p : in_memory) {
        const auto local = project_remain<coords::om>(p);
        if (local.quotient != om.pos()) { continue; }
        const auto& q = local.remainder_tripoint;
        if (!overmap::inbounds(q)) { continue; }
        if (mapped.empty()) { mapped.resize(length, '0'); }
        const auto i = ((q.z() + OVERMAP_DEPTH) * OMAPY + q.y()) * OMAPX + q.x();
        auto& digit = mapped[i / 4];
        digit = digits[digits.find(digit) | (1U << (i % 4))];
    }
    result["mapped"] = std::move(mapped);
    return result;
}

} // namespace

auto overmap_server::options() -> json {
    return {
        {"city_size", get_option<int>("CITY_SIZE")},
        {"city_spacing", get_option<int>("CITY_SPACING")},
        {"specials_density", get_option<float>("SPECIALS_DENSITY")},
        {"specials_spacing", get_option<int>("SPECIALS_SPACING")},
        {"wander_spawns", get_option<bool>("WANDER_SPAWNS")},
        {"circle_distances", trigdist},
    };
}

auto overmapbuffer::place_special(json request, std::vector<overmap*> oms)
    -> std::optional<placed_special> {
    const auto is_search = request["place"].contains("near");
    // An overmap that failed to load is never saved. The save would keep that a unique special
    // exists, or a mission its target, and not the place itself.
    const auto closed = std::erase_if(oms, [](const auto* om) { return om->failed_to_load(); });
    if (oms.empty() || (closed && !is_search)) { return std::nullopt; }
    request["content"] = mapgen_server::content_of(
        world_generator->active_world->info->active_mod_order);
    request["options"] = overmap_server::options();
    request["seed"] = rng_bits();
    request["dimension"] = dimension_id_.str();
    request["unique_specials"] = unique_specials();

    const auto apply = [&](const json& answer) -> std::optional<placed_special> {
        if (answer.at("special").is_null()) { return std::nullopt; }
        auto result = placed_special{
            .special = overmap_special_id(answer.at("special").get<std::string>())};
        if (!result.special.is_valid()
            || (request.contains("special") && request.at("special") != result.special.str())) {
            throw std::runtime_error("unexpected overmap special");
        }
        if (const auto& at = answer.at("at"); !at.is_null()) {
            result.found = tripoint_abs_omt(place_of(at));
        } else if (request.contains("terrain")) {
            return std::nullopt;
        }
        // Read everything before anything changes.
        auto additions = std::vector<addition>{};
        auto unique = std::vector<overmap_special_id>{};
        const auto& changes = answer.at("overmaps");
        if (!changes.is_array() || changes.size() != (is_search ? 1 : oms.size())) {
            throw std::runtime_error("wrong number of overmaps");
        }
        for (const auto& change : changes) {
            const auto& at = change.at("position");
            const auto pos = point_abs_om(at.at(0).get<int>(), at.at(1).get<int>());
            const auto om = std::ranges::find(oms, pos, [](const auto* om) { return om->pos(); });
            if (om == oms.end()
                || !std::ranges::any_of(request.at("overmaps"), [&](const auto& part) {
                       return part.at("position") == at;
                   })) {
                throw std::runtime_error("an overmap that nobody sent");
            }
            if (std::ranges::contains(additions, *om, &addition::om)) {
                throw std::runtime_error("two changes for one overmap");
            }
            auto more = read_addition(**om, change);
            if ((*om)->mapgen_arg_storage.size()
                > static_cast<size_t>(std::numeric_limits<int>::max() - more.arguments)) {
                throw std::runtime_error("too many mapgen arguments");
            }
            for (const auto& [p, _] : more.owners) {
                result.tiles.push_back(project_combine(pos, p));
            }
            for (const auto& id : more.unique_specials) {
                if (!std::ranges::contains(unique, id)) { unique.push_back(id); }
            }
            additions.push_back(std::move(more));
        }
        if (result.found
            && (!std::ranges::contains(result.tiles, *result.found)
                || (request.contains("level") && request.at("level") != result.found->z()))) {
            throw std::runtime_error("target outside the placed special");
        }
        if (!claim_unique_specials(unique)) {
            throw std::runtime_error("another overmap got the same unique special meanwhile");
        }
        for (auto& more : additions) {
            auto& om = *more.om;
            if (om.prepare_store()) {
                overmap_store::set_batch(om, more.tiles);
            } else if (om.store_session) {
                om.pending_tiles.append_range(more.tiles);
            }
            for (const auto& [p, id] : more.tiles) { om.set_local(p, id); }
            const auto first = static_cast<int>(om.mapgen_arg_storage.size());
            om.mapgen_arg_storage.resize(first + more.arguments);
            for (const auto& [p, index] : more.owners) { om.mapgen_args_index[p] = first + index; }
            read_save(om, more.rest);
            fix_mongroups(om);
            for (const auto& fault : more.faults) { debugmsg("%s", fault); }
        }
        return result;
    };

    try {
        const auto in_memory = squares_in_memory(dimension_id_);
        auto size = size_t{0};
        const auto send = [&] {
            const auto answer =
                calculation::get<std::optional<placed_special>>(request_name, request, apply);
            request["overmaps"] = json::array();
            size = 0;
            return answer;
        };
        for (const auto* const om : oms) {
            auto part = in_play(*om, in_memory);
            // Exact places must be applied in one request. Try the closest overmap alone first on
            // a search, then group the remaining ones without adding a part that overfills a batch.
            const auto bytes = is_search ? part.dump().size() : 0;
            if (size && size + bytes > full_request) {
                const auto answer = send();
                if (!answer || *answer) { return answer.value_or(std::nullopt); }
            }
            size += bytes;
            request["overmaps"].push_back(std::move(part));
            if (om == oms.back() || (is_search && om == oms.front())) {
                const auto answer = send();
                if (!answer || *answer) { return answer.value_or(std::nullopt); }
            }
        }
    } catch (const std::exception& error) { calculation::report(request_name, error.what()); }
    return std::nullopt;
}

auto overmapbuffer::place_special_at(const special_spot& spot) -> std::optional<placed_special> {
    // This changes overmaps that a lazy job may be reading. Before any overmap is taken, because
    // the drain runs Lua, which can travel and clear them.
    submap_loader.drain_lazy_loads();
    if (!spot.special.is_valid()) { return std::nullopt; }
    auto request = json::object();
    request["special"] = spot.special.str();
    auto& places = request["place"]["at"]["places"];
    request["place"]["at"]["dir"] = io::enum_to_string(spot.dir);
    auto oms = std::vector<overmap*>{};
    for (const auto& place : spot.places) {
        places.push_back(json_of(place));
        auto* const om = get_om_global(place).om;
        if (!std::ranges::contains(oms, om)) { oms.push_back(om); }
    }
    return place_special(std::move(request), oms);
}

auto overmapbuffer::place_special_near(const special_search& search)
    -> std::optional<placed_special> {
    // Before any overmap is taken, as in place_special_at().
    submap_loader.drain_lazy_loads();
    if (search.special && !search.special->is_valid()) { return std::nullopt; }
    auto request = json::object();
    request["place"]["near"] =
        {{"center", json_of(search.center)},
         {"least", search.min_radius},
         {"most", search.max_radius}};
    if (search.special) { request["special"] = search.special->str(); }
    if (search.terrain) {
        request["terrain"] = {search.terrain->first, io::enum_to_string(search.terrain->second)};
    }
    if (search.level) { request["level"] = *search.level; }
    // A ring of one tile is the smallest one.
    const auto reach = std::max(search.max_radius, 1);
    return place_special(
        std::move(request),
        get_overmaps_near(
            project_to<coords::sm>(search.center.xy()),
            coords::map_squares_per(coords::scale::overmap_terrain)
                / coords::map_squares_per(coords::scale::submap) * reach));
}

auto dimension_preload::operator()() const -> bool { return place(); }
