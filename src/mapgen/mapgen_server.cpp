#include "mapgen_server.h"

#include "all_enum_values.h"
#include "artifact_enum_traits.h"
#include "calendar.h"
#include "clzones.h"
#include "computer.h"
#include "debug.h"
#include "engine_client/calculation.h"
#include "fluid_grid.h"
#include "game.h"
#include "game/mission.h"
#include "game_client/loading_ui_client.h"
#include "item.h"
#include "json.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/submap.h"
#include "map_extras.h"
#include "mapgen_arguments.h"
#include "mapgen_constructor.h"
#include "mod_manager.h"
#include "monster_evolution/monster_evolution.h"
#include "npc.h"
#include "options.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "overmap/worker_reads.h"
#include "regional_settings.h"
#include "rng.h"
#include "shared_write.h"
#include "text_snippets.h"
#include "translations.h"
#include "utils/enum_conversions.h"
#include "utils/string_utils.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <functional>
#include <limits>
#include <locale>
#include <map>
#include <memory>
#include <mutex>
#include <ranges>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

/// What exp-server found in the data of this world.
auto world_findings = nlohmann::json{};

/// The entry for one ID, or null.
auto finding(const std::string& kind, const std::string& id) -> const nlohmann::json* {
    if (!world_findings.is_object()) { return nullptr; }
    const auto& all = world_findings.at(kind);
    const auto entry = all.find(id);
    return entry != all.end() ? &*entry : nullptr;
}

/// What was wrong with the data in this game so far. Workers make maps too.
auto reported_mutex = std::mutex{};
auto reported = std::set<std::string>{};

/// Whether nobody has read of this cause yet. The same defect comes with many maps.
auto is_new(const std::string& cause) -> bool {
    const auto lock = std::scoped_lock(reported_mutex);
    return reported.insert(cause).second;
}

/// The world options as numbers. Words have no meaning for a map.
auto options_of_world() -> nlohmann::json {
    auto found = nlohmann::json::object();
    for (const auto& [name, option] : world_generator->active_world->info->WORLD_OPTIONS) {
        const auto text = option.getValue(true);
        if (text == "true" || text == "false") {
            found[name] = text == "true" ? 1 : 0;
            continue;
        }
        auto number = 0.0;
        auto stream = std::istringstream(text);
        stream.imbue(std::locale::classic());
        if (stream >> number) { found[name] = number; }
    }
    return found;
}

auto around(overmapbuffer& omap, const tripoint_abs_omt& pos) -> nlohmann::json {
    static const auto sides = std::array<std::pair<const char*, tripoint>, 10>{{
        {"north", tripoint_north},
        {"east", tripoint_east},
        {"south", tripoint_south},
        {"west", tripoint_west},
        {"neast", tripoint_north_east},
        {"seast", tripoint_south_east},
        {"swest", tripoint_south_west},
        {"nwest", tripoint_north_west},
        {"above", tripoint_above},
        {"below", tripoint_below},
    }};
    auto found = nlohmann::json::object();
    for (const auto& [side, offset] : sides) { found[side] = omap.ter(pos + offset).id().str(); }
    return found;
}

/// The words of a sign or of graffiti.
auto words(const nlohmann::json& effect, const city* const near) -> std::string {
    const auto snippet = effect.at("snippet").get<std::string>();
    auto text =
        snippet.empty()
            ? effect.at("text").get<std::string>()
            : SNIPPET.random_from_category(snippet).value_or(translation()).translated();
    if (text.empty()) { return text; }
    text = _(text);
    replace_city_tag(text, near != nullptr ? near->name : "illegible city name");
    replace_name_tags(text);
    return text;
}

