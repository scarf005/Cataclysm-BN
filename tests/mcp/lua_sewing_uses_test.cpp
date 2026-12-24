#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "item.h"
#include "itype.h"
#include "map/map.h"
#include "map_helpers.h"
#include "mcp/lua_use_support.h"
#include "npc.h"
#include "player_helpers.h"
#include "type_id.h"

#include <string>
#include <utility>
#include <vector>

using lua_use_test::answer;
using lua_use_test::check_use;
using lua_use_test::give;
using lua_use_test::load_use;
using lua_use_test::no;
using lua_use_test::pick;
using lua_use_test::said;
using lua_use_test::see_refused;
using lua_use_test::start_state;
using lua_use_test::take;
using lua_use_test::use;
using lua_use_test::yes;

namespace {

const auto flag_lined = flag_id("test_lined");
const auto flag_plated = flag_id("test_plated");
const auto patch = itype_id("test_sew_patch");
/// Takes the shirt in hand and then answers.
auto held_shirt(const std::vector<answer>& then = {}) -> std::vector<answer> {
    return take({.id = "test_sew_shirt", .category = "WEAPON_HELD"}, then);
}
/// The entries of the lining in the menu of mods.
const auto line = std::string("line it with test cloth");
const auto unline = std::string("Destroy test lining");

/// Noon, and four patches at hand, enough for two linings of a shirt.
auto start_sewing() -> avatar& {
    auto& you = start_state();
    set_time(calendar::turn_zero + 12_hours);
    for (auto count = 0; count < 4; ++count) { give(you, patch.str()); }
    return you;
}

/// With these numbers, a good roll fails less than once in ten thousand tries.
auto make_expert(avatar& you) -> void {
    you.set_skill_level(skill_id("tailor"), 1000);
    you.dex_cur = 2000;
    you.per_cur = 2000;
}

/// With these numbers, the best roll is 6, which damages the clothes.
auto make_clumsy(avatar& you) -> void {
    you.set_skill_level(skill_id("tailor"), 0);
    you.dex_cur = 0;
    you.per_cur = 0;
}

} // namespace

/// Only the chosen one of two equal shirts gets the lining. Half of the charges are used. Another
/// use takes the lining off again, after a question, and gives nothing back.
TEST_CASE("a kit lines clothes and undoes it", "[iuse][lua][lua_sewing]") {
    const auto id = GENERATE(as<std::string>{}, "test_sew_kit", "test_sew_kit_copied");
    CAPTURE(id);
    auto& you = start_sewing();
    auto& kit = give(you, id);
    you.set_primary_weapon(item::spawn(itype_id("test_sew_shirt"), calendar::turn));
    auto& held = you.primary_weapon();
    auto& spare = give(you, "test_sew_shirt");
    make_expert(you);
    const auto sew = [&](const std::vector<answer>& answers) {
        return use({.who = you, .it = kit, .name = "sew_advanced", .answers = answers});
    };
    const auto warmth = held.get_warmth();

    CHECK(sew({}) == 0);
    CHECK(sew(held_shirt()) == 0);
    CHECK_FALSE(held.has_own_flag(flag_lined));
    CHECK(you.amount_of(patch) == 4);

    // 750 ml need 750 / 125 + 10 charges and 750 / 750 + 1 patches.
    CHECK(sew(held_shirt({pick(line)})) == 8);
    CHECK(said("You modify your"));
    CHECK(held.has_own_flag(flag_lined));
    CHECK_FALSE(spare.has_own_flag(flag_lined));
    CHECK(held.get_warmth() > warmth);
    CHECK(you.amount_of(patch) == 2);

    CHECK(sew(held_shirt({pick(unline), no()})) == 0);
    CHECK(held.has_own_flag(flag_lined));
    CHECK(sew(held_shirt({pick(unline), yes()})) == 0);
    CHECK_FALSE(held.has_own_flag(flag_lined));
    CHECK(held.get_warmth() == warmth);
    CHECK(you.amount_of(patch) == 2);
}

