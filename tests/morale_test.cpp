#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "item.h"
#include "json.h"
#include "morale.h"
#include "morale_types.h"
#include "state_helpers.h"
#include "type_id.h"

#include <array>
#include <sstream>
#include <string>
#include <utility>

namespace {

auto saved(const player_morale& mood) -> std::string {
    auto text = std::ostringstream{};
    auto out = JsonOut(text);
    out.start_object();
    mood.store(out);
    out.end_object();
    return text.str();
}

auto spawn(const char* id) -> const item& {
    return *item::spawn_temporary(id, calendar::start_of_cataclysm);
}

} // namespace

// The rules are in exp-server and have their tests there. These check that each cause gets there
// with the values of its JSON, and that a read sees every change before it.

TEST_CASE("morale is read back right after each change", "[morale]") {
    auto mood = player_morale{};
    CHECK(mood.get_level() == 0);
    CHECK_FALSE(mood.has(MORALE_FOOD_GOOD));

    mood.add(MORALE_FOOD_GOOD,
             {.bonus = 20, .max_bonus = 40, .duration = 20_turns, .decay_start = 10_turns});
    mood.add(MORALE_FOOD_BAD,
             {.bonus = -10, .max_bonus = -20, .duration = 20_turns, .decay_start = 10_turns});
    CHECK(mood.get(MORALE_FOOD_GOOD) == 20);
    CHECK(mood.get_level() == 10);
    mood.decay(15_turns);
    CHECK(mood.get(MORALE_FOOD_GOOD) == 10);
    CHECK(mood.get_level() == 5);
    mood.remove(MORALE_FOOD_GOOD);
    CHECK(mood.get_level() == -5);
    mood.clear();
    CHECK(mood.get_level() == 0);
}

TEST_CASE("clothes, traits, pain and effects reach morale", "[morale][effect]") {
    auto mood = player_morale{};

    SECTION("fancy clothes") {
        const auto& gown = spawn("test_ballgown");
        mood.on_item_wear(gown);
        CHECK(mood.get_level() == 10);
        mood.on_mutation_gain(trait_id("UNSTYLISH"));
        CHECK(mood.get_level() == 0);
        mood.on_mutation_loss(trait_id("UNSTYLISH"));
        CHECK(mood.get_level() == 10);
        mood.on_item_takeoff(gown);
        CHECK(mood.get_level() == 0);
    }
    SECTION("covered roots") {
        mood.on_mutation_gain(trait_id("ROOTS1"));
        mood.on_item_wear(spawn("test_noslip_boots"));
        CHECK(mood.get(MORALE_PERM_CONSTRAINED) == -10);
    }
    SECTION("pain") {
        mood.on_mutation_gain(trait_id("CENOBITE"));
        mood.on_perceived_pain(120);
        CHECK(mood.get(MORALE_PERM_MASOCHIST) == 48);
        mood.on_effect_int_change({efftype_id("took_prozac"), 1});
        CHECK(mood.get(MORALE_PERM_MASOCHIST) == 16);
    }
    SECTION("cold and heat") {
        const auto& effect = GENERATE(as<std::string>{}, "cold", "hot");
        constexpr auto parts = std::array{
            "torso", "head",  "eyes",   "mouth",  "arm_l",  "arm_r",
            "leg_l", "leg_r", "hand_l", "hand_r", "foot_l", "foot_r"};
        for (const auto* const part : parts) {
            mood.on_effect_int_change({efftype_id(effect), 1, bodypart_str_id(part)});
        }
        mood.decay(6_minutes);
        CHECK(mood.get_level() == -10);
    }
    SECTION("effects with a morale type") {
        mood.on_effect_int_change({efftype_id("test_drunk"), 2});
        CHECK(mood.get_level() == 15);
        mood.on_effect_int_change({efftype_id("test_hangover"), 1});
        CHECK(mood.get_level() == 5);
        mood.on_effect_int_change({efftype_id("test_drunk"), 0});
        CHECK(mood.get_level() == -10);
    }
}

TEST_CASE("morale survives a save, also an old one", "[morale]") {
    auto mood = player_morale{};
    CHECK(saved(mood) == R"({"morale":[]})");
    mood.on_effect_int_change({efftype_id("test_drunk"), 1});
    mood.add(MORALE_FOOD_GOOD, {.bonus = 9, .item_type = &*itype_id("test_pine_nuts")});
    mood.decay(1_turns);
    const auto text = saved(mood);
    auto again = player_morale{};
    auto input = std::istringstream(text);
    again.load(JsonIn(input).get_object());
    CHECK(saved(again) == text);
    CHECK(again.get_level() == mood.get_level());

    auto old = std::istringstream(
        R"({"morale":[{"type":"morale_food_good","item_type":"test_pine_nuts","bonus":7,)"
        R"("duration":60,"decay_start":30,"age":2}]})");
    again.load(JsonIn(old).get_object());
    CHECK(again.get(MORALE_FOOD_GOOD) == 7);
}

TEST_CASE("morale starts again from its causes when they do not fit", "[morale]") {
    auto mood = player_morale{};
    const auto& boots = spawn("test_noslip_boots");
    mood.on_item_wear(boots);
    auto causes = morale_causes{.worn = {&boots}, .traits = {trait_id("OPTIMISTIC")}};
    CHECK(capture_debugmsg_during([&] { CHECK_FALSE(mood.check(causes)); }) != "");
    CHECK(mood.get(MORALE_PERM_OPTIMIST) == 9);
    CHECK(mood.check(causes));
}

TEST_CASE("morale moves with its character", "[morale]") {
    auto mood = player_morale{};
    mood.add(MORALE_BOOK, {.bonus = 10});
    auto other = player_morale{};
    other = std::move(mood);
    CHECK(other.get_level() == 10);
    CHECK(mood.get_level() == 0); // NOLINT(bugprone-use-after-move)
}
