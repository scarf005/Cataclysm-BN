#include "avatar.h"
#include "calendar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "game.h"
#include "game_client/client_memory.h"
#include "init.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "map/map.h"
#include "mcp/client_screen_support.h"
#include "npc.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "rng.h"
#include "state_helpers.h"
#include "type_id.h"

#include <string>

namespace {

auto give(Character& who, const std::string& id) -> item& {
    auto det = item::spawn(itype_id(id), calendar::turn, item::default_charges_tag{});
    auto& it = *det;
    who.i_add(std::move(det));
    return it;
}

/// What the screen shows, without the spaces.
auto screen_text() -> std::string {
    const auto shot = game_client::memory::snapshot();
    auto text = std::string{};
    for (const auto& cell : shot.cells) {
        for (const auto ch : cell.text) {
            if (ch != ' ') { text += ch; }
        }
    }
    return text;
}

/// The screen at the last prompt of `use`.
auto last_prompt = std::string{};

/// Runs the only use of the item, pressing `keys` at its prompts and then cancelling.
auto use(player& who, item& it, const std::string& keys = "") -> int {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        last_prompt = screen_text();
        const auto key = reads < keys.size() ? static_cast<int>(keys[reads]) : KEY_ESCAPE;
        REQUIRE(++reads < keys.size() + 10);
        return input_event(key, input_event_t::keyboard);
    });
    const auto used = it.type->invoke(who, it, who.bub_pos());
    game_client::memory::set_input_provider({});
    return used;
}

const auto fangs = trait_id("TEST_PURIFIABLE_FANGS");
const auto marloss = trait_id("MARLOSS");
const auto thresh_marloss = trait_id("THRESH_MARLOSS");
const auto thresh_mycus = trait_id("THRESH_MYCUS");

} // namespace

/// Each point of strength takes 36 seconds off the 22 minutes that a weak drink lasts.
TEST_CASE("strength shortens drunkenness", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& beer = give(you, "test_beer");
    you.str_max = 10;

    CHECK(use(you, beer) == 1);

    CHECK(you.get_effect_dur(efftype_id("drunk")) == 16_minutes);
}

/// With FORCE_CAPITAL_YN, only a capital letter confirms. The question is about a drink, since acid
/// is a liquid. An NPC never agrees.
TEST_CASE("acid is drunk only after a capital y", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& acid = give(you, "test_acid");
    const auto poison = efftype_id("poison");

    CHECK(use(you, acid, "yN") == 0);
    CHECK(last_prompt.contains("sureyouwanttodrinkit?"));
    CHECK_FALSE(you.has_effect(poison));
    CHECK(use(you, acid, "Y") > 0);
    CHECK(you.has_effect(poison));

    auto& other = spawn_npc(you.bub_pos() + point(2, 0), "test_talker");
    CHECK(use(other, give(other, "test_acid"), "Y") == 0);
    CHECK_FALSE(other.has_effect(poison));
}

/// A purifier reaches a mutation, unless the character started with it or crossed a threshold that
/// keeps it.
TEST_CASE("a purifier spares starting traits and threshold mutations", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    you.clear_mutations();
    auto& purifier = give(you, "test_purifier");

    you.set_mutation(fangs);
    CHECK(use(you, purifier) == 1);
    CHECK_FALSE(you.has_trait(fangs));

    you.toggle_trait(fangs);
    use(you, purifier);
    CHECK(you.has_trait(fangs));
    you.toggle_trait(fangs);

    you.set_mutation(fangs);
    you.set_mutation(trait_id("THRESH_FELINE"));
    you.thresh_category = mutation_category_id("FELINE");
    you.thresh_tier = 1;
    use(you, purifier);
    CHECK(you.has_trait(fangs));
}

/// The player picks the mutation. Leaving the menu keeps the dose.
TEST_CASE("a smart purifier removes the chosen mutation", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    you.clear_mutations();
    auto& dose = give(you, "test_smart_purifier");
    you.set_mutation(fangs);

    CHECK(use(you, dose) == 0);
    CHECK(you.has_trait(fangs));
    CHECK(use(you, dose, "\n") == 1);
    CHECK_FALSE(you.has_trait(fangs));
    CHECK(you.has_item_with_id(itype_id("syringe")));
}

