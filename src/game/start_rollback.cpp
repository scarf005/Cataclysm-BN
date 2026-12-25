#include "start_rollback.h"

#include "clzones.h"
#include "faction.h"
#include "game.h"
#include "game/mission.h"
#include "json.h"

#include <ranges>
#include <sstream>
#include <string>

struct start_rollback::before {
    std::set<int> missions;
    faction_manager factions;
    std::string zones;
};

namespace {

auto zones_as_text() -> std::string {
    auto text = std::ostringstream{};
    auto json = JsonOut(text);
    zone_manager::get_manager().serialize(json);
    return text.str();
}

} // namespace

start_rollback::start_rollback()
    : state(std::make_unique<const before>(before{
          .missions = mission::get_all_active() | std::views::transform(&mission::get_id)
                    | std::ranges::to<std::set>(),
          .factions = *g->faction_manager_ptr,
          .zones = zones_as_text(),
      })) {}

start_rollback::~start_rollback() = default;

auto start_rollback::restore() const -> void {
    keep_only_missions(state->missions);
    *g->faction_manager_ptr = state->factions;
    // Those that still wait would be added to the next map.
    flush_deferred_zones();
    auto text = std::istringstream(state->zones);
    auto json = JsonIn(text);
    auto& zones = zone_manager::get_manager();
    zones.deserialize(json);
    zones.cache_data();
}
