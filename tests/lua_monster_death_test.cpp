#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "engine_client/message_feed.h"
#include "event/kill_tracker.h"
#include "game.h"
#include "item.h"
#include "item/harvest.h"
#include "map/map.h"
#include "map_helpers.h"
#include "map_iterator.h"
#include "memory_fast.h"
#include "messages.h"
#include "mondeath.h"
#include "monster.h"
#include "morale_types.h"
#include "mtype.h"
#include "rng.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <array>
#include <ranges>
#include <set>
#include <string>

namespace {

/// A monster on open ground, this far east of the avatar.
auto spawn_east(const std::string& type, const int distance) -> monster& {
    return spawn_test_monster(type, get_avatar().bub_pos() + tripoint_rel_ms(distance, 0, 0));
}

auto clear_all() -> void {
    clear_all_state();
    g->get_kill_tracker().clear();
}

auto count_monsters(const std::string& type) -> int {
    return std::ranges::count_if(g->all_monsters(), [&](const monster& mon) -> bool {
        return !mon.is_dead() && mon.type->id == mtype_id(type);
    });
}

template <typename Predicate>
auto count_items_at(const tripoint_bub_ms& pos, const Predicate& matches) -> int {
    return std::ranges::count_if(get_map().i_at(pos), [&](const item* const it) -> bool {
        return matches(*it);
    });
}

auto is_corpse(const item& it) -> bool { return it.is_corpse(); }

/// A monster that already died and left nothing, so that a death function can run on it as the game
/// runs it. The pointer keeps it alive when the game removes the dead.
auto spawn_dead(const int distance) -> shared_ptr_fast<monster> {
    auto& mon = spawn_east("mon_test_vanisher", distance);
    auto keep = g->shared_from(mon);
    mon.set_hp(-10);
    mon.die(nullptr);
    return keep;
}

} // namespace

/// Every id that the monsters of the game and of mods can name must run without an error, although
/// nobody killed the monster. An error in Lua shows up as a debug message.
///
/// A death can leave fire, blobs and a hurt avatar, so each one starts on a clean map. One reset
/// before it is enough for that.
TEST_CASE("every monster death function runs without a killer", "[monster][lua][mdeath]") {
    const auto ids = std::to_array<std::string>(
        {"NORMAL",         "SPLATTER",    "BROKEN",     "ACID",          "BOOMER",
         "BOOMER_GLOW",    "KILL_VINES",  "VINE_CUT",   "TRIFFID_HEART", "FUNGUS",
         "DISINTEGRATE",   "WORM",        "DISAPPEAR",  "GUILT",         "BRAINBLOB",
         "BLOBSPLIT",      "JACKSON",     "MELT",       "AMIGARA",       "THING",
         "EXPLODE",        "FOCUSEDBEAM", "RATKING",    "DARKMAN",       "GAS",
         "KILL_BREATHERS", "BROKEN_AMMO", "SMOKEBURST", "FUNGALBURST",   "JABBERWOCKY",
         "DETONATE",       "GAMEOVER",    "PREG_ROACH", "FIREBALL",      "CONFLAGRATION"});
    for (const auto& id : ids) {
        CAPTURE(id);
        CHECK(mdeath::exists(id));
        for (const auto burning : {false, true}) {
            CAPTURE(burning);
            clear_all();
            // The numbers that it has as the only one.
            rng_set_engine_seed(Catch::rngSeed());
            // Only the robot has an item for its wreck, which these two deaths need.
            const auto type = id.starts_with("BROKEN") ? "mon_test_gun_robot" : "mon_test_vanisher";
            auto& mon = spawn_east(type, 3);
            const auto keep = g->shared_from(mon);
            mon.set_hp(-10);
            if (burning) { mon.add_effect(efftype_id("onfire"), 1_minutes); }
            CHECK(capture_debugmsg_during([&] {
                      mon.die(nullptr);
                      mdeath::run(id, mon);
                  }).empty());
        }
    }
    clear_all();
}

TEST_CASE("an unknown monster death function is reported", "[monster][lua][mdeath]") {
    clear_all();
    CHECK_FALSE(mdeath::exists("NO_SUCH_DEATH"));
    const auto mon = spawn_dead(3);
    CHECK_THAT(capture_debugmsg_during([&] { mdeath::run("NO_SUCH_DEATH", *mon); }),
               Catch::Contains("NO_SUCH_DEATH"));
}

