#include "game/follower_scan.h"

#include "game.h"
#include "npc.h"
#include "overmap/overmapbuffer.h"
#include "type_id.h"

namespace follower_scan {

namespace {

auto add_loaded_followers(overmapbuffer& omb) -> void {
    for (const auto& guy : omb.get_loaded_npcs_near_player(follower_radius)) {
        if (guy->is_player_ally()) { add_follower(*guy); }
    }
}

} // namespace

auto add_follower(npc& guy) -> void {
    if (guy.get_faction_ver() < 2) {
        guy.set_fac(faction_id("your_followers"));
        guy.set_faction_ver(2);
    }
    g->add_npc_follower(guy.getID());
}

auto scan(overmapbuffer& omb) -> void {
    add_loaded_followers(omb);
    omb.load_near_player_in_background(overmap_npc_radius);
}

auto commit(overmapbuffer& omb, bool wait) -> void {
    if (omb.commit_background_loads(wait)) { add_loaded_followers(omb); }
}

auto npcs_for_overmap_travel(overmapbuffer& omb) -> std::vector<shared_ptr_fast<npc>> {
    commit(omb, true);
    return omb.get_npcs_near_player(overmap_npc_radius);
}

} // namespace follower_scan
