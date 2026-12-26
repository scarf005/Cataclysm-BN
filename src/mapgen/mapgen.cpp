#include "mapgen.h"

#include "../overmap/overmap.h"
#include "../overmap/overmapbuffer.h"
#include "avatar.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catalua.h"
#include "catalua/catalua_mapgen.h"
#include "catalua_hooks.h"
#include "catalua_sol.h"
#include "character_id.h"
#include "clzones.h"
#include "computer.h"
#include "coordinates.h"
#include "debug.h"
#include "enums.h"
#include "fluid_grid.h"
#include "game.h"
#include "game/advanced_inv_listitem.h"
#include "game/mission.h"
#include "int_id.h"
#include "item.h"
#include "item_factory.h"
#include "item_group.h"
#include "itype.h"
#include "json.h"
#include "magic/magic_ter_furn_transform.h"
#include "map/field_type.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map/mapdata.h"
#include "map/submap.h"
#include "map_extras.h"
#include "mapgen_async.h"
#include "mapgen_constructor.h"
#include "mapgen_server.h"
#include "mapgendata.h"
#include "math/point.h"
#include "math/rng_scope.h"
#include "math/tileray.h"
#include "memory_fast.h"
#include "mod_manager.h"
#include "mongroup.h"
#include "npc.h"
#include "numeric_interval.h"
#include "options.h"
#include "overmap/omdata.h"
#include "overmap/overmap_connection.h"
#include "overmap/overmapbuffer_registry.h"
#include "player.h"
#include "point_float.h"
#include "profile.h"
#include "regional_settings.h"
#include "rng.h"
#include "shared_write.h"
#include "text_snippets.h"
#include "thread_pool.h"
#include "to_string_id.h"
#include "translations.h"
#include "trap.h"
#include "type_id.h"
#include "units/units_utility.h"
#include "utils/generic_factory.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"
#include "vehicle/vehicle.h"
#include "vehicle/vehicle_group.h"
#include "vehicle/vehicle_part.h"
#include "vehicle/vpart_position.h"
#include "vehicle/vpart_range.h"
#include "weighted_list.h"

#include <algorithm>
#include <cassert>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <ranges>
#include <set>
#include <unordered_map>

static const mongroup_id GROUP_BREATHER("GROUP_BREATHER");
static const mongroup_id GROUP_BREATHER_HUB("GROUP_BREATHER_HUB");

static const trait_id trait_NPC_STATIC_NPC("NPC_STATIC_NPC");

#define dbg(x) DebugLogFL((x), DC::MapGen)

/// The monster density of the overmap terrain around a square. It is high in the middle of a city.
static auto density_around(overmapbuffer& omap, const tripoint_abs_omt& pos) -> float {
    static constexpr auto radius = 3;
    auto density = 0.0f;
    for (auto x = -radius; x <= radius; ++x) {
        for (auto y = -radius; y <= radius; ++y) {
            density += omap.ter(pos + point_rel_omt(x, y))->get_mondensity();
        }
    }
    return density / 100;
}

auto mapgen_result::is_generated() const -> bool {
    return status == mapgen_result_status::generated;
}

auto mapgen_result::needs_main_thread() const -> bool {
    return status == mapgen_result_status::needs_main_thread;
}

auto mapgen_constructor::generate(
    const tripoint_abs_omt& omt_pos, const time_point& when, const mapgen_generate_options& options)
    -> mapgen_result {
    ZoneScopedN("map_generate");
    ZoneValue(static_cast<uint64_t>(omt_pos.z() + OVERMAP_DEPTH));
    dbg(DL::Info) << "mapgen_constructor::generate( p[" << omt_pos << "], when[" << to_string(when)
                  << "] )";

    abs_offset_ = omt_pos;

    // Use the dimension-specific overmapbuffer so worker threads do not read the
    // active-dimension global (g_active_dimension_id).
    overmapbuffer& omap = get_overmapbuffer(get_bound_dimension());
    const auto lua_generator = mapgen::pick_lua_generator(omap.ter(omt_pos)->get_mapgen_id());
    // Lua runs on the main thread only. The dice of the square make the same choice there.
    if (lua_generator && options.worker_safe) {
        return {.status = mapgen_result_status::needs_main_thread};
    }

    if (!ensure_omt_submaps(when)) { return {}; }

    // The square can still be given up, so its extras wait until it is on the map.
    waiting_extras_.emplace();
    const auto no_longer_waits = on_out_of_scope([this] { waiting_extras_.reset(); });

    if (lua_generator) {
        generate_with(*lua_generator, when);
    } else if (disable_mapgen) {
        fill_new_submaps(t_grass);
    } else {
        ZoneScopedN("generate_remote");
        const auto density = density_around(omap, omt_pos);
        const auto is_made = mapgen_server::make(*this, {.density = density, .when = when});
        if (!is_made) { fill_new_submaps(t_floor); }
    }

    if (!commit_generated_submaps()) { return {}; }

    // Before the hooks, which can look at the extras and add their own. The extras of a map job
    // wait in its outbox, and the main thread records them before it runs the deferred hooks.
    const auto extras = std::move(*waiting_extras_);
    waiting_extras_.reset();
    for (const auto& extra : extras) { MapExtras::note_extra(*this, extra); }

    // Run the Lua on_mapgen_postprocess hook.
    // Main thread: run immediately.  Worker thread: defer (Lua is not thread-safe).
    // The main thread drains deferred hooks after worker mapgen completes.
    {
        ZoneScopedN("generate_postprocess_hooks");
        if (is_pool_worker_thread() || options.defer_postprocess_hooks) {
            push_deferred_mapgen_hook({get_bound_dimension(), omt_pos, when});
        } else {
            // The same seed as a deferred run, so that the path that makes the tile does not
            // matter.
            const auto scope = rng_scope(mapgen_rng_seed({
                .dim = get_bound_dimension(),
                .omt = omt_pos,
                .use = mapgen_rng_use::hooks,
            }));
            cata::run_on_mapgen_postprocess_hooks(
                *DynamicDataLoader::get_instance().lua, *this, omt_pos, when);
        }
    }
    return {.status = mapgen_result_status::generated};
}