/// The type names a function that fails and then one that notes the killer. The failure must not
/// keep the monster alive or skip the second one.
TEST_CASE("a mod defines what a monster does when it dies", "[monster][lua][mdeath]") {
    clear_all();
    auto& mon = spawn_east("mon_test_lua_death", 3);
    const auto keep = g->shared_from(mon);
    auto& you = get_avatar();
    const auto killed = GENERATE(true, false);
    CAPTURE(killed);
    const auto message = capture_debugmsg_during([&] { mon.die(killed ? &you : nullptr); });
    CHECK_THAT(message, Catch::Contains("broken test death"));
    CHECK(mon.is_dead());
    CHECK(mon.get_value("test_lua_death") == (killed ? you.get_name() : "nobody"));
}

/// The first one explodes near the second, which dies of that and explodes too, while the death
/// function of the first still runs. The third stands beyond the first blast.
TEST_CASE("a monster that explodes kills its neighbours in turn", "[monster][lua][mdeath]") {
    clear_all();
    auto& first = spawn_east("mon_test_exploder", 20);
    auto& second = spawn_east("mon_test_exploder", 22);
    auto& third = spawn_east("mon_test_exploder", 24);
    const auto keep = std::to_array(
        {g->shared_from(first), g->shared_from(second), g->shared_from(third)});
    CHECK(capture_debugmsg_during([&] { first.die(nullptr); }).empty());
    CHECK(first.is_dead());
    CHECK(second.is_dead());
    CHECK(third.is_dead());
}

TEST_CASE("two equal monsters that die in the same turn both split", "[monster][lua][mdeath]") {
    clear_all();
    auto& first = spawn_east("mon_test_splitter", 10);
    auto& second = spawn_east("mon_test_splitter", 20);
    const auto keep = std::to_array({g->shared_from(first), g->shared_from(second)});
    first.die(nullptr);
    second.die(nullptr);
    // A speed of 100 less 30 to 50 is enough for blobs of the middle size.
    CHECK(count_monsters("mon_blob") == 4);
    for (const auto& blob :
         g->all_monsters() | std::views::filter([](const monster& mon) {
             return mon.type->id == mtype_id("mon_blob");
         })) {
        CHECK(blob.get_hp() >= 50);
        CHECK(blob.get_hp() <= 70);
    }
}

/// The last of its kind leaves an artifact. Of two that die in the same turn, only the second is.
TEST_CASE("only the last monster of its kind leaves an artifact", "[monster][lua][mdeath]") {
    clear_all();
    auto& first = spawn_east("mon_test_vanisher", 10);
    auto& second = spawn_east("mon_test_vanisher", 20);
    const auto keep = std::to_array({g->shared_from(first), g->shared_from(second)});
    auto& here = get_map();
    first.die(nullptr);
    mdeath::run("AMIGARA", first);
    CHECK(here.i_at(first.bub_pos()).empty());
    second.die(nullptr);
    mdeath::run("AMIGARA", second);
    CHECK(here.i_at(second.bub_pos()).size() == 1);
}

TEST_CASE("a creeper hub takes every vine with it", "[monster][lua][mdeath]") {
    clear_all();
    auto& first = spawn_east("mon_creeper_vine", 10);
    auto& second = spawn_east("mon_creeper_vine", 11);
    auto& bystander = spawn_east("mon_test_zombie", 12);
    const auto keep = std::to_array({g->shared_from(first), g->shared_from(second)});
    const auto hub = spawn_dead(15);
    mdeath::run("KILL_VINES", *hub);
    CHECK(first.is_dead());
    CHECK(second.is_dead());
    // The game does not record a killer that is itself dead.
    CHECK(first.get_killer() == nullptr);
    CHECK_FALSE(bystander.is_dead());
}

/// A type with SPLATTER always bursts. NORMAL must leave that to it and not burst a second time.
TEST_CASE("a monster splatters once", "[monster][mdeath]") {
    clear_all();
    const auto splatters = GENERATE(true, false);
    CAPTURE(splatters);
    auto& mon = spawn_east(splatters ? "mon_test_splatterer" : "mon_test_zombie", 10);
    const auto keep = g->shared_from(mon);
    mon.set_hp(0);
    mon.die(nullptr);
    const auto gibbed = [](const item& it) -> bool {
        return it.is_corpse() && it.has_flag(flag_id("GIBBED"));
    };
    CHECK(count_items_at(mon.bub_pos(), is_corpse) == (splatters ? 2 : 1));
    CHECK(count_items_at(mon.bub_pos(), gibbed) == (splatters ? 1 : 0));
}

TEST_CASE("a hallucination leaves nothing", "[monster][lua][mdeath]") {
    clear_all();
    auto& mon = spawn_east("mon_test_zombie", 10);
    const auto keep = g->shared_from(mon);
    mon.hallucination = true;
    mon.set_hp(0);
    CHECK(capture_debugmsg_during([&] { mon.die(nullptr); }).empty());
    CHECK(count_items_at(mon.bub_pos(), is_corpse) == 0);
}

