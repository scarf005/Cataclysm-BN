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
#include "item.h"
#include "json.h"
#include "map/mapbuffer.h"
#include "map/submap.h"
#include "mapgen_constructor.h"
#include "mapgendata.h"
#include "mod_manager.h"
#include "monster_evolution/monster_evolution.h"
#include "npc.h"
#include "options.h"
#include "overmap/overmap.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "regional_settings.h"
#include "rng.h"
#include "text_snippets.h"
#include "translations.h"
#include "utils/enum_conversions.h"
#include "utils/string_utils.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <array>
#include <filesystem>
#include <limits>
#include <locale>
#include <ranges>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace {

/// The maps that this engine makes. Without an answer from exp-server it makes all of them.
auto known = nlohmann::json{};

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

/// Do what exp-server cannot, because it needs the language or the state of the game.
auto apply(mapgen_constructor& m, const nlohmann::json& effect) -> void {
    const auto place = [&](const char* name) {
        const auto at = effect.at(name).get<std::array<int, 2>>();
        return point_omt_ms(at[0], at[1]);
    };
    const auto p = place("at");
    const auto kind = effect.at("effect").get<std::string>();
    if (kind == "sign" || kind == "graffiti") {
        auto& omap = get_overmapbuffer(m.get_bound_dimension());
        const auto* const near = omap.closest_city(project_to<coords::sm>(m.get_abs_omt())).city;
        const auto text = words(effect, near);
        if (kind == "sign") {
            m.set_signage(p, text);
        } else {
            m.set_graffiti(p, text);
        }
    } else if (kind == "computer") {
        add_computer(m, p, effect.at("setup"));
    } else if (kind == "npc") {
        const auto type = string_id<npc_template>(effect.at("class").get<std::string>());
        if (auto* const who = g->find_npc(m.place_npc(p, type))) {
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
    } else if (kind == "note") {
        debugmsg("%s at %s", effect.at("text").get<std::string>(), m.get_abs_omt().to_string());
    } else {
        throw std::runtime_error("unknown effect " + kind);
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
    known = nullptr;
    // Tools that only read the data, such as --check-mods, run without the server.
    if (test_mode && calculation::configured_server().port == 0) { return {}; }
    return std::async(std::launch::async, [content = content_of(mods)] {
        const auto answer = calculation::ask("mapgen.check/1", {{"content", content}});
        if (!answer) { throw std::runtime_error("The world cannot have maps: " + answer.error()); }
        return *answer;
    });
}

auto use(nlohmann::json findings) -> nlohmann::json {
    return std::exchange(known, std::move(findings));
}

auto makes(const std::string& mapgen_id) -> bool {
    if (!known.is_object() || known.at("leaves").contains(mapgen_id)) { return false; }
    const auto& lua = known.at("lua");
    return std::ranges::find(lua, nlohmann::json(mapgen_id)) == lua.end();
}

auto make(mapgen_constructor& m, const square_options& options) -> std::optional<rest> {
    const auto pos = m.get_abs_omt();
    auto& omap = get_overmapbuffer(m.get_bound_dimension());
    auto joins = nlohmann::json::object();
    for (const auto side : all_enum_values<cube_direction>()) {
        if (const auto* const join = omap.join_used_at({pos, side})) {
            joins[io::enum_to_string(side)] = *join;
        }
    }
    auto square = nlohmann::json{
        {"position", {pos.x(), pos.y(), pos.z()}},
        // The caller has seeded the generator, or wants another map each time, such as the map
        // editor.
        {"draw", rng(0, std::numeric_limits<int>::max())},
        {"terrain", omap.ter(pos).id().str()},
        {"around", around(omap, pos)},
        {"joins", std::move(joins)},
        {"density", options.density},
    };
    auto request = nlohmann::json{
        {"content", content_of(world_generator->active_world->info->active_mod_order)},
        {"region", omap.get_settings(pos).id},
        {"options", options_of_world()},
        {"seed", g->get_seed()},
        {"attempt", g->get_map_rerolls()},
        {"dimension", m.get_bound_dimension().str()},
        {"turn", to_turn<int>(options.when)},
        {"clock",
         {{"start", to_turn<int>(calendar::start_of_cataclysm)},
          {"evolution", to_turn<int>(monster_evolution::now())},
          {"season", io::enum_to_string(season_of_year(calendar::turn))},
          {"sunrise", to_turn<int>(sunrise(calendar::turn))},
          {"sunset", to_turn<int>(sunset(calendar::turn))}}},
    };
    auto result = std::optional<rest>{};
    auto is_done = false;
    while (!is_done) {
        const auto special = omap.placement_at(pos);
        if (special) {
            square["special"] = {
                {"id", special->id.str()},
                {"overmap", {special->overmap.x(), special->overmap.y()}},
                {"number", special->number},
            };
            if (special->args) {
                auto args = std::ostringstream{};
                auto jsout = JsonOut(args);
                special->args->serialize(jsout);
                square["special"]["args"] = nlohmann::json::parse(args.str());
            }
        }
        request["squares"] = nlohmann::json::array({square});
        calculation::demand("mapgen.generate/1", request, [&](const nlohmann::json& answer) {
            const auto& made = answer.at("squares").at(0);
            if (made.contains("refused")) {
                debugmsg("exp-server cannot make the map of %s: %s",
                         square.at("terrain").get<std::string>(),
                         made.at("refused").get<std::string>());
                is_done = true;
                return;
            }
            if (!made.at("args").is_null()) {
                auto args = mapgen_arguments{};
                auto stream = std::istringstream(made.at("args").dump());
                auto jsin = JsonIn(stream);
                args.deserialize(jsin);
                // Another square of the special came first, maybe with other arguments.
                if (!omap.claim_mapgen_args(pos, args)) { return; }
            }
            is_done = true;
            const auto corners = std::array{
                point_omt_sm(0, 0), point_omt_sm(1, 0), point_omt_sm(0, 1), point_omt_sm(1, 1)};
            for (const auto i : std::views::iota(size_t{0}, corners.size())) {
                fill(m, corners[i], made.at("submaps").at(i));
            }
            for (const auto& effect : made.at("effects")) { apply(m, effect); }
            for (const auto& fault : made.at("faults")) {
                debugmsg("%s", fault.get<std::string>());
            }
            result = rest{
                .extras = made.at("rest").at("extras").get<bool>(),
                .spawns = made.at("rest").at("spawns").get<bool>(),
            };
        });
    }
    return result;
}

} // namespace mapgen_server