auto add_computer(mapgen_constructor& m, const point_omt_ms& p, const nlohmann::json& setup)
    -> void {
    auto stream = std::istringstream(setup.dump());
    auto jsin = JsonIn(stream);
    const auto jo = jsin.get_object();
    jo.allow_omitted_members();
    auto name = translation{};
    auto access_denied = translation{};
    jo.read("name", name);
    jo.read("access_denied", access_denied);
    auto* const cpu = m.add_computer(p, name.translated(), jo.get_int("security", 0));
    if (jo.has_array("options")) {
        for (const JsonObject option : jo.get_array("options")) {
            cpu->add_option(computer_option::from_json(option));
        }
    }
    if (jo.has_array("failures")) {
        for (const JsonObject failure : jo.get_array("failures")) {
            cpu->add_failure(computer_failure::from_json(failure));
        }
    }
    if (!access_denied.empty()) { cpu->set_access_denied_msg(access_denied.translated()); }
}

/// What apply() needs beside the effect.
struct apply_context {
    mission* goal = nullptr;
    /// The city that signs name, looked up before anything is applied.
    const city* near = nullptr;
};

/// Do what exp-server cannot, because it needs the language or the state of the game.
auto apply(mapgen_constructor& m, const nlohmann::json& effect, const apply_context& context)
    -> void {
    const auto place = [&](const char* name) {
        const auto at = effect.at(name).get<std::array<int, 2>>();
        return point_omt_ms(at[0], at[1]);
    };
    const auto p = place("at");
    const auto kind = effect.at("effect").get<std::string>();
    if (kind == "sign" || kind == "graffiti") {
        const auto text = words(effect, context.near);
        if (kind == "sign") {
            m.set_signage(p, text);
        } else {
            m.set_graffiti(p, text);
        }
    } else if (kind == "computer") {
        add_computer(m, p, effect.at("setup"));
    } else if (kind == "npc") {
        const auto type = string_id<npc_template>(effect.at("class").get<std::string>());
        const auto id = m.place_npc(p, type);
        if (context.goal != nullptr && effect.at("target").get<bool>()) {
            context.goal->set_target_npc_id(id);
        }
        if (auto* const who = g->find_npc(id)) {
            for (const auto& trait : effect.at("traits")) {
                who->set_mutation(trait_id(trait.get<std::string>()));
            }
        }
    } else if (kind == "zone") {
        const auto anchor = m.get_abs_omt();
        defer_zone_add(
            effect.at("name").get<std::string>(),
            zone_type_id(effect.at("kind").get<std::string>()),
            faction_id(effect.at("faction").get<std::string>()), false, true,
            project_combine(anchor, p), project_combine(anchor, place("to")));
    } else if (kind == "artifact") {
        const auto& setup = effect.at("setup");
        if (setup.contains("property")) {
            const auto property = setup.at("property").get<std::string>();
            m.spawn_natural_artifact(p, io::string_to_enum<artifact_natural_property>(property));
        } else if (setup.value("natural", false)) {
            m.spawn_natural_artifact(p, ARTPROP_NULL);
        } else {
            m.spawn_artifact(p);
        }
        if (setup.contains("owner")) {
            m.apply_faction_ownership(p, p, faction_id(setup.at("owner").get<std::string>()));
        }
    } else if (kind == "owner") {
        m.apply_faction_ownership(
            p, place("to"), faction_id(effect.at("faction").get<std::string>()));
    } else if (kind == "liquid") {
        const auto type = itype_id(effect.at("kind").get<std::string>());
        const auto charges = effect.at("charges").get<int>();
        const auto added = fluid_grid::seed_liquid_charges_for_mapgen({
            .p = m.get_abs_omt(),
            .liquid_type = type,
            .charges = charges,
            .overmap_buffer = &get_overmapbuffer(m.get_bound_dimension()),
            .map_buffer = &m.get_buffer(),
        });
        if (added <= 0) {
            m.add_item_or_charges(p, item::spawn(type, calendar::start_of_cataclysm, charges));
        }
    } else if (kind == "extra") {
        MapExtras::note_extra(m, string_id<map_extra>(effect.at("id").get<std::string>()));
    } else if (kind == "note") {
        debugmsg("%s at %s", effect.at("text").get<std::string>(), m.get_abs_omt().to_string());
    } else {
        throw std::runtime_error("unknown effect " + kind);
    }
}

const auto corners =
    std::array{point_omt_sm(0, 0), point_omt_sm(1, 0), point_omt_sm(0, 1), point_omt_sm(1, 1)};

