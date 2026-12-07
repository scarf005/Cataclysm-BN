#include "avatar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "game.h"
#include "item.h"
#include "itype.h"
#include "iuse.h"
#include "magic/magic.h"
#include "map_helpers.h"
#include "math/line.h"
#include "monster.h"
#include "mtype.h"
#include "npc.h"
#include "options_helpers.h"
#include "player.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"
#include "utils/string_id.h"

#include <climits>
#include <iterator>
#include <memory>

static auto find_adjacent_monster(const tripoint_bub_ms& pos) -> monster* {
    tripoint_bub_ms target = pos;
    for (target.x() = pos.x() - 1; target.x() <= pos.x() + 1; target.x()++) {
        for (target.y() = pos.y() - 1; target.y() <= pos.y() + 1; target.y()++) {
            if (target == pos) { continue; }
            if (monster* const candidate = g->critter_at<monster>(target)) { return candidate; }
        }
    }
    return nullptr;
}

TEST_CASE("manhack", "[iuse_actor][manhack]") {
    clear_all_state();
    player& dummy = get_avatar();

    g->clear_zombies();
    detached_ptr<item> det =
        item::spawn("bot_manhack", calendar::start_of_cataclysm, item::default_charges_tag{});
    item& test_item = *det;
    dummy.i_add(std::move(det));

    int test_item_pos = dummy.inv_position_by_item(&test_item);
    REQUIRE(test_item_pos != INT_MIN);

    monster* new_manhack = find_adjacent_monster(dummy.bub_pos());
    REQUIRE(new_manhack == nullptr);

    dummy.invoke_item(&test_item);

    test_item_pos = dummy.inv_position_by_item(&test_item);
    REQUIRE(test_item_pos == INT_MIN);

    new_manhack = find_adjacent_monster(dummy.bub_pos());
    REQUIRE(new_manhack != nullptr);
    REQUIRE(new_manhack->type->id == mtype_id("mon_manhack"));
    g->clear_zombies();
}

/// Checks that a tool with contents is not deployed as furniture. Deploying uses up the tool, so a
/// metal charcoal kiln holding 10 units of water would lose the water. The filled kiln fails
/// can_use, the empty kiln passes.
TEST_CASE("deploying_a_filled_kiln_is_refused", "[iuse_actor]") {
    clear_avatar();
    auto& you = get_avatar();
    auto& held = you.i_add(item::spawn("metal_charcoal_kiln"));
    const auto* deploy = held.type->get_use("deploy_furn")->get_actor_ptr();
    CHECK(deploy->can_use(you, held, false, you.bub_pos()).success());
    held.put_in(item::spawn("water", calendar::turn, 10));
    CHECK_FALSE(deploy->can_use(you, held, false, you.bub_pos()).success());
}

/// Checks that a place_npc item with "place_randomly" puts the NPC on a free adjacent tile.
/// On open ground with free adjacent tiles, the item must place an NPC.
/// How: use test_npc_summon_token on a clear map. Expected: the item reports success and one NPC
/// stands next to the avatar.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/8910
TEST_CASE("place_npc_randomly_spawns_an_adjacent_npc", "[iuse_actor][npc]") {
    clear_all_state();
    clear_map();
    clear_avatar();
    const auto static_npcs = override_option("STATIC_NPC", "true");
    auto& you = get_avatar();
    auto& token = you.i_add(item::spawn("test_npc_summon_token"));

    const auto used = token.type->get_use("place_npc")->call(you, token, false, you.bub_pos());
    g->load_npcs();

    CHECK(used == 1);
    auto npcs = g->all_npcs();
    REQUIRE(std::distance(npcs.begin(), npcs.end()) == 1);
    CHECK(square_dist((*npcs.begin()).bub_pos(), you.bub_pos()) == 1);
}

/// Checks that a thrown place_npc item with ACT_ON_RANGED_HIT places the NPC where it lands.
/// A throw activates the item, and the landing tile runs its use action with that position.
/// How: process an active test_npc_summon_grenade at a tile 5 tiles east of the avatar, the same
/// call the projectile code makes. Expected: the item is used up and one NPC stands on or next to
/// the landing tile.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/8911
TEST_CASE("thrown_place_npc_item_spawns_npc_at_landing_tile", "[iuse_actor][npc]") {
    clear_all_state();
    clear_map();
    clear_avatar();
    const auto static_npcs = override_option("STATIC_NPC", "true");
    const auto landing = get_avatar().bub_pos() + point_rel_ms(5, 0);
    auto grenade = item::spawn("test_npc_summon_grenade");
    grenade->activate();

    const auto left = item::process(std::move(grenade), nullptr, landing, true, 1);
    g->load_npcs();

    CHECK_FALSE(left);
    auto npcs = g->all_npcs();
    REQUIRE(std::distance(npcs.begin(), npcs.end()) == 1);
    CHECK(square_dist((*npcs.begin()).bub_pos(), landing) <= 1);
}

/// Checks that an item that casts a spell with the user's energy also needs the spell components.
/// With USE_PLAYER_ENERGY the cast uses the normal mana and component cost when it ends, so a
/// cast without components gave a debug message and the spell went off anyway.
/// How: an avatar with full mana and no test_rock uses test_spell_rock_wand, which casts
/// test_spell_rock_pew (needs 1 test_rock). Expected: no casting activity starts. With one
/// test_rock in the inventory, the casting activity starts.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/6747
TEST_CASE("player_energy_spell_item_needs_spell_components", "[iuse_actor][magic]") {
    clear_all_state();
    clear_map();
    clear_avatar();
    auto& you = get_avatar();
    you.magic->set_mana(you.magic->max_mana(you));
    auto& wand = you.i_add(item::spawn("test_spell_rock_wand"));
    const auto spellcasting = activity_id("ACT_SPELLCASTING");

    wand.type->invoke(you, wand, you.bub_pos());
    CHECK(you.activity->id() != spellcasting);

    you.i_add(item::spawn("test_rock"));
    you.invalidate_crafting_inventory();
    wand.type->invoke(you, wand, you.bub_pos());
    CHECK(you.activity->id() == spellcasting);
}