auto mapgen_constructor::generate_with(mapgen_function_lua& generator, const time_point& when)
    -> void {
    auto& omap = get_overmapbuffer(get_bound_dimension());
    const auto pos = get_abs_omt();
    const auto terrain_type = omap.ter(pos);
    {
        ZoneScopedN("generate_lua");
        auto dat = mapgendata(pos, *this, when, omap);
        generator.generate(dat);
        resolve_regional_terrain_and_furniture(dat);
    }

    {
        ZoneScopedN("generate_extras");
        const auto& region_extras = omap.get_settings(pos).region_extras;
        const auto extra_it = region_extras.find(terrain_type->get_extras());
        if (extra_it != region_extras.end()) {
            const auto& ex = extra_it->second;
            auto chance = static_cast<int>(
                std::max(ex.chance / get_option<float>("EXTRAS_DENSITY"), 1.0f));
            // This check ensures that map extras that have a base chance of 1 will always spawn
            // regardless of scaling factor, to fix stuff like subways.
            if (ex.chance == 1) { chance = 1; }
            if (chance > 0 && one_in(chance)) {
                const auto* const extra = ex.values.pick();
                if (extra == nullptr) {
                    debugmsg("failed to pick extra for type %s", terrain_type->get_extras());
                } else {
                    MapExtras::apply_function(string_id<map_extra>(*extra), *this);
                }
            }
        }
    }

    ZoneScopedN("generate_static_spawns");
    const auto& spawns = terrain_type->get_static_spawns();
    if (!spawns.group) { return; }

    const auto spawn_density = get_option<float>(
        MonsterGroupManager::is_animal(spawns.group) ? "SPAWN_ANIMAL_DENSITY" : "SPAWN_DENSITY");

    // Apply a multiplier to the number of monsters for really high densities.
    auto odds_after_density = spawns.chance * spawn_density;
    const auto max_odds = 100 - (100 - spawns.chance) / 2.0f;
    auto density_multiplier = 1.0f;
    if (odds_after_density > max_odds) {
        density_multiplier = 1.0f * odds_after_density / max_odds;
        odds_after_density = max_odds;
    }
    const auto spawn_count = roll_remainder(density_multiplier);

    if (!x_in_y(odds_after_density, 100)) { return; }
    auto pop = spawn_count * rng(spawns.population.min, spawns.population.max);
    for (; pop > 0; pop--) {
        std::vector<MonsterGroupResult> spawn_details_vec =
            MonsterGroupManager::GetResultFromGroup(spawns.group, &pop);
        for (MonsterGroupResult& spawn_details : spawn_details_vec) {
            if (!spawn_details.name) { continue; }
            if (const std::optional<point_omt_ms> pt =
                    random_point(*this, [this](const point_omt_ms& n) { return passable(n); })) {
                add_spawn(spawn_details.name, spawn_details.pack_size, *pt);
            }
        }
    }
}

namespace {

using lua_generator_ptr = std::shared_ptr<mapgen_function_lua>;

/// The generators in Lua by overmap terrain, without direction but with the shape of a line.
auto in_lua = std::map<std::string, weighted_int_list<lua_generator_ptr>>{};

/// The IDs of all definitions. exp-server reads the rest of them.
auto terrain_ids = std::set<std::string>{};

auto nested_ids = std::set<std::string>{};
auto update_ids = std::set<std::string>{};

auto load_definition(const JsonObject& jo, const std::vector<std::string>& terrains) -> void {
    jo.allow_omitted_members();
    const auto weight = jo.get_int("weight", 1000);
    if (weight <= 0 || jo.get_bool("disabled", false)) { return; }
    terrain_ids.insert(terrains.begin(), terrains.end());
    if (jo.get_string("method") != "lua") { return; }
    const auto generator = std::make_shared<mapgen_function_lua>(jo.get_string("luamethod"));
    for (const auto& id : terrains) { in_lua[id].add(generator, weight); }
}

/// The IDs that something may ask for.
auto used_ids() -> std::set<std::string> {
    auto used = std::set<std::string>{};
    for (const auto& terrain : overmap_terrains::get_all()) {
        used.insert(terrain.get_mapgen_id());
        used.insert(terrain.id.str());
    }
    for (const auto& extra : MapExtras::mapExtraFactory().get_all()) {
        if (extra.generator_method == map_extra_method::mapgen) { used.insert(extra.generator_id); }
    }
    // Generators in Lua may ask for others.
    return cata::
        run_hooks("on_make_mapgen_factory_list", [&](auto& params) { params["results"] = &used; })
            .get_or("results", used);
}

} // namespace