/// Read a part of the answer as the engine reads a save.
template <typename T> auto read(const nlohmann::json& value, T& target) -> void {
    auto stream = std::istringstream(value.dump());
    auto jsin = JsonIn(stream);
    if (!jsin.read(target)) {
        throw std::runtime_error("unreadable " + value.dump().substr(0, 80));
    }
}

/// Tell a vehicle of an answer where it is. A save does not say it, and until the square is in the
/// buffer nothing else does.
auto settle(const mapgen_constructor& m, const point_omt_sm& corner, vehicle& veh) -> void {
    veh.abs_sm_pos = project_combine(m.get_abs_omt(), corner);
    veh.set_dimension(m.get_bound_dimension());
    veh.attach();
    veh.refresh_position();
}

/// A new vehicle has the name of its prototype. Any other name could be from a player.
auto translate_name(vehicle& veh, const nlohmann::json& save) -> void {
    if (save.value("name_is_key", false)) { veh.name = _(veh.name); }
}

/// Whether the game uses this square already, and other parts of it know its vehicles.
auto is_in_use(const mapgen_constructor& m, const point_omt_sm& corner) -> bool {
    const auto pos = project_combine(m.get_abs_omt(), corner);
    return m.get_buffer().lookup_submap_in_memory(pos) == m.submap_at_grid(corner);
}

/// The map around the player, if it has this submap.
auto map_with(const mapgen_constructor& m, const point_omt_sm& corner) -> map* {
    auto& here = get_map();
    const auto is_here =
        here.get_bound_dimension() == m.get_bound_dimension()
        && here.inbounds(project_combine(m.get_abs_omt(), corner));
    return is_here ? &here : nullptr;
}

/// Take away a vehicle, and whatever points to it.
auto remove_vehicle(mapgen_constructor& m, const point_omt_sm& corner, vehicle* const veh) -> void {
    if (is_in_use(m, corner)) {
        if (auto* const here = map_with(m, corner)) { return here->destroy_vehicle(veh); }
        m.get_buffer().unregister_vehicle(veh);
    }
    m.destroy_vehicle(veh);
}

auto add_vehicle(mapgen_constructor& m, const point_omt_sm& corner, std::unique_ptr<vehicle> made)
    -> void {
    auto* const veh = made.get();
    auto& sm = *m.submap_at_grid(corner);
    sm.is_uniform = false;
    sm.vehicles.push_back(std::move(made));
    if (!is_in_use(m, corner)) { return; }
    m.get_buffer().register_vehicle(veh);
    if (auto* const here = map_with(m, corner)) {
        here->update_vehicle_list(&sm, m.get_abs_omt().z());
        here->add_vehicle_to_cache(veh);
    }
}

