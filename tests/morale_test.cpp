#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "game/bodypart.h"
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
#include <vector>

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
        R"("duration":60,"decay_start":30,"age":2}], "name":"someone"})");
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

TEST_CASE("a long absence is told in several requests", "[morale]") {
    auto mood = player_morale{};
    mood.add(MORALE_BOOK, {.bonus = 10, .duration = 4_hours, .decay_start = 4_hours});
    // Together these are longer than the longest request, as for someone who was away for years.
    for (auto n = 0; n < 600'000; ++n) { mood.decay(0_turns); }
    CHECK(mood.get_level() == 10);
    mood.decay(5_hours);
    CHECK(mood.get_level() == 0);
}

TEST_CASE("a trait gets its morale back after a passing bonus of the same type", "[morale]") {
    auto mood = player_morale{};
    const auto causes = morale_causes{.traits = {trait_id("OPTIMISTIC")}};
    mood.on_mutation_gain(trait_id("OPTIMISTIC"));
    REQUIRE(mood.check(causes));
    mood.add(MORALE_PERM_OPTIMIST,
             {.bonus = 5, .max_bonus = 20, .duration = 1_minutes, .decay_start = 1_minutes});
    mood.decay(2_minutes);
    REQUIRE(mood.get(MORALE_PERM_OPTIMIST) == 0);
    CHECK_FALSE(capture_debugmsg_during([&] { CHECK_FALSE(mood.check(causes)); }).empty());
    CHECK(mood.get(MORALE_PERM_OPTIMIST) == 9);
}

TEST_CASE("loading without the bonus of pain keeps the other morale", "[morale]") {
    auto mood = player_morale{};
    mood.on_mutation_gain(trait_id("MASOCHIST"));
    mood.on_perceived_pain(50);
    REQUIRE(mood.get(MORALE_PERM_MASOCHIST) == 20);
    auto input = std::istringstream(
        R"({"morale":[{"type":"morale_food_good","subtype":{"subtype_type":"single"},"bonus":7,)"
        R"("duration":600,"decay_start":300,"age":2}]})");
    mood.load(JsonIn(input).get_object());
    mood.on_perceived_pain(50);
    CHECK(mood.get(MORALE_PERM_MASOCHIST) == 20);
    CHECK(mood.check({.traits = {trait_id("MASOCHIST")}, .perceived_pain = 50}));
    CHECK(mood.get(MORALE_FOOD_GOOD) == 7);
}

TEST_CASE("a damaged morale in a save loads with one warning", "[morale]") {
    const auto* const good =
        R"({"type":"morale_food_good","bonus":7,"duration":600,"decay_start":300,"age":2})";
    const auto [text, level] = GENERATE_COPY(table<std::string, int>({
        {R"({"morale":5,"name":"x"})", 0},
        {R"({"morale":{"type":"morale_book"},"name":"x"})", 0},
        {R"({"morale":[007],"name":"x"})", 0},
        {"{\"morale\":[{\"type\":\"\xff\",\"bonus\":3}],\"name\":\"x\"}", 0},
        {R"({"morale":[")" + std::string(5'000'000, 'x') + R"("],"name":"x"})", 0},
        {R"({"morale":[1,null,"a",[],{"bonus":4},)" + std::string(good)
             + R"(,{"type":"morale_book","bonus":"many"},{"type":"morale_book","bonus":1e99},)"
               R"({"type":"morale_book","bonus":3,"duration":"soon"}],"name":"x"})",
         7},
    }));
    auto mood = player_morale{};
    auto input = std::istringstream(text);
    auto warnings = capture_debugmsg_during([&] {
        mood.load(JsonIn(input).get_object());
        CHECK(mood.get_level() == level);
    });
    CHECK_FALSE(warnings.empty());
    CHECK(mood.check({}));
    CHECK(mood.get_level() == level);
}

/// Morale kept the side on which a garment was put on. Leaves dislike clothes on the arms, so after
/// a change of side and taking the garment off, the first arm still counted as covered.
TEST_CASE("morale follows a garment to the other side", "[morale]") {
    clear_all_state();
    auto& you = get_avatar();
    you.set_mutation(trait_id("LEAVES2"));
    you.worn.push_back(item::spawn("test_sided_shield"));
    auto& shield = *you.worn.back();
    REQUIRE(shield.set_side(side::LEFT));
    you.on_item_wear(shield);
    CHECK(you.get_morale(MORALE_PERM_CONSTRAINED) == -5);

    REQUIRE(you.change_side(shield, false));
    CHECK(shield.get_side() == side::RIGHT);
    CHECK(you.get_morale(MORALE_PERM_CONSTRAINED) == -5);
    auto taken = std::vector<detached_ptr<item>>{};
    REQUIRE(you.takeoff(shield, &taken));
    CHECK(you.get_morale(MORALE_PERM_CONSTRAINED) == 0);
    clear_all_state();
}