/// It carries three bombs and drops up to three, so it must drop exactly these, lit, with the
/// charges of the game for a known bomb and those of JSON for any other. They are as old as the
/// cataclysm. The corpse remembers that it has none left.
TEST_CASE("a dying grenadier drops the bombs that it has left", "[monster][lua][mdeath]") {
    clear_all();
    calendar::turn = calendar::start_of_cataclysm + 1_days;
    auto& mon = spawn_east("mon_test_grenadier", 30);
    const auto keep = g->shared_from(mon);
    const auto pos = mon.bub_pos();
    mon.set_hp(0);
    CHECK(capture_debugmsg_during([&] { mon.die(nullptr); }).empty());
    const auto count_lit = [&](const std::string& type, const int charges) -> int {
        return count_items_at(pos, [&](const item& it) -> bool {
            return it.typeId() == itype_id(type) && it.is_active() && it.charges == charges
                && it.birthday() == calendar::start_of_cataclysm;
        });
    };
    CHECK(count_lit("gasbomb_act", 20) == 2);
    CHECK(count_lit("smokebomb_act", 7) == 1);
    CHECK(count_items_at(
              pos, [](const item& it) -> bool { return it.is_corpse() && it.has_var("no_ammo"); })
          == 1);
}

/// The dancers become hulks. The game tells the end of the music once for each living monster.
TEST_CASE("the music stops for every living monster", "[monster][lua][mdeath]") {
    clear_all();
    calendar::turn = calendar::turn_zero + 12_hours;
    // The base game does not let dancers spawn.
    auto& dancer = spawn_east("mon_test_zombie", 5);
    dancer.poly(mtype_id("mon_zombie_dancer"));
    spawn_east("mon_test_zombie", 7);
    spawn_east("mon_test_zombie", 9);
    const auto dead = spawn_dead(1);
    g->reset_light_level();
    auto& here = get_map();
    here.invalidate_map_cache(0);
    here.build_map_cache(0);
    here.update_visibility_cache(0);
    REQUIRE(get_avatar().sees(*dead));
    Messages::clear_messages();
    mdeath::run("JACKSON", *dead);
    CHECK(dancer.type->id == mtype_id("mon_zombie_hulk"));
    // The log keeps equal messages as one with a count.
    const auto feed = Messages::feed_since({});
    const auto said = std::ranges::find(feed, "The music stops!", &Messages::feed_entry::text);
    REQUIRE(said != feed.end());
    CHECK(said->count == 3);
}

TEST_CASE("a glowing boomer covers whoever stands next to it", "[monster][lua][mdeath]") {
    clear_all();
    auto& neighbour = spawn_east("mon_test_zombie", 2);
    neighbour.set_moves(0);
    const auto mon = spawn_dead(1);
    mdeath::run("BOOMER_GLOW", *mon);
    CHECK(get_avatar().has_effect(efftype_id("boomered")));
    CHECK(neighbour.get_moves() <= -250);
}

/// Only a sharp and large weapon in the hand of the avatar learns the technique.
TEST_CASE("the jabberwock makes a sharp sword vorpal", "[monster][lua][mdeath]") {
    clear_all();
    const auto vorpal = matec_id("VORPAL");
    auto& you = get_avatar();
    auto& mon = spawn_east("mon_test_vanisher", 3);
    const auto keep = g->shared_from(mon);
    mon.set_hp(0);
    SECTION("sharp") {
        you.wield(item::spawn("test_sharp_sword"));
        mon.die(&you);
        mdeath::run("JABBERWOCKY", mon);
        CHECK(you.primary_weapon().has_technique(vorpal));
    }
    SECTION("blunt") {
        you.wield(item::spawn("test_normal_sword"));
        mon.die(&you);
        mdeath::run("JABBERWOCKY", mon);
        CHECK_FALSE(you.primary_weapon().has_technique(vorpal));
    }
    SECTION("without a killer") {
        you.wield(item::spawn("test_sharp_sword"));
        mon.die(nullptr);
        mdeath::run("JABBERWOCKY", mon);
        CHECK_FALSE(you.primary_weapon().has_technique(vorpal));
    }
    CHECK(count_items_at(mon.bub_pos(), is_corpse) == 1);
}