auto load_mapgen_of_terrain(const JsonObject& jo, const std::string& terrain) -> void {
    load_definition(jo, {terrain});
}

auto load_mapgen(const JsonObject& jo) -> void {
    if (jo.has_member("om_terrain")) {
        auto terrains = std::vector<std::string>{};
        if (jo.has_string("om_terrain")) {
            terrains.push_back(jo.get_string("om_terrain"));
        } else if (const auto list = jo.get_array("om_terrain"); list.test_array()) {
            for (const JsonArray row : list) {
                for (const std::string id : row) { terrains.push_back(id); }
            }
        } else {
            for (const std::string id : list) { terrains.push_back(id); }
        }
        load_definition(jo, terrains);
        return;
    }
    jo.allow_omitted_members();
    if (jo.has_string("nested_mapgen_id")) {
        nested_ids.insert(jo.get_string("nested_mapgen_id"));
    } else if (jo.has_string("update_mapgen_id")) {
        update_ids.insert(jo.get_string("update_mapgen_id"));
    }
}

auto reset_mapgens() -> void {
    in_lua.clear();
    terrain_ids.clear();
    nested_ids.clear();
    update_ids.clear();
}

auto check_mapgen_definitions() -> void {
    const auto used = used_ids();
    for (const auto& id : terrain_ids) {
        if (id != "null" && !used.contains(id)) {
            debugmsg("Mapgen %s is not used by anything!", id);
        }
    }
}

namespace mapgen {

auto pick_lua_generator(const std::string& terrain) -> std::shared_ptr<mapgen_function_lua> {
    const auto found = in_lua.find(terrain);
    if (disable_mapgen || found == in_lua.end()) { return nullptr; }
    const auto& generators = found->second;
    const auto others = mapgen_server::weight_beside_lua(terrain);
    if (rng(1, generators.get_weight() + others) <= others) { return nullptr; }
    return *generators.pick();
}

auto uniform_terrain(const oter_id& terrain) -> std::optional<ter_id> {
    static const auto rock = oter_id("empty_rock");
    static const auto air = oter_id("open_air");
    if (terrain == air) { return t_open_air; }
    if (terrain == rock) { return t_rock; }
    return std::nullopt;
}

auto plan(const dimension_id& dim, const std::vector<tripoint_abs_omt>& places) -> void {
    if (disable_mapgen) { return; }
    auto& omap = get_overmapbuffer(dim);
    auto squares = std::vector<mapgen_server::planned_square>{};
    for (const auto& pos : places) {
        // The same dice in the same order as in generate(), or the answer would not fit.
        const auto scope = rng_scope(
            mapgen_rng_seed({.dim = dim, .omt = pos, .use = mapgen_rng_use::generate}));
        const auto terrain = omap.ter(pos);
        if (uniform_terrain(terrain) || pick_lua_generator(terrain->get_mapgen_id())) { continue; }
        squares.push_back({
            .pos = pos,
            .density = density_around(omap, pos),
            .draw = mapgen_server::draw(),
        });
    }
    mapgen_server::ask_ahead({.dim = dim, .squares = squares, .when = calendar::turn});
}

auto generate_in(mapgendata& dat, const std::string& name) -> void {
    if (const auto generator = pick_lua_generator(name)) {
        generator->generate(dat);
        return;
    }
    mapgen_server::change(dat.m, {.task = {{"map", {{"id", name}}}}, .when = dat.when()});
}

auto nest_in(mapgendata& dat, const std::string& name, const point_rel_ms& corner) -> void {
    const auto task = nlohmann::json{{"nest", {{"id", name}, {"at", {corner.x(), corner.y()}}}}};
    mapgen_server::change(dat.m, {.task = task, .when = dat.when()});
}

auto has_update_id(const mapgen_id& id) -> bool { return update_ids.contains(id); }

auto all_nested_ids() -> const std::set<std::string>& { return nested_ids; }

auto run_update(const update_options& options) -> bool {
    if (options.pos == overmap::invalid_tripoint) {
        debugmsg("Mapgen update function called with overmap::invalid_tripoint");
        return false;
    }
    auto m = mapgen_constructor(MAPBUFFER_REGISTRY.get(g_active_dimension_id));
    m.load(options.pos);
    const auto changed = mapgen_server::change(
        m,
        {.task = {{"update", {{"id", options.id}, {"verify", options.verify}}}},
         .goal = options.goal,
         .when = calendar::start_of_cataclysm});
    return changed.value_or(false);
}

} // namespace mapgen

