#include "fresh_world.h"

#include "avatar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "filesystem.h"
#include "game.h"
#include "game/mission.h"
#include "map_iterator.h"
#include "options.h"
#include "overmap/overmap.h"
#include "overmap/overmap_notes.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "state_helpers.h"

#include <string>

auto forget_overmaps() -> void {
    for_each_overmapbuffer([](const dimension_id&, overmapbuffer& buffer) { buffer.clear(); });
}

auto switch_character(const std::string& save_id) -> void {
    g->get_active_world()->release_player_db();
    forget_overmaps();
    get_avatar().set_save_id(save_id);
}

auto see_own_land() -> tripoint_abs_omt {
    const auto land = get_avatar().abs_omt_pos();
    auto& overmaps = get_overmapbuffer(g->get_current_dimension_id());
    overmaps.set_seen(land, true);
    REQUIRE(overmaps.seen(land));
    return land;
}

auto save_empty_overmaps_around_start() -> void {
    auto& world = *g->get_active_world();
    world.start_save_tx();
    // The radius of start_location::find_player_initial_location.
    for (const auto& at : closest_points_first(point_abs_om(), 3)) {
        if (at != point_abs_om()) { overmap(at).save(dimension_id()); }
    }
    world.commit_save_tx();
}

auto while_world_is_closed(const std::function<void()>& during) -> void {
    auto* const open = world_generator->active_world->info;
    const auto from_data = get_options().external_overrides;
    world_generator->set_active_world(nullptr);
    during();
    world_generator->set_active_world(open);
    get_options().external_overrides = from_data;
    g->get_active_world()->allow_saves();
}

format_world::format_world(save_format format)
    : before(world_generator->active_world->info),
      info(*before) {
    static auto made = 0;
    // A new name each time, because the server can hold a removed world open.
    info.world_name =
        "format" + std::to_string(format) + "_" + std::to_string(++made) + "_" + get_pid_string();
    info.world_save_format = format;
    open(info);
}

format_world::~format_world() {
    open(*before);
    remove_tree(info.folder_path());
}

auto format_world::open(WORLDINFO& next) -> void {
    clear_all_state();
    forget_overmaps();
    // No NPC is left who could hold one.
    mission::clear_all();
    overmap_notes::forget_changed();
    world_generator->set_active_world(&next);
    g->get_active_world()->allow_saves();
}
