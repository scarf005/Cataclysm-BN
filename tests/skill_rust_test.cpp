#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "options_helpers.h"
#include "skill.h"
#include "state_helpers.h"
#include "type_id.h"

namespace {

const auto skill_fabrication = skill_id("fabrication");
const auto skill_melee = skill_id("melee");
const auto trait_TEST_PREDATOR = trait_id("TEST_PREDATOR");

} // namespace

/// Check that a character with a predator trait keeps combat skill levels during play.
/// During play, the game updates the body once per turn. The test does the same for 4 hours,
/// past the first rust interval of a level 7 skill. Melee must stay at 7. Fabrication must drop.
TEST_CASE("stops_combat_skill_rust_for_predator_during_play", "[skill][rust][mutations]") {
    clear_all_state();
    const auto rust = override_option("SKILL_RUST", "vanilla");
    auto& you = get_avatar();
    you.set_mutation(trait_TEST_PREDATOR);
    for (const auto& id : {skill_melee, skill_fabrication}) {
        you.set_skill_level(id, 7);
        you.get_skill_level_object(id).practice();
    }

    for (auto i = 0; i < to_turns<int>(4_hours); ++i) {
        calendar::turn += 1_turns;
        you.update_body(1_turns);
    }

    CHECK(you.get_skill_level(skill_fabrication) < 7);
    CHECK(you.get_skill_level(skill_melee) == 7);
}