void map::place_spawns(
    const mongroup_id& group, const int chance, const tripoint_bub_ms& p1,
    const tripoint_bub_ms& p2, const float density, const bool individual, const bool friendly,
    const std::string& name, const int mission_id) {
    const auto abs_pos = get_avatar().abs_pos();
    if (!group.is_valid()) {
        const tripoint_abs_omt omt = project_to<coords::omt>(abs_pos);
        const oter_id& oid = get_overmapbuffer(bound_dimension_).ter(omt);
        debugmsg("place_spawns: invalid mongroup '%s', om_terrain = '%s' (%s)", group.c_str(),
                 oid.id().c_str(), oid->get_mapgen_id().c_str());
        return;
    }

    // Set chance to be 1 or less to guarantee spawn, else set higher than 1
    if (!one_in(chance)) { return; }

    float spawn_density = 1.0f;
    if (MonsterGroupManager::is_animal(group)) {
        spawn_density = get_option<float>("SPAWN_ANIMAL_DENSITY");
    } else {
        spawn_density = get_option<float>("SPAWN_DENSITY");
    }

    float multiplier = density * spawn_density;
    // Only spawn 1 creature if individual flag set, else scale by density
    float thenum = individual ? 1 : (multiplier * rng_float(10.0f, 50.0f));
    int num = roll_remainder(thenum);

    // GetResultFromGroup decrements num
    while (num > 0) {
        int tries = 10;
        tripoint_bub_ms p;
        p.z() = abs_pos.z();

        // Pick a spot for the spawn
        do {
            p.x() = rng(p1.x(), p2.x());
            p.y() = rng(p1.y(), p2.y());
            tries--;
        } while (impassable(p) && tries > 0);

        // Pick a monster type
        std::vector<MonsterGroupResult> spawn_details_vec =
            MonsterGroupManager::GetResultFromGroup(group, &num);

        for (MonsterGroupResult spawn_details : spawn_details_vec) {
            add_spawn(spawn_details.name, spawn_details.pack_size, {p}, friendly, -1, mission_id,
                      name);
        }
    }
}

auto map::place_npc(const tripoint_bub_ms& p, const string_id<npc_template>& type, bool force)
    -> character_id {
    if (!force && !get_option<bool>("STATIC_NPC")) {
        return character_id(); // Do not generate an npc.
    }
    require_game_thread("a new person");
    shared_ptr_fast<npc> temp = make_shared_fast<npc>();
    const auto proj = project_remain<coords::sm>(map_local_to_abs(*this, p));
    temp->load_npc_template(type);
    temp->spawn_at_precise(proj.quotient, proj.remainder_tripoint);
    temp->toggle_trait(trait_NPC_STATIC_NPC);
    get_overmapbuffer(bound_dimension_).insert_npc(temp);
    cata::run_hooks("on_creature_spawn", [&](sol::table& params) {
        params["creature"] = temp.get();
    });
    cata::run_hooks("on_npc_spawn", [&](sol::table& params) { params["npc"] = temp.get(); });
    return temp->getID();
}

// A chance of 100 indicates that items should always spawn,
// the item group should be responsible for determining the amount of items.
auto map::place_items(
    const item_group_id& loc, const int chance, const tripoint_bub_ms& p1,
    const tripoint_bub_ms& p2, const bool ongrass, const time_point& turn, const int magazine,
    const int ammo) -> std::vector<item*> {
    // TODO: implement for 3D
    std::vector<item*> res;
    itype_id it;
    bool is_type = false;
    if (chance > 100 || chance <= 0) {
        debugmsg("map::place_items() called with an invalid chance (%d)", chance);
        return res;
    }
    if (!item_group::group_is_defined(loc)) {
        it = itype_id(loc.str());
        if (!it.is_valid()) {
            const tripoint_abs_omt omt(project_to<coords::omt>(get_avatar().abs_pos()));
            const oter_id& oid = get_overmapbuffer(bound_dimension_).ter(omt);
            debugmsg("place_items: invalid item group / item '%s', om_terrain = '%s' (%s)",
                     loc.c_str(), oid.id().c_str(), oid->get_mapgen_id().c_str());
            return res;
        }
        is_type = true;
    }

    const float spawn_rate = get_option<float>("ITEM_SPAWNRATE");
    const int spawn_count = roll_remainder(chance * spawn_rate / 100.0f);

    for (int i = 0; i < spawn_count; i++) {
        int tries = 0;
        auto is_valid_terrain = [this, ongrass](const tripoint_bub_ms& p) {
            const ter_t& terrain = ter(p).obj();
            return terrain.movecost == 0 && !terrain.has_flag("PLACE_ITEM") && !ongrass
                && !terrain.has_flag("FLAT");
        };

        tripoint_bub_ms p;
        do {
            p.x() = rng(p1.x(), p2.x());
            p.y() = rng(p1.y(), p2.y());
            p.z() = get_avatar().abs_pos().z();
            tries++;
        } while (is_valid_terrain(p) && tries < 20);

        if (tries < 20) {
            if (is_type) {
                detached_ptr<item> placed = add_item_or_charges(p, item::spawn(it));
                if (placed) { res.push_back(std::move(&*placed)); }
                return res;
            }
            std::vector<detached_ptr<item>> initial = item_group::items_from(loc, turn);

            for (detached_ptr<item>& itm : initial) {
                const float cat_rate = item_category_spawn_rate(*itm);

                if (cat_rate <= 1.0f) {
                    if (rng_float(0.1f, 1.0f) <= cat_rate) {
                        detached_ptr<item> placed = add_item_or_charges(p, std::move(itm));
                        if (placed) { res.push_back(std::move(&*placed)); }
                    }
                } else {
                    const item& real_item = *itm; // original item reference

                    // Spawn the base item once (as before)
                    detached_ptr<item> placed = add_item_or_charges(p, std::move(itm));
                    if (placed) { res.push_back(std::move(&*placed)); }

                    // Build the list of extra items of the same category
                    std::vector<detached_ptr<item>> extra = item_group::items_from(loc, turn);
                    extra.erase(
                        std::remove_if(
                            extra.begin(), extra.end(),
                            [&real_item](const detached_ptr<item>& it) {
                                return item_category_id(it->get_category_id())
                                    != item_category_id(real_item.get_category_id());
                            }),
                        extra.end());

                    // Spawn additional items randomly rather than all
                    int base_count = static_cast<int>(cat_rate);
                    for (int i = 0; i < base_count; i++) {
                        if (extra.empty()) { break; }
                        int idx = rng(0, static_cast<int>(extra.size()) - 1);
                        detached_ptr<item> spawned = add_item_or_charges(p, std::move(extra[idx]));
                        if (spawned) { res.push_back(std::move(&*spawned)); }
                    }

                    // Handle fractional part (e.g. cat_rate = 2.7 => 70% chance of one more)
                    if (rng_float(0.0f, 1.0f) < (cat_rate - static_cast<float>(base_count))) {
                        if (!extra.empty()) {
                            int idx = rng(0, static_cast<int>(extra.size()) - 1);
                            detached_ptr<item> spawned =
                                add_item_or_charges(p, std::move(extra[idx]));
                            if (spawned) { res.push_back(std::move(&*spawned)); }
                        }
                    }
                }
            }
        }
    }


    for (auto e : res) {
        if (e->is_tool() || e->is_gun() || e->is_magazine()) {
            if (rng(0, 99) < magazine && !e->magazine_current()
                && e->magazine_default() != itype_id::NULL_ID()) {
                e->put_in(item::spawn(e->magazine_default(), e->birthday()));
            }
            if (rng(0, 99) < ammo && e->ammo_remaining() == 0) {
                e->ammo_set(e->ammo_default(), e->ammo_capacity());
            }
        }
    }
    return res;
}