/// Do to a square that is in use what an update asks for. The game may hold pointers to its things,
/// so nothing else is touched.
auto change_places(mapgen_constructor& m, const nlohmann::json& changes) -> void {
    const auto rows = [&](const char* const name, const auto& change) {
        if (!changes.contains(name)) { return; }
        for (const auto& row : changes.at(name)) {
            change(point_omt_ms(row.at(0).get<int>(), row.at(1).get<int>()), row);
        }
    };
    const auto text = [](const nlohmann::json& value) { return value.get<std::string>(); };

    if (changes.contains("gone")) {
        auto gone = std::vector<std::pair<point_omt_sm, vehicle*>>{};
        for (const auto& row : changes.at("gone")) {
            const auto corner = corners.at(row.at(0).get<size_t>());
            const auto& vehicles = m.submap_at_grid(corner)->vehicles;
            gone.emplace_back(corner, vehicles.at(row.at(1).get<size_t>()).get());
        }
        for (const auto& [corner, veh] : gone) { remove_vehicle(m, corner, veh); }
    }
    rows("terrain", [&](const point_omt_ms& p, const nlohmann::json& row) {
        m.ter_set(p, ter_str_id(text(row.at(2))).id());
    });
    rows("furniture", [&](const point_omt_ms& p, const nlohmann::json& row) {
        m.furn_set(p, furn_str_id(text(row.at(2))).id());
    });
    rows("traps", [&](const point_omt_ms& p, const nlohmann::json& row) {
        m.remove_trap(p);
        m.trap_set(p, trap_str_id(text(row.at(2))).id());
    });
    rows("terrain_vars", [&](const point_omt_ms& p, const nlohmann::json& row) {
        read(row.at(2), *m.ter_vars(p));
    });
    rows("furniture_vars", [&](const point_omt_ms& p, const nlohmann::json& row) {
        read(row.at(2), *m.furn_vars(p));
    });
    rows("radiation", [&](const point_omt_ms& p, const nlohmann::json& row) {
        m.set_radiation(p, row.at(2).get<int>());
    });
    rows("fields", [&](const point_omt_ms& p, const nlohmann::json& row) {
        m.remove_all_fields(p);
        const auto [corner, local] = project_remain<coords::sm>(p);
        for (const auto& field : row.at(2)) {
            const auto type = field_type_str_id(text(field.at(0))).id();
            m.add_field(p, type, field.at(1).get<int>(),
                        time_duration::from_turns(field.at(2).get<int>()));
            auto* const made = m.submap_at_grid(corner)->get_field(local).find_field(type);
            if (made != nullptr && field.size() > 3) {
                made->electricity_conducted = field.at(3).value("electricity_conducted", false);
            }
        }
    });
    rows("wiped", [&](const point_omt_ms& p, const nlohmann::json& /*row*/) {
        m.delete_graffiti(p);
    });
    rows("items", [&](const point_omt_ms& p, const nlohmann::json& row) {
        if (row.at(2).get<bool>()) { m.i_clear(p); }
        for (const auto& save : row.at(3)) {
            auto made = detached_ptr<item>{};
            read(save, made);
            m.add_item(p, std::move(made));
        }
    });
    if (changes.contains("vehicles")) {
        for (const auto& row : changes.at("vehicles")) {
            auto made = std::make_unique<vehicle>();
            read(row.at(1), *made);
            const auto corner = corners.at(row.at(0).get<size_t>());
            settle(m, corner, *made);
            translate_name(*made, row.at(1));
            add_vehicle(m, corner, std::move(made));
        }
    }
    if (changes.contains("spawns")) {
        for (const auto& row : changes.at("spawns")) {
            m.add_spawn(
                mtype_id(text(row.at(0))), row.at(1).get<int>(),
                point_omt_ms(row.at(2).get<int>(), row.at(3).get<int>()), row.at(6).get<bool>(),
                row.at(4).get<int>(), row.at(5).get<int>(), text(row.at(7)));
        }
    }
}

/// Read a submap in the form of a save.
auto fill(const mapgen_constructor& m, const point_omt_sm& corner, const nlohmann::json& save)
    -> void {
    auto& sm = *m.submap_at_grid(corner);
    const auto origin = project_to<coords::ms>(project_combine(m.get_abs_omt(), corner));
    const auto load = [&](const std::string& name, const nlohmann::json& value) {
        auto stream = std::istringstream(value.dump());
        auto jsin = JsonIn(stream);
        sm.load(jsin, name, savegame_version, origin, m.get_bound_dimension());
    };
    // A save has the ground first, and the rest may look at it.
    const auto first = std::array{"terrain", "furniture"};
    for (const auto* const name : first) { load(name, save.at(name)); }
    for (const auto& [name, value] : save.items()) {
        if (!std::ranges::contains(first, name)) { load(name, value); }
    }
    for (const auto i : std::views::iota(size_t{0}, sm.vehicles.size())) {
        settle(m, corner, *sm.vehicles[i]);
        translate_name(*sm.vehicles[i], save.at("vehicles").at(i));
    }
}

struct question {
    /// The members of the square beside its place and what is around it.
    nlohmann::json square;
    time_point when;
};