/// A carrier of the other two kinds crosses the marloss threshold, which the mycus fruit turns into
/// the one of the Mycus. What marloss does is random, so the test eats until it happens.
TEST_CASE("three kinds of marloss and a fruit lead to the Mycus", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    for (auto seed = 1u; seed < 100 && !you.has_trait(thresh_marloss); ++seed) {
        clear_all_state();
        // Small seeds next to each other all start with the same roll.
        rng_set_engine_seed(seed * 1'000'003);
        you.set_mutation(trait_id("MARLOSS_BLUE"));
        you.set_mutation(trait_id("MARLOSS_YELLOW"));
        CHECK(use(you, give(you, "test_marloss_berry")) == 1);
    }
    REQUIRE(you.has_trait(thresh_marloss));
    CHECK_FALSE(you.has_trait(trait_id("MARLOSS_BLUE")));
    CHECK(get_map().ter(you.bub_pos()).id() == ter_str_id("t_marloss"));

    use(you, give(you, "test_mycus_fruit"));
    CHECK(you.has_trait(thresh_mycus));
    CHECK_FALSE(you.has_trait(thresh_marloss));
    CHECK(use(you, give(you, "test_marloss_berry")) == 0);
}

/// Marloss offers nothing to an NPC.
TEST_CASE("an npc does not eat marloss", "[iuse][lua]") {
    clear_all_state();
    auto& other = spawn_npc(get_avatar().bub_pos() + point(2, 0), "test_talker");

    CHECK(use(other, give(other, "test_marloss_berry")) == 0);
    CHECK_FALSE(other.has_trait(marloss));
}

/// An NPC keeps a second dose while the first lasts. The avatar may take it, and suffers.
TEST_CASE("a second dose of adrenaline hurts the health", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto adrenaline = efftype_id("adrenaline");
    auto& other = spawn_npc(you.bub_pos() + point(2, 0), "test_talker");
    other.add_effect(adrenaline, 3_minutes);
    CHECK(use(other, give(other, "test_adrenaline_injector")) == 0);

    auto& dose = give(you, "test_adrenaline_injector");
    const auto health = you.get_healthy();
    CHECK(use(you, dose) == 1);
    CHECK(you.get_healthy() == health);
    CHECK(use(you, dose) == 1);
    CHECK(you.get_healthy() < health);
}

/// The pack works only while it is worn.
TEST_CASE("a stimpack must be worn", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& pack = give(you, "test_stimpack");
    pack.ammo_set(pack.ammo_default(), 10);
    const auto stimpack = efftype_id("stimpack");

    CHECK(use(you, pack) == 0);
    CHECK_FALSE(you.has_effect(stimpack));

    you.worn.push_back(pack.detach());
    CHECK(use(you, pack) > 0);
    CHECK(you.get_effect_int(stimpack) == 2);
}

/// Drawn blood stays in the syringe if the player pours it nowhere else.
TEST_CASE("a syringe keeps the blood that is not poured out", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& syringe = give(you, "test_vacutainer");

    use(you, syringe, "Y");
    REQUIRE_FALSE(syringe.contents.empty());
    CHECK(syringe.contents.front().typeId() == itype_id("blood"));
    CHECK(use(you, syringe, "Y") == 0);

    // "e" drinks the blood, and leaving the next question spills it.
    auto& spilled = give(you, "test_vacutainer");
    use(you, spilled, "Ye");
    CHECK(spilled.contents.empty());
}

/// The chosen card is what the activity writes to.
TEST_CASE("the mind splicer works on the chosen card", "[iuse][lua]") {
    clear_all_state();
    auto& you = get_avatar();
    auto& kit = give(you, "test_mind_splicer");
    get_map().add_item(you.bub_pos(), item::spawn("rmi2_corpse"));

    CHECK(use(you, kit, "Y") == 0);
    CHECK_FALSE(*you.activity);

    auto& card = give(you, "data_card");
    use(you, kit, "Y\n");
    REQUIRE(*you.activity);
    REQUIRE(you.activity->targets.size() == 1);
    CHECK(&*you.activity->targets.front() == &card);
}

/// A mistyped option must not be ignored.
TEST_CASE("choosing an item rejects unknown options", "[lua]") {
    clear_all_state();
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    const auto result = lua.safe_script(
        "gapi.choose_item({ titel = 'x', filter = function() return true end })",
        sol::script_pass_on_error);
    REQUIRE_FALSE(result.valid());
    const auto error = std::string(result.get<sol::error>().what());
    CHECK(error.find("gapi.choose_item: unknown option 'titel'") != std::string::npos);
}