auto map::put_items_from_loc(
    const item_group_id& loc, const tripoint_bub_ms& p, const time_point& turn)
    -> std::vector<item*> {
    std::vector<detached_ptr<item>> items = item_group::items_from(loc, turn);
    std::vector<item*> ret;
    ret.reserve(items.size());
    for (detached_ptr<item>& it : items) { ret.push_back(&*it); }
    spawn_items(p, std::move(items));
    return ret;
}

void map::add_spawn(
    const mtype_id& type, int count, const tripoint_bub_ms& p, bool friendly, int faction_id,
    int mission_id, const std::string& name) const {
    add_spawn(type, count, p, spawn_point::friendly_to_spawn_disposition(friendly), faction_id,
              mission_id, name);
}

void map::add_spawn(
    const mtype_id& type, int count, const tripoint_bub_ms& p, spawn_disposition disposition,
    int faction_id, int mission_id, const std::string& name) const {
    point_sm_ms offset;
    submap* place_on_submap = get_submap_at(tripoint_bub_ms(p), offset);

    if (!place_on_submap) {
        debugmsg("centadodecamonant doesn't exist in grid; within add_spawn(%s, %d, %d, %d, %d)",
                 type.c_str(), count, p.x(), p.y(), p.z());
        return;
    }
    if (MonsterGroupManager::monster_is_blacklisted(type)) { return; }
    spawn_point tmp(type, count, offset, faction_id, mission_id, disposition, name);
    place_on_submap->spawns.push_back(tmp);
}

