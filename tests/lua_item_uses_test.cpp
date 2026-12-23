#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "game.h"
#include "item.h"
#include "itype.h"
#include "map/map.h"
#include "map_helpers.h"
#include "monster.h"
#include "npc.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "rng.h"
#include "state_helpers.h"
#include "type_id.h"

#include <string>

namespace {

auto give(avatar& you, const std::string& id) -> item& {
    auto det = item::spawn(itype_id(id), calendar::turn, item::default_charges_tag{});
    auto& it = *det;
    you.i_add(std::move(det));
    return it;
}

/// Runs the only use of the item.
auto use(avatar& you, item& it) -> int { return it.type->invoke(you, it, you.bub_pos()); }

} // namespace

TEST_CASE("pheromone_calms_only_hostile_zombies", "[iuse][lua]") {
    clear_all_state();
    rng_set_engine_seed(4242);
    auto& you = get_avatar();
    auto& ball = give(you, "test_pheromone");
    auto& zombie = spawn_test_monster("mon_test_lua_upgrade_zombie", you.bub_pos() + point(2, 0));
    auto& pet = spawn_test_monster("mon_test_whistle_dog", you.bub_pos() + point(0, 2));
    zombie.set_hp(1);
    zombie.anger = 50;
    pet.anger = 50;

    CHECK(use(you, ball) == 1);

    CHECK(zombie.anger == 0);
    CHECK(pet.anger == 50);
}

TEST_CASE("dog_whistle_switches_friendly_dogs_between_docile_and_ready", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& whistle = give(you, "test_dog_whistle");
    auto& friendly = spawn_test_monster("mon_test_whistle_dog", you.bub_pos() + point(2, 0));
    auto& hostile = spawn_test_monster("mon_test_whistle_dog", you.bub_pos() + point(0, 2));
    friendly.friendly = -1;
    const auto docile = efftype_id("docile");

    use(you, whistle);
    CHECK(friendly.has_effect(docile));
    CHECK_FALSE(hostile.has_effect(docile));

    use(you, whistle);
    CHECK_FALSE(friendly.has_effect(docile));
}

TEST_CASE("jet_injector_heals_only_with_a_charge", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& injector = give(you, "test_jet_injector");
    const auto jetinjector = efftype_id("jetinjector");
    you.hurtall(30, nullptr);
    const auto hurt = you.get_hp();

    CHECK(use(you, injector) == 1);
    CHECK(you.get_effect_int(jetinjector) == 2);
    CHECK(you.get_effect_dur(jetinjector) == 20_minutes);
    CHECK(you.get_hp() > hurt);

    you.remove_effect(jetinjector);
    injector.charges = 0;
    CHECK(use(you, injector) == 0);
    CHECK_FALSE(you.has_effect(jetinjector));
}

TEST_CASE("relic_starts_meditation_only_for_the_spiritual", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& relic = give(you, "test_relic");

    use(you, relic);
    CHECK_FALSE(*you.activity);

    you.set_mutation(trait_id("SPIRITUAL"));
    use(you, relic);
    REQUIRE(*you.activity);
    CHECK(you.activity->id() == activity_id("ACT_MEDITATE"));
    CHECK(you.activity->moves_left == to_moves<int>(20_minutes));
}

TEST_CASE("antibiotic_takes_effect_for_twelve_hours", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& pills = give(you, "test_antibiotics");

    CHECK(use(you, pills) == 1);

    CHECK(you.get_effect_dur(efftype_id("antibiotic")) == 12_hours);
}

TEST_CASE("an npc only eats poison that it cannot see", "[iuse][lua]") {
    clear_all_state();
    auto& other = spawn_npc(get_avatar().bub_pos() + point(2, 0), "test_talker");
    other.clear_mutations();
    other.i_add(item::spawn(itype_id("test_poisonous_meat")));
    auto& meat =
        *other
             .items_with([](const item& it) {
                 return it.typeId() == itype_id("test_poisonous_meat");
             })
             .front();
    const auto foodpoison = efftype_id("foodpoison");

    meat.type->invoke(other, meat, other.bub_pos());
    CHECK_FALSE(other.has_effect(foodpoison));

    meat.set_flag(flag_id("HIDDEN_POISON"));
    meat.type->invoke(other, meat, other.bub_pos());
    CHECK(other.get_effect_dur(foodpoison) == 3_hours);
}

TEST_CASE("contact_lenses_only_help_bad_eyes", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& lenses = give(you, "test_contacts");

    CHECK(use(you, lenses) == 0);
    CHECK_FALSE(you.has_effect(efftype_id("contacts")));

    you.set_mutation(trait_id("MYOPIC"));
    CHECK(use(you, lenses) == 1);
    CHECK(you.get_effect_dur(efftype_id("contacts")) >= 6_days);
    CHECK(you.get_effect_dur(efftype_id("contacts")) <= 8_days);
}

TEST_CASE("strength_shortens_anticonvulsant_medication", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& pills = give(you, "test_anticonvulsant");
    you.str_cur = 0;

    CHECK(use(you, pills) == 1);
    CHECK(you.get_effect_dur(efftype_id("valium")) == 8_hours);

    you.remove_effect(efftype_id("valium"));
    you.str_cur = 20;
    use(you, pills);
    CHECK(you.get_effect_dur(efftype_id("valium")) < 8_hours);
}
