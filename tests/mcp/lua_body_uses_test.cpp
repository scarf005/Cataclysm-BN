#include "avatar.h"
#include "calendar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "game.h"
#include "init.h"
#include "item.h"
#include "mcp/lua_use_support.h"
#include "mutation.h"
#include "npc.h"
#include "options_helpers.h"
#include "player_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <string>

using lua_use_test::give;
using lua_use_test::load_use;
using lua_use_test::said;
using lua_use_test::start_state;
using lua_use_test::use;

namespace {

const auto ursine = mutation_category_id("URSINE");
const auto accumulated_mutagen = efftype_id("accumulated_mutagen");

/// How often `count` doses of an item did something. Each dose that works makes thirsty by the same
/// amount, and by twice that if it mutates twice.
struct dose_counts {
    int failed = 0;
    int single = 0;
    int twice = 0;
};

auto take_doses(const std::string& id, const int count) -> dose_counts {
    const auto thirst = mutation_category_id("ANY")->mutagen_thirst;
    auto counts = dose_counts{};
    auto& you = get_avatar();
    for (auto i = 0; i < count; ++i) {
        you.clear_mutations();
        you.set_thirst(0);
        CHECK(use({.who = you, .it = give(you, id), .name = "mutagen"}) == 1);
        const auto got = you.get_thirst();
        ++(got == 0 ? counts.failed : got == thirst ? counts.single : counts.twice);
        you.clear_effects();
        you.inv_clear();
    }
    return counts;
}

} // namespace

/// These messages were bound as fields that no script could read.
TEST_CASE("Lua reads the messages of a mutation category", "[lua][lua_body]") {
    start_state();
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    lua["test_category"] = ursine;
    const auto read = [&](const std::string& name) -> std::string {
        return lua.script("return test_category:obj():" + name + "()");
    };
    CHECK(read("mutagen_message") == ursine->mutagen_message());
    CHECK(read("iv_message") == ursine->iv_message());
    CHECK(read("junkie_message") == ursine->junkie_message());
    CHECK(read("iv_sound_id") == ursine->iv_sound_id());
}

/// With balanced mutations, a dose without a category stays in the body until it mutates, which
/// uses up three days of it. A plain dose lasts two days, a strong one four, and a weak one adds
/// nothing. So the most that is left after a dose tells how strong it was. A copy of an item has
/// its options.
TEST_CASE("the strength of a mutagen adds up in the body", "[iuse][lua][lua_body]") {
    const auto balanced = override_option("BALANCED_MUTATIONS", "true");
    const auto most_left = [](const std::string& id) {
        auto& you = start_state();
        auto most = 0_turns;
        for (auto i = 0; i < 60; ++i) {
            you.clear_mutations();
            you.clear_effects();
            CHECK(use({.who = you, .it = give(you, id), .name = "mutagen", .keys = "Y"}) == 1);
            most = std::max(most, you.get_effect_dur(accumulated_mutagen));
        }
        return most;
    };
    CHECK(most_left("test_mutagen_weak") == 0_turns);
    CHECK(most_left("test_mutagen_plain") == 2_days);
    CHECK(most_left("test_mutagen_strong") == 1_days);
    CHECK(most_left("test_mutagen_strong_copied") == 1_days);
}

/// A weak dose is unlikely to work, so the game asks. Leaving the question keeps the dose, and an
/// NPC never agrees.
TEST_CASE("a weak mutagen is taken only after a yes", "[iuse][lua][lua_body]") {
    const auto balanced = override_option("BALANCED_MUTATIONS", "true");
    auto& you = start_state();
    auto& dose = give(you, "test_mutagen_weak");
    you.set_thirst(0);
    CHECK(use({.who = you, .it = dose, .name = "mutagen"}) == 0);
    CHECK(you.get_thirst() == 0);
    CHECK(use({.who = you, .it = dose, .name = "mutagen", .keys = "Y"}) == 1);
    CHECK(you.get_thirst() > 0);

    auto& other = spawn_npc(you.bub_pos() + point(2, 0), "test_talker");
    auto& other_dose = give(other, "test_mutagen_weak");
    CHECK(use({.who = other, .it = other_dose, .name = "mutagen", .keys = "Y"}) == 0);
    CHECK(use({.who = other, .it = give(other, "test_mutagen_strong"), .name = "mutagen"}) == 1);
}

/// Without balanced mutations nothing asks: a weak dose fails two times out of three, and a strong
/// one mutates twice one time out of three.
TEST_CASE("chance decides what an unbalanced mutagen does", "[iuse][lua][lua_body]") {
    const auto balanced = override_option("BALANCED_MUTATIONS", "false");
    start_state();
    const auto weak = take_doses("test_mutagen_weak", 300);
    CHECK(weak.failed > 160);
    CHECK(weak.failed < 240);
    CHECK(weak.twice == 0);
    const auto strong = take_doses("test_mutagen_strong", 300);
    CHECK(strong.failed == 0);
    CHECK(strong.twice > 60);
    CHECK(strong.twice < 140);
}

/// The only category of the character is that of the serum, so the threshold gives way at once.
/// Below the needed level it does not.
TEST_CASE("a serum crosses the threshold of its category", "[iuse][lua][lua_body]") {
    auto& you = start_state();
    const auto cross = [&](const int level) {
        auto& lua = DynamicDataLoader::get_instance().lua->lua;
        lua["test_user"] = you.as_character();
        lua["test_category"] = ursine;
        you.mutation_category_level.clear();
        you.mutation_category_level[ursine] = level;
        lua.script("test_user:cross_threshold({ category = test_category, tier = 1 })");
        return you.has_trait(ursine->threshold_muts[1]);
    };
    CHECK_FALSE(cross(50));
    CHECK(cross(60));

    start_state();
    you.clear_mutations();
    you.thresh_tier = 0;
    you.thresh_category = mutation_category_id::NULL_ID();
    you.mutation_category_level.clear();
    you.mutation_category_level[ursine] = 60;
    you.set_thirst(0);
    CHECK(use({.who = you, .it = give(you, "test_serum"), .name = "mutagen_iv"}) == 1);
    CHECK(you.thresh_category == ursine);
    CHECK(said(ursine->iv_message()));
    CHECK(you.get_thirst() >= ursine->iv_thirst);

    auto& other = spawn_npc(you.bub_pos() + point(2, 0), "test_talker");
    other.mutation_category_level.clear();
    other.mutation_category_level[ursine] = 60;
    CHECK(use({.who = other, .it = give(other, "test_serum"), .name = "mutagen_iv"}) == 1);
    CHECK(other.thresh_category == ursine);
}

/// A wrong option must not pass in silence.
TEST_CASE("the options of a mutagen are checked", "[iuse][lua][lua_body]") {
    start_state();
    CHECK_THROWS_WITH(
        load_use("test_mutagen_weak", "mutagen", R"({"type": "mutagen", "is_weak": "very"})"),
        Catch::Contains("`is_weak` must be a boolean"));
    CHECK_THAT(capture_debugmsg_during([] {
                   load_use("test_serum", "mutagen_iv", R"({"type": "mutagen_iv", "teir": 2})");
               }),
               Catch::Contains("has no option 'teir'"));
}