auto map::add_vehicle(
    const std::variant<vgroup_id, vproto_id>& type_, const tripoint_bub_ms& p,
    const units::angle dir, const int veh_fuel, const int veh_status, const bool merge_wrecks,
    std::optional<bool> locked, std::optional<bool> has_keys) -> vehicle* {
    constexpr auto type_selector = []<typename T>(const T& v) -> vproto_id {
        if constexpr (std::is_same_v<T, vgroup_id>) {
            return v.obj().pick();
        } else {
            return v;
        }
    };

    const auto type = std::visit(type_selector, type_);

    if (!type.is_valid()) {
        debugmsg("Nonexistent vehicle type: \"%s\"", type.c_str());
        return nullptr;
    }
    if (!inbounds(p)) {
        dbg(DL::Warn) << string_format(
            "Out of bounds add_vehicle t=%s d=%d p=%s", type, to_degrees(dir), p.to_string());
        return nullptr;
    }

    // debugmsg("n=%d x=%d y=%d MAPSIZE=%d ^2=%d", nonant, x, y, MAPSIZE, MAPSIZE*MAPSIZE);
    auto veh = std::make_unique<vehicle>(type, veh_fuel, veh_status, locked, has_keys);
    auto proj = project_remain<coords::sm>(p);
    veh->abs_sm_pos = map_local_to_abs(*this, proj.quotient_tripoint);
    veh->sm_ms_pos = proj.remainder;
    veh->place_spawn_items();
    // for backwards compatibility, we always spawn with a pivot point of (0,0) so
    // that the mount at (0,0) is located at the spawn position.
    veh->set_facing_and_pivot(dir, tripoint_mnt_veh::zero(), false);
    // debugmsg("adding veh: %d, sm: %d,%d,%d, pos: %d, %d", veh, veh->smx, veh->smy, veh->smz,
    // veh->posx, veh->posy);
    std::unique_ptr<vehicle> placed_vehicle_up = add_vehicle_to_map(std::move(veh), merge_wrecks);
    vehicle* placed_vehicle = placed_vehicle_up.get();

    if (placed_vehicle != nullptr) {
        const auto placed_vehicle_sm = abs_to_map_local(*this, placed_vehicle->abs_sm_pos);
        auto* place_on_submap = get_mapbuffer().lookup_submap_in_memory(placed_vehicle->abs_sm_pos);
        place_on_submap->vehicles.push_back(std::move(placed_vehicle_up));
        place_on_submap->is_uniform = false;
        invalidate_max_populated_zlev(placed_vehicle_sm.z());

        auto& ch = get_cache(placed_vehicle_sm.z());
        ch.vehicle_list.insert(placed_vehicle);
        add_vehicle_to_cache(placed_vehicle);
        get_mapbuffer().register_vehicle(placed_vehicle);

        // debugmsg ("grid[%d]->vehicles.size=%d veh.parts.size=%d", nonant,
        // grid[nonant]->vehicles.size(),veh.parts.size());
    }
    return placed_vehicle;
}

/**
 * Takes a vehicle already created with new and attempts to place it on the map,
 * checking for collisions. If the vehicle can't be placed, returns NULL,
 * otherwise returns a pointer to the placed vehicle, which may not necessarily
 * be the one passed in (if wreckage is created by fusing cars).
 * @param veh The vehicle to place on the map.
 * @param merge_wrecks Whether crashed vehicles become part of each other
 * @return The vehicle that was finally placed.
 */
auto map::add_vehicle_to_map(std::unique_ptr<vehicle> veh, const bool merge_wrecks)
    -> std::unique_ptr<vehicle> {
    // We only want to check once per square, so loop over all structural parts
    std::vector<int> frame_indices = veh->all_standalone_parts();

    // Check for boat type vehicles that should be placeable in deep water
    // WARNING: CURSED CODE
    // If changed to veh->can_float mass calculations are messed up
    const bool can_float = !veh->get_avail_parts("FLOATS").empty();

    // When hitting a wall, only smash the vehicle once (but walls many times)
    bool needs_smashing = false;

    veh->attach();
    veh->refresh_position();

    for (std::vector<int>::const_iterator part = frame_indices.begin(); part != frame_indices.end();
         part++) {
        // Use abs_part_location + explicit map-local conversion so that during mapgen
        // (where get_map() is the player map, not this mapgen constructor) the position
        // checks reference the correct submap grid.
        const auto abs_pos = veh->abs_part_location(*part);
        const auto bub_pos = abs_to_map_local(*this, abs_pos);

        // Don't spawn anything in water
        if (has_flag_ter(TFLAG_DEEP_WATER, bub_pos) && !can_float) { return nullptr; }

        // Don't spawn shopping carts on top of another vehicle or other obstacle.
        if (veh->type == vproto_id("shopping_cart")) {
            if (veh_at(abs_pos) || impassable(bub_pos)) { return nullptr; }
        }

        // For other vehicles, simulate collisions with (non-shopping cart) stuff
        vehicle* const other_veh = veh_pointer_or_null(veh_at(abs_pos));
        if (other_veh != nullptr && other_veh->type != vproto_id("shopping_cart")) {
            if (!merge_wrecks) { return nullptr; }

            // Hard wreck-merging limit: 250 tiles
            // Merging is slow for big vehicles which lags the mapgen
            if (frame_indices.size() + other_veh->all_standalone_parts().size() > 250) {
                return nullptr;
            }

            // We must remove the vehicle from the map before we move away its parts
            std::unique_ptr<vehicle> old_veh = detach_vehicle(other_veh);
            if (old_veh == nullptr) { return nullptr; }

            for (const vpart_reference& vpr : old_veh->get_all_parts()) {
                const auto part_pos = veh->abs_to_mount(old_veh->abs_part_location(vpr.part()));
                auto transferred_part = vehicle_part{vpr.part(), &*veh};
                transferred_part.direction = normalize(
                    old_veh->face.dir() + transferred_part.direction - veh->face.dir());
                veh->install_part(part_pos, std::move(transferred_part));
            }

            veh->name = _("Wreckage");


            // Try again with the wreckage
            std::unique_ptr<vehicle> new_veh = add_vehicle_to_map(std::move(veh), true);
            if (new_veh != nullptr) {
                new_veh->smash(*this);
                return new_veh;
            }

            // If adding the wreck failed, we want to restore the vehicle we tried to merge with
            add_vehicle_to_map(std::move(old_veh), false);
            return nullptr;

        } else if (impassable(bub_pos)) {
            if (!merge_wrecks) { return nullptr; }

            // There's a wall or other obstacle here; destroy it
            destroy(bub_pos, true);

            // Some weird terrain, don't place the vehicle
            if (impassable(bub_pos)) { return nullptr; }

            needs_smashing = true;
        }
    }

    if (needs_smashing) { veh->smash(*this); }

    return veh;
}