/// Add to a square its place and all that the overmap knows about it.
auto place(overmapbuffer& omap, const tripoint_abs_omt& pos, nlohmann::json& square) -> void {
    auto joins = nlohmann::json::object();
    for (const auto side : all_enum_values<cube_direction>()) {
        if (const auto* const join = omap.join_used_at({pos, side})) {
            joins[io::enum_to_string(side)] = *join;
        }
    }
    square["position"] = {pos.x(), pos.y(), pos.z()};
    square["terrain"] = omap.ter(pos).id().str();
    square["around"] = around(omap, pos);
    square["joins"] = std::move(joins);
    const auto special = omap.placement_at(pos);
    if (!special) { return; }
    square["special"] = {
        {"id", special->id.str()},
        {"overmap", {special->overmap.x(), special->overmap.y()}},
        {"number", special->number},
    };
    if (!special->args) { return; }
    auto args = std::ostringstream{};
    auto jsout = JsonOut(args);
    special->args->serialize(jsout);
    square["special"]["args"] = nlohmann::json::parse(args.str());
}

struct request_options {
    dimension_id dim;
    std::string region;
    time_point when;
};

/// A request without its squares.
auto request_for(const request_options& options) -> nlohmann::json {
    const auto& mods = world_generator->active_world->info->active_mod_order;
    return {
        {"content", mapgen_server::content_of(mods)},
        {"region", options.region},
        {"options", options_of_world()},
        {"seed", g->get_seed()},
        {"attempt", g->get_map_rerolls()},
        {"dimension", options.dim.str()},
        {"turn", to_turn<int>(options.when)},
        {"clock",
         {{"now", to_turn<int>(calendar::turn)},
          {"start", to_turn<int>(calendar::start_of_cataclysm)},
          {"evolution", to_turn<int>(monster_evolution::now())},
          {"season", io::enum_to_string(season_of_year(calendar::turn))},
          {"sunrise", to_turn<int>(sunrise(calendar::turn))},
          {"sunset", to_turn<int>(sunset(calendar::turn))}}},
    };
}

/// Squares that came before make() wanted them.
struct early_squares {
    dimension_id dim;
    time_point when;
    struct entry {
        /// What was asked.
        nlohmann::json square;
        nlohmann::json made;
    };
    std::map<tripoint_abs_omt, entry> entries;
};
/// Workers make maps too.
auto early_mutex = std::mutex{};
auto early = early_squares{};

/// The answers for squares that a worker gave up. The game thread takes each when it makes the
/// square.
struct given_up_square {
    question asked;
    nlohmann::json made;
};
auto given_up = std::map<std::pair<dimension_id, tripoint_abs_omt>, given_up_square>{};

/// Take the answer that a worker had for the same question.
auto take_given_up(const dimension_id& dim, const tripoint_abs_omt& pos, const question& asked)
    -> std::optional<nlohmann::json> {
    const auto lock = std::scoped_lock(early_mutex);
    auto found = given_up.extract({dim, pos});
    if (found.empty() || found.mapped().asked.when != asked.when
        || found.mapped().asked.square != asked.square) {
        return std::nullopt;
    }
    return std::move(found.mapped().made);
}

/// Take a square that came early, if the question would still be the same.
auto take_early(const dimension_id& dim, const tripoint_abs_omt& pos, const question& asked)
    -> std::optional<nlohmann::json> {
    const auto lock = std::scoped_lock(early_mutex);
    if (early.dim != dim || early.when != asked.when) { return std::nullopt; }
    auto found = early.entries.extract(pos);
    if (found.empty()) { return std::nullopt; }
    auto& [square, made] = found.mapped();
    if (square == asked.square) { return std::move(made); }
    // Another square of the special came between and chose for all. exp-server chooses the same
    // each time, but Lua may have chosen something else.
    if (!square.contains("special") || !asked.square.contains("special")) { return std::nullopt; }
    const auto& special = asked.square.at("special");
    if (square.at("special").contains("args") || !special.contains("args") || !made.contains("args")
        || made.at("args") != special.at("args")) {
        return std::nullopt;
    }
    square["special"]["args"] = special.at("args");
    if (square != asked.square) { return std::nullopt; }
    made["args"] = nullptr;
    return std::move(made);
}