/// A bad roll damages the clothes and takes half of the charges but no material.
TEST_CASE("a clumsy tailor damages clothes until they are gone", "[iuse][lua][lua_sewing]") {
    auto& you = start_sewing();
    auto& kit = give(you, "test_sew_kit");
    you.set_primary_weapon(item::spawn(itype_id("test_sew_shirt"), calendar::turn));
    const auto sew = [&] {
        make_clumsy(you);
        return use(
            {.who = you, .it = kit, .name = "sew_advanced", .answers = held_shirt({pick(line)})});
    };
    CHECK(sew() == 8);
    CHECK(said("You damage your"));
    CHECK(you.primary_weapon().damage() == itype::damage_scale);
    CHECK(you.amount_of(patch) == 4);

    you.primary_weapon().set_damage(you.primary_weapon().max_damage());
    CHECK(sew() == 8);
    CHECK(said("You destroy it!"));
    CHECK_FALSE(you.is_armed());
}

/// Clothes that lie next to the tailor can be sewn too. As in C++, a bad roll that destroys them
/// says so but leaves them there.
TEST_CASE("clothes on the ground survive being destroyed", "[iuse][lua][lua_sewing]") {
    auto& you = start_sewing();
    auto& kit = give(you, "test_sew_kit");
    auto& here = get_map();
    const auto east = you.bub_pos() + tripoint(1, 0, 0);
    auto shirt = item::spawn(itype_id("test_sew_shirt"), calendar::turn);
    shirt->set_damage(shirt->max_damage());
    here.add_item_or_charges(east, std::move(shirt));
    make_clumsy(you);
    CHECK(
        use({.who = you,
             .it = kit,
             .name = "sew_advanced",
             .answers = take({.id = "test_sew_shirt"}, {pick(line)})})
        == 8);
    CHECK(said("You destroy it!"));
    CHECK(here.i_at(east).size() == 1);
}

/// A restricted mod, too little thread and too few patches each keep an entry from being chosen.
TEST_CASE("some mods cannot be sewn", "[iuse][lua][lua_sewing]") {
    auto& you = start_sewing();
    auto& kit = give(you, "test_sew_kit");
    you.set_primary_weapon(item::spawn(itype_id("test_sew_shirt"), calendar::turn));
    make_expert(you);
    const auto sew = [&](const std::vector<answer>& answers) {
        return use({.who = you, .it = kit, .name = "sew_advanced", .answers = answers});
    };

    SECTION("the clothes do not take plates") {
        CHECK(sew(held_shirt({see_refused("plate it (incompatible with")})) == 0);
        CHECK_FALSE(you.primary_weapon().has_own_flag(flag_plated));
    }
    SECTION("too little thread") {
        kit.charges = 15;
        CHECK(sew(held_shirt({see_refused("(need 16 charges loaded)")})) == 0);
        CHECK_FALSE(you.primary_weapon().has_own_flag(flag_lined));
    }
    SECTION("too few patches") {
        you.use_amount(patch, 3);
        CHECK(sew(held_shirt({see_refused("(need 2 test patches)")})) == 0);
        CHECK_FALSE(you.primary_weapon().has_own_flag(flag_lined));
    }
}

/// Darkness stops it. An NPC never sews.
TEST_CASE("sewing needs light and a player", "[iuse][lua][lua_sewing]") {
    auto& you = start_sewing();
    auto& kit = give(you, "test_sew_kit");
    auto& other = spawn_npc(you.bub_pos() + point(2, 0), "test_talker");
    auto& other_kit = give(other, "test_sew_kit");
    give(other, "test_sew_shirt");
    CHECK(use({.who = other, .it = other_kit, .name = "sew_advanced"}) == 0);

    set_time(calendar::turn_zero);
    give(you, "test_sew_shirt");
    CHECK(use({.who = you, .it = kit, .name = "sew_advanced"}) == 0);
    CHECK(said("You can't see to sew!"));
}

/// Mistakes in JSON are reported.
TEST_CASE("the options of a sewing kit are checked", "[iuse][lua][lua_sewing]") {
    start_state();
    CHECK_THROWS_WITH(
        load_use("test_sew_kit", "sew_advanced",
                 R"({"type": "sew_advanced", "skill": "no_such_skill"})"),
        Catch::Contains("Invalid skill"));
    CHECK_THAT(
        check_use(
            "test_sew_kit", "sew_advanced",
            R"({"type": "sew_advanced", "skill": "tailor", "clothing_mods": ["no_such_mod"]})"),
        Catch::Contains("no clothing mod `no_such_mod`"));
}