/// The engine asks for GUILT when the avatar kills a monster with that flag. The morale loss is 50
/// for the first kill and falls to nothing at 100 kills. The product is cut to a whole number, and
/// in single precision 90% of 50 is just below 45.
TEST_CASE("the avatar feels less guilty with each kill", "[monster][lua][mdeath]") {
    clear_all();
    auto& you = get_avatar();
    const auto kill = [&](const int distance, const int hp) -> int {
        auto& mon = spawn_east("mon_test_guilt", distance);
        const auto keep = g->shared_from(mon);
        mon.set_hp(hp);
        mon.die(&you);
        return you.get_morale(MORALE_KILLED_MONSTER);
    };
    const auto kills_so_far = [](const int count) -> void {
        for (auto i = 0; i < count; ++i) {
            g->get_kill_tracker().add_monster(mtype_id("mon_test_guilt"));
        }
    };
    SECTION("first kill") { CHECK(kill(2, -10) == -50); }
    SECTION("after 10 kills") {
        kills_so_far(10);
        CHECK(kill(2, -10) == -44);
    }
    SECTION("after 30 kills") {
        kills_so_far(30);
        CHECK(kill(2, -10) == -34);
    }
    SECTION("after 50 kills") {
        kills_so_far(50);
        CHECK(kill(2, -10) == -25);
    }
    SECTION("after 100 kills") {
        kills_so_far(100);
        CHECK(kill(2, -10) == 0);
    }
    SECTION("too far away") { CHECK(kill(6, -10) == 0); }
    SECTION("not by a blow") { CHECK(kill(2, 10) == 0); }
}

/// A normal corpse keeps the damage from the final blow and the monster's saved identity.
TEST_CASE("normal death preserves the named corpse and its state", "[monster][lua][mdeath]") {
    clear_all();
    auto& mon = spawn_east("mon_test_zombie", 5);
    const auto pos = mon.bub_pos();
    mon.unique_name = "Remy";
    mon.add_effect(efftype_id("no_ammo"), 1_minutes);
    mon.set_hp(-mon.get_hp_max());
    mon.die(&get_avatar());
    REQUIRE(count_items_at(pos, is_corpse) == 1);
    for (const auto* it : get_map().i_at(pos)) {
        if (it->is_corpse()) {
            CHECK(it->damage() == 2500);
            CHECK(it->get_var("no_ammo") == "no_ammo");
            CHECK(it->tname().find("Remy") != std::string::npos);
        }
    }
}

/// A wreck with no valid item type must leave the map untouched and emit no Lua error.
TEST_CASE("missing robot wrecks are harmless", "[monster][lua][mdeath]") {
    clear_all();
    auto& mon = spawn_east("mon_test_vanisher", 5);
    REQUIRE_FALSE(itype_id("broken_test_vanisher").is_valid());
    REQUIRE(capture_debugmsg_during([&] { mdeath::run("BROKEN", mon); }).empty());
    CHECK(get_map().i_at(mon.bub_pos()).empty());
}

/// A robot with a gun drops its remaining rounds in a magazine alongside the damaged wreck.
TEST_CASE("a broken robot returns its ammunition", "[monster][lua][mdeath][lua_wreck]") {
    clear_all();
    auto& mon = spawn_east("mon_secubot", 5);
    const auto pos = mon.bub_pos();
    mon.ammo[itype_id("556")] = 9;
    mon.set_hp(-mon.get_hp_max());
    mon.die(nullptr);
    CHECK(
        count_items_at(
            pos,
            [](const item& it) {
                return it.typeId() == itype_id("broken_secubot") && it.damage() == 2500;
            })
        == 1);
    CHECK(
        count_items_at(
            pos,
            [](const item& it) {
                return it.is_magazine() && it.ammo_current() == itype_id("556")
                    && it.ammo_remaining() == 9;
            })
        == 1);
}

/// Excess damage replaces the ordinary corpse with a pulped one and scatters the harvest.
TEST_CASE(
    "overkill scatters chunks and leaves one pulped corpse", "[monster][lua][mdeath][lua_chunks]") {
    clear_all();
    auto& mon = spawn_east("mon_test_zombie", 8);
    const auto pos = mon.bub_pos();
    const auto& harvest = *mon.type->harvest;
    // Just over the splatter threshold so even the smaller bone and fat shares make a chunk.
    mon.set_hp(-2 * mon.get_hp_max() - 1);
    mon.die(nullptr);
    REQUIRE(count_items_at(pos, is_corpse) == 1);
    CHECK(
        count_items_at(
            pos,
            [](const item& it) { return it.has_flag(flag_id("GIBBED")) && it.damage() == 4000; })
        == 1);
    auto chunks = std::set<itype_id>{};
    for (const auto& tile : get_map().points_in_radius(pos, 4)) {
        for (const auto* it : get_map().i_at(tile)) { chunks.insert(it->typeId()); }
    }
    auto expected = std::set<itype_id>{itype_id("meat_tainted"), itype_id("bone_tainted")};
    for (const auto& part : harvest) {
        if (part.type == "flesh" || part.type == "bone") { expected.emplace(part.drop); }
    }
    for (const auto& id : expected) {
        CAPTURE(id.str());
        CHECK(chunks.contains(id));
    }
}