/// Whether apply() writes what the whole game shares for this effect.
auto is_shared_write(const nlohmann::json& effect) -> bool {
    const auto kind = effect.at("effect").get<std::string>();
    return kind == "npc" || kind == "artifact" || kind == "liquid";
}

/// Whether apply() looks for the closest city for this effect.
auto names_a_city(const nlohmann::json& effect) -> bool {
    const auto kind = effect.at("effect").get<std::string>();
    return kind == "sign" || kind == "graffiti";
}

/// Whether closest_city() would have to load an overmap of the save, which a worker must not.
auto misses_a_neighbor(overmapbuffer& omap, const tripoint_abs_omt& pos) -> bool {
    const auto own = project_to<coords::om>(pos.xy());
    for (auto dx = -1; dx <= 1; ++dx) {
        for (auto dy = -1; dy <= 1; ++dy) {
            if (omap.is_unloaded_save(own + point_rel_om(dx, dy))) { return true; }
        }
    }
    return false;
}

/// The city that the signs and graffiti of a square name. Looked up once and before anything is
/// applied, so that a worker that has to give the square up leaves nothing behind.
auto city_for_signs(overmapbuffer& omap, const tripoint_abs_omt& pos) -> const city* {
    static constexpr auto reason = "a sign that needs a saved overmap";
    if (is_worker_mapgen() && misses_a_neighbor(omap, pos)) { throw needs_game_thread{reason}; }
    // The game thread can start to fill a neighbor between the check and the read.
    try {
        return omap.closest_city(project_to<coords::sm>(pos)).city;
    } catch (const overmap_not_ready&) { throw needs_game_thread{reason}; }
}

/// Ask for one square and take the answer. Without an answer the game stops. Returns false if
/// exp-server cannot do it, and then nothing has changed.
auto ask(
    mapgen_constructor& m, question asked,
    const std::function<auto(const nlohmann::json& made, const city* near)->void>& take) -> bool {
    static const auto name = std::string("mapgen.generate/1");
    const auto pos = m.get_abs_omt();
    const auto dim = m.get_bound_dimension();
    auto& omap = get_overmapbuffer(dim);
    auto& square = asked.square;
    square["draw"] = mapgen_server::draw();
    auto result = std::optional<bool>{};
    const auto use = [&](const nlohmann::json& made) {
        if (made.contains("refused")) {
            const auto reason = made.at("refused").get<std::string>();
            if (is_new(reason)) {
                debugmsg("exp-server cannot make the map of %s: %s",
                         square.at("terrain").get<std::string>(), reason);
            }
            result = false;
            return;
        }
        // Stop before the arguments are claimed and before anything of the answer is used.
        if (is_worker_mapgen() && made.contains("effects")
            && std::ranges::any_of(made.at("effects"), is_shared_write)) {
            const auto lock = std::scoped_lock(early_mutex);
            given_up.insert_or_assign({dim, pos}, given_up_square{.asked = asked, .made = made});
            throw needs_game_thread{"an effect of the answer"};
        }
        const auto* near = static_cast<const city*>(nullptr);
        if (made.contains("effects") && std::ranges::any_of(made.at("effects"), names_a_city)) {
            near = city_for_signs(omap, pos);
        }
        if (made.contains("args") && !made.at("args").is_null()) {
            auto args = mapgen_arguments{};
            auto stream = std::istringstream(made.at("args").dump());
            auto jsin = JsonIn(stream);
            args.deserialize(jsin);
            // Another square of the special came first, maybe with other arguments.
            if (!omap.claim_mapgen_args(pos, args)) { return; }
        }
        take(made, near);
        if (made.contains("faults")) {
            for (const auto& fault : made.at("faults")) {
                if (is_new(fault.at("cause").get<std::string>())) {
                    debugmsg("%s", fault.at("text").get<std::string>());
                }
            }
        }
        result = true;
    };
    while (!result) {
        place(omap, pos, square);
        auto made = take_given_up(dim, pos, asked);
        if (!made) { made = take_early(dim, pos, asked); }
        if (made) {
            calculation::decode_or_fail(name, *made, use);
            continue;
        }
        auto request = request_for(
            {.dim = dim, .region = omap.get_settings(pos).id, .when = asked.when});
        request["squares"] = nlohmann::json::array({square});
        calculation::demand(name, request, [&](const nlohmann::json& answer) {
            use(answer.at("squares").at(0));
        });
    }
    return *result;
}