auto map::add_computer(const tripoint_bub_ms& p, const std::string& name, int security)
    -> computer* {
    return get_mapbuffer().add_computer(
        map_local_to_abs(*this, p),
        {
            .name = name,
            .security = security,
            .lookup =
                {
                    .mode = mapbuffer_lookup_mode::resident_only,
                },
        });
}

/**
 * Rotates this map, and all of its contents, by the specified multiple of 90
 * degrees.
 * @param turns How many 90-degree turns to rotate the map.
 */
void map::rotate(int turns, const bool setpos_safe) {
    // Handle anything outside the 1-3 range gracefully; rotate(0) is a no-op.
    turns = turns % 4;
    if (turns == 0) { return; }
    const auto& abs_sub = get_abs_sub();
    const auto abs_omt = project_to<coords::omt>(abs_sub);

    const int radius = g_half_mapsize + 3;
    overmapbuffer& omap = get_overmapbuffer(bound_dimension_);
    const std::vector<shared_ptr_fast<npc>> npcs = omap.get_npcs_near_player(radius);
    const auto player_pos = get_avatar().abs_pos();
    for (const shared_ptr_fast<npc>& i : npcs) {
        npc& np = *i;
        const auto proj = project_remain<coords::omt>(np.abs_pos());

        // Note: We are rotating the entire overmap square (2x2 of submaps)
        if (proj.quotient != abs_omt) { continue; }

        const auto new_point =
            project_combine(abs_omt, proj.remainder.rotate(turns, {SEEX * 2, SEEY * 2}));
        const auto new_pos = tripoint_abs_ms{new_point, player_pos.z()};

        if (setpos_safe) {
            np.setpos(new_pos);
        } else {
            shared_ptr_fast<npc> npc_ptr = omap.remove_npc(np.getID());
            const auto split = project_remain<coords::sm>(new_pos);
            np.spawn_at_precise(split.quotient, split.remainder_tripoint);
            omap.insert_npc(npc_ptr);
        }
    }

    clear_vehicle_cache();
    clear_vehicle_list(player_pos.z());

    // Move the submaps around.
    // 2,2 <-> 1,1
    // 1,1
    //
    auto swap_submaps = [&](const tripoint_bub_sm& p1, const tripoint_bub_sm& p2) {
        submap* sm1 = get_mapbuffer().lookup_submap_in_memory(map_local_to_abs(*this, p1));
        submap* sm2 = get_mapbuffer().lookup_submap_in_memory(map_local_to_abs(*this, p2));
        submap::swap(*sm1, *sm2);
    };

    if (turns == 2) {
        swap_submaps(tripoint_bub_sm::zero(), tripoint_bub_sm::south_east());
        swap_submaps(tripoint_bub_sm::south(), tripoint_bub_sm::east());
    } else {
        tripoint_bub_sm p;
        tripoint_bub_sm p2 = {p.xy().rotate(turns, {2, 2}), p.z()};
        tripoint_bub_sm p3 = {p2.xy().rotate(turns, {2, 2}), p2.z()};
        tripoint_bub_sm p4 = {p3.xy().rotate(turns, {2, 2}), p3.z()};

        swap_submaps(p, p2);
        swap_submaps(p, p3);
        swap_submaps(p, p4);
    }

    clear_vehicle_list(player_pos.z());
    reset_vehicle_cache();
    // Then rotate them and recalculate vehicle positions.
    for (int j = 0; j < 2; ++j) {
        for (int i = 0; i < 2; ++i) {
            tripoint_bub_sm p(i, j, player_pos.z());
            auto sm = get_mapbuffer().lookup_submap_in_memory(map_local_to_abs(*this, p));

            sm->rotate(turns);

            for (auto& veh : sm->vehicles) { veh->abs_sm_pos = map_local_to_abs(*this, p); }

            update_vehicle_list(sm, player_pos.z());
        }
    }
    clear_vehicle_list(player_pos.z());
    reset_vehicle_cache();

    // rotate zones
    zone_manager& mgr = zone_manager::get_manager();
    mgr.rotate_zones(*this, turns);
}
void map::create_anomaly(
    const tripoint_bub_ms& cp, artifact_natural_property prop, bool create_rubble) {
    // TODO: Z
    if (create_rubble) {
        draw_rough_circle_ter(t_dirt, cp, 11);
        draw_rough_circle_furn(f_rubble, cp, 5);
        furn_set(cp, f_null);
    }
    const auto player_pos = get_avatar().abs_pos();
    switch (prop) {
        case ARTPROP_WRIGGLING:
        case ARTPROP_MOVING:
            for (int i = cp.x() - 5; i <= cp.x() + 5; i++) {
                for (int j = cp.y() - 5; j <= cp.y() + 5; j++) {
                    if (furn(tripoint_bub_ms(i, j, player_pos.z())) == f_rubble) {
                        add_field({i, j, player_pos.z()}, fd_push_items, 1);
                    }
                }
            }
            break;

        case ARTPROP_GLOWING:
        case ARTPROP_GLITTERING:
            for (int i = cp.x() - 5; i <= cp.x() + 5; i++) {
                for (int j = cp.y() - 5; j <= cp.y() + 5; j++) {
                    if (furn(tripoint_bub_ms(i, j, player_pos.z())) == f_rubble && one_in(2)) {
                        trap_set(tripoint_bub_ms(i, j, player_pos.z()), tr_glow);
                    }
                }
            }
            break;

        case ARTPROP_HUMMING:
        case ARTPROP_RATTLING:
            for (int i = cp.x() - 5; i <= cp.x() + 5; i++) {
                for (int j = cp.y() - 5; j <= cp.y() + 5; j++) {
                    if (furn(tripoint_bub_ms(i, j, player_pos.z())) == f_rubble && one_in(2)) {
                        trap_set(tripoint_bub_ms(i, j, player_pos.z()), tr_hum);
                    }
                }
            }
            break;

        case ARTPROP_WHISPERING:
        case ARTPROP_ENGRAVED:
            for (int i = cp.x() - 5; i <= cp.x() + 5; i++) {
                for (int j = cp.y() - 5; j <= cp.y() + 5; j++) {
                    if (furn(tripoint_bub_ms(i, j, player_pos.z())) == f_rubble && one_in(3)) {
                        trap_set(tripoint_bub_ms(i, j, player_pos.z()), tr_shadow);
                    }
                }
            }
            break;

        case ARTPROP_BREATHING:
            for (int i = cp.x() - 1; i <= cp.x() + 1; i++) {
                for (int j = cp.y() - 1; j <= cp.y() + 1; j++) {
                    if (i == cp.x() && j == cp.y()) {
                        place_spawns(GROUP_BREATHER_HUB, 1, tripoint_bub_ms(i, j, player_pos.z()),
                                     tripoint_bub_ms(i, j, player_pos.z()), 1, true);
                    } else {
                        place_spawns(GROUP_BREATHER, 1, tripoint_bub_ms(i, j, player_pos.z()),
                                     tripoint_bub_ms(i, j, player_pos.z()), 1, true);
                    }
                }
            }
            break;

        case ARTPROP_DEAD:
            for (int i = cp.x() - 5; i <= cp.x() + 5; i++) {
                for (int j = cp.y() - 5; j <= cp.y() + 5; j++) {
                    if (furn(tripoint_bub_ms(i, j, player_pos.z())) == f_rubble) {
                        trap_set(tripoint_bub_ms(i, j, player_pos.z()), tr_drain);
                    }
                }
            }
            break;

        case ARTPROP_ITCHY:
            for (int i = cp.x() - 5; i <= cp.x() + 5; i++) {
                for (int j = cp.y() - 5; j <= cp.y() + 5; j++) {
                    if (furn(tripoint_bub_ms(i, j, player_pos.z())) == f_rubble) {
                        set_radiation(tripoint_bub_ms(i, j, player_pos.z()), rng(0, 10));
                    }
                }
            }
            break;

        case ARTPROP_ELECTRIC:
        case ARTPROP_CRACKLING:
            add_field(cp, fd_shock_vent, 3);
            break;

        case ARTPROP_SLIMY:
            add_field(cp, fd_acid_vent, 3);
            break;

        case ARTPROP_WARM:
            for (int i = cp.x() - 5; i <= cp.x() + 5; i++) {
                for (int j = cp.y() - 5; j <= cp.y() + 5; j++) {
                    if (furn(tripoint_bub_ms(i, j, player_pos.z())) == f_rubble) {
                        add_field({i, j, player_pos.z()}, fd_fire_vent,
                                  1 + (rl_dist(cp.xy(), point_bub_ms(i, j)) % 3));
                    }
                }
            }
            break;

        case ARTPROP_SCALED:
            for (int i = cp.x() - 5; i <= cp.x() + 5; i++) {
                for (int j = cp.y() - 5; j <= cp.y() + 5; j++) {
                    if (furn(tripoint_bub_ms(i, j, player_pos.z())) == f_rubble) {
                        trap_set(tripoint_bub_ms(i, j, player_pos.z()), tr_snake);
                    }
                }
            }
            break;

        case ARTPROP_FRACTAL:
            create_anomaly(
                cp + point_rel_ms(-4, -4),
                static_cast<artifact_natural_property>(rng(ARTPROP_NULL + 1, ARTPROP_MAX - 1)));
            create_anomaly(
                cp + point_rel_ms(4, -4),
                static_cast<artifact_natural_property>(rng(ARTPROP_NULL + 1, ARTPROP_MAX - 1)));
            create_anomaly(
                cp + point_rel_ms(-4, 4),
                static_cast<artifact_natural_property>(rng(ARTPROP_NULL + 1, ARTPROP_MAX - 1)));
            create_anomaly(
                cp + point_rel_ms(4, -4),
                static_cast<artifact_natural_property>(rng(ARTPROP_NULL + 1, ARTPROP_MAX - 1)));
            break;
        default:
            break;
    }
}