/// The places where vehicles from other squares stand.
auto taken_by_others(const mapgen_constructor& m) -> nlohmann::json {
    const auto own = m.get_vehicles();
    auto taken = nlohmann::json::array();
    for (const auto& p : m.points_on_zlevel()) {
        auto* const veh = veh_pointer_or_null(m.veh_at(p));
        if (veh != nullptr && !std::ranges::contains(own, veh)) { taken.push_back({p.x(), p.y()}); }
    }
    return taken;
}

} // namespace

namespace mapgen_server {

auto content_of(const std::vector<mod_id>& mods) -> nlohmann::json {
    auto content = nlohmann::json::array();
    for (const auto& mod : mods) {
        if (!mod.is_valid()) { continue; }
        // The server may run in another folder.
        const auto path = std::filesystem::absolute(mod->path).generic_string();
        content.push_back({{"id", mod.str()}, {"path", path}});
    }
    return content;
}

auto start_check(const std::vector<mod_id>& mods) -> std::future<nlohmann::json> {
    world_findings = nullptr;
    // Tools that only read the data, such as --check-mods, run without the server.
    if (test_mode && calculation::configured_server().port == 0) { return {}; }
    return std::async(std::launch::async, [content = content_of(mods)] {
        const auto answer = calculation::ask("mapgen.check/1", {{"content", content}});
        if (!answer) { throw std::runtime_error("The world cannot have maps: " + answer.error()); }
        return *answer;
    });
}

auto await_check(std::future<nlohmann::json> check) -> nlohmann::json {
    // The thread of the check must not write to the client, so this one does.
    auto notice = game_client::waiting_notice{};
    while (check.wait_for(std::chrono::milliseconds(100)) != std::future_status::ready) {
        notice.refresh();
    }
    return check.get();
}

auto use(const nlohmann::json& findings) -> void {
    for (const auto& reason : findings.at("skipped")) {
        debugmsg("Maps come without a part of the data: %s", reason.get<std::string>());
    }
    for (const auto& terrain : findings.at("without_map")) {
        debugmsg("No mapgen terrain exists for \"%s\".", terrain.get<std::string>());
    }
    world_findings = findings;
    forget_answers();
    const auto lock = std::scoped_lock(reported_mutex);
    reported.clear();
}

auto forget_answers() -> void {
    const auto lock = std::scoped_lock(early_mutex);
    early = {};
    given_up.clear();
}

auto weight_beside_lua(const std::string& terrain) -> int {
    const auto* const weight = finding("beside_lua", terrain);
    return weight != nullptr ? weight->get<int>() : 0;
}

auto params_of(const overmap_special_id& special) -> std::map<std::string, special_param> {
    auto params = std::map<std::string, special_param>{};
    const auto* const found = finding("special_params", special.str());
    if (found == nullptr) { return params; }
    for (const auto& [name, param] : found->items()) {
        params[name] = {
            .type = io::string_to_enum<cata_variant_type>(param.at(0).get<std::string>()),
            .values = param.at(1).get<std::vector<std::string>>(),
        };
    }
    return params;
}

// The caller has seeded the generator, or wants another map each time, such as the map editor.
auto draw() -> int { return rng(0, std::numeric_limits<int>::max()); }

auto ask_ahead(const plan_options& options) -> void {
    // A line with an answer has a limit, and a square with many items takes some 100 kB.
    static constexpr auto most_at_once = size_t{32};
    auto& omap = get_overmapbuffer(options.dim);
    auto by_region = std::map<std::string, std::vector<nlohmann::json>>{};
    for (const auto& planned : options.squares) {
        auto square = nlohmann::json{{"density", planned.density}, {"draw", planned.draw}};
        place(omap, planned.pos, square);
        by_region[omap.get_settings(planned.pos).id].push_back(std::move(square));
    }
    auto made = early_squares{.dim = options.dim, .when = options.when, .entries = {}};
    for (const auto& [region, squares] : by_region) {
        auto request = request_for({.dim = options.dim, .region = region, .when = options.when});
        // The libc++ of the Windows build has no std::views::chunk.
        for (auto rest = std::span(squares); !rest.empty();) {
            const auto part = rest.first(std::min(rest.size(), most_at_once));
            rest = rest.subspan(part.size());
            // A single square gains nothing.
            if (part.size() < 2) { continue; }
            request["squares"] = nlohmann::json(std::vector(part.begin(), part.end()));
            const auto answer = calculation::ask("mapgen.generate/1", request);
            if (!answer) {
                // The answer may be too long for one line. generate() asks for each square alone.
                DebugLog(DL::Warn, DC::MapGen) << "No squares ahead: " << answer.error();
                continue;
            }
            const auto keep = [&](const nlohmann::json& found) {
                for (const auto i : std::views::iota(size_t{0}, part.size())) {
                    const auto& square = part[i];
                    const auto at = square.at("position").get<std::array<int, 3>>();
                    made.entries[tripoint_abs_omt(at[0], at[1], at[2])] = {
                        .square = square,
                        .made = found.at("squares").at(i),
                    };
                }
            };
            calculation::decode_or_fail("mapgen.generate/1", *answer, keep);
        }
    }
    const auto lock = std::scoped_lock(early_mutex);
    early = std::move(made);
}

auto make(mapgen_constructor& m, const square_options& options) -> bool {
    return ask(m, {.square = {{"density", options.density}}, .when = options.when},
               [&](const nlohmann::json& made, const city* const near) {
                   // A new submap is not in the buffer yet.
                   const auto is_kept = [&](const size_t corner) {
                       const auto pos = project_combine(m.get_abs_omt(), corners.at(corner));
                       return m.get_buffer().lookup_submap_in_memory(pos) != nullptr;
                   };
                   if (std::ranges::any_of(std::views::iota(size_t{0}, corners.size()), is_kept)) {
                       DebugLog(DL::Info, DC::MapGen)
                           << "A part of the square " << m.get_abs_omt() << " was there before";
                   }
                   for (const auto i : std::views::iota(size_t{0}, corners.size())) {
                       if (!is_kept(i)) { fill(m, corners[i], made.at("submaps").at(i)); }
                   }
                   for (const auto& effect : made.at("effects")) {
                       const auto at = effect.at("at").get<std::array<size_t, 2>>();
                       if (!is_kept(at[1] / SEEY * 2 + at[0] / SEEX)) {
                           apply(m, effect, {.near = near});
                       }
                   }
               });
}

auto change(mapgen_constructor& m, const change_options& options) -> std::optional<bool> {
    auto base = nlohmann::json::array();
    for (const auto& corner : corners) {
        const auto* const sm = m.submap_at_grid(corner);
        if (sm == nullptr) { return std::nullopt; }
        auto save = std::ostringstream{};
        auto jsout = JsonOut(save);
        jsout.start_object();
        sm->store(jsout);
        jsout.end_object();
        base.push_back(nlohmann::json::parse(save.str()));
    }
    auto square = nlohmann::json{
        {"task", options.task},
        {"base", std::move(base)},
        {"taken", taken_by_others(m)},
    };
    if (options.goal != nullptr) { square["mission"] = options.goal->get_id(); }
    auto is_changed = false;
    const auto is_done =
        ask(m, {.square = std::move(square), .when = options.when},
            [&](const nlohmann::json& made, const city* const near) {
                if (made.value("blocked", false)) { return; }
                change_places(m, made.at("changes"));
                for (const auto& effect : made.at("effects")) {
                    apply(m, effect, {.goal = options.goal, .near = near});
                }
                is_changed = true;
            });
    if (!is_done) { return std::nullopt; }
    return is_changed;
}

} // namespace mapgen_server
