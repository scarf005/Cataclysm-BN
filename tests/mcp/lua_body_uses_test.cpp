#include "avatar.h"
#include "bionics.h"
#include "calendar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "game.h"
#include "init.h"
#include "item.h"
#include "item/vitamin.h"
#include "itype.h"
#include "iuse.h"
#include "map/field.h"
#include "map/map.h"
#include "map_iterator.h"
#include "mcp/lua_use_support.h"
#include "mutation.h"
#include "npc.h"
#include "options_helpers.h"
#include "player_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <ranges>
#include <string>
#include <vector>

using lua_use_test::check_use;
using lua_use_test::give;
using lua_use_test::load_use;
using lua_use_test::said;
using lua_use_test::start_state;
using lua_use_test::use;
using lua_use_test::yes;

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
        // Only a weak dose is asked about.
        const auto answers =
            id == "test_mutagen_weak" ? std::vector{yes()} : std::vector<lua_use_test::answer>{};
        for (auto i = 0; i < 60; ++i) {
            you.clear_mutations();
            you.clear_effects();
            CHECK(
                use({.who = you, .it = give(you, id), .name = "mutagen", .answers = answers}) == 1);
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
    CHECK(use({.who = you, .it = dose, .name = "mutagen", .answers = {yes()}}) == 1);
    CHECK(you.get_thirst() > 0);

    auto& other = spawn_npc(you.bub_pos() + point(2, 0), "test_talker");
    auto& other_dose = give(other, "test_mutagen_weak");
    CHECK(use({.who = other, .it = other_dose, .name = "mutagen"}) == 0);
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

/// A drug that needs a syringe is refused without one, and keeps the dose. A copy of the item has
/// the options of its base. The second of two equal doses stays.
TEST_CASE("an injected drug needs a syringe", "[iuse][lua][lua_body]") {
    const auto id = GENERATE(as<std::string>{}, "test_drug_injected", "test_drug_copied");
    CAPTURE(id);
    auto& you = start_state();
    auto& dose = give(you, id);
    auto& other_dose = give(you, id);
    CHECK(use({.who = you, .it = dose, .name = "consume_drug"}) == 0);
    CHECK(said("You need syringe to consume"));
    CHECK_FALSE(you.has_effect(efftype_id("test_high")));

    give(you, "syringe");
    you.set_thirst(0);
    // Below the most that a body can store.
    you.set_stored_kcal(you.max_stored_kcal() / 2);
    you.set_moves(1000);
    const auto calories = you.get_stored_kcal();
    CHECK(use({.who = you, .it = dose, .name = "consume_drug"}) == 1);
    CHECK(said("You inject the " + dose.type_name(1)));
    CHECK(you.get_effect_dur(efftype_id("test_high")) == 2_minutes);
    CHECK(you.get_effect_dur(efftype_id("test_drunk"), bodypart_str_id("head")) == 30_turns);
    CHECK(you.get_thirst() == 7);
    CHECK(you.get_stored_kcal() > calories);
    CHECK(you.get_moves() == 750);
    // The syringe stays.
    CHECK(you.has_amount(itype_id("syringe"), 1));
    CHECK(you.has_amount(itype_id("rag"), 1));
    CHECK(other_dose.charges == other_dose.type->charges_default());
}

/// The bionic syringe is as good, and an NPC needs a syringe as well.
TEST_CASE("a bionic syringe injects a drug", "[iuse][lua][lua_body]") {
    auto& you = start_state();
    you.add_bionic(bionic_id("bio_syringe"));
    auto& dose = give(you, "test_drug_injected");
    CHECK(use({.who = you, .it = dose, .name = "consume_drug"}) == 1);

    auto& other = spawn_npc(you.bub_pos() + point(2, 0), "test_talker");
    auto& other_dose = give(other, "test_drug_injected");
    CHECK(use({.who = other, .it = other_dose, .name = "consume_drug"}) == 0);
    give(other, "syringe");
    CHECK(use({.who = other, .it = other_dose, .name = "consume_drug"}) == 1);
    CHECK(other.has_effect(efftype_id("test_high")));
}

/// Smoking needs fire, and one smoke at a time burns.
TEST_CASE("a second smoke waits until the first is out", "[iuse][lua][lua_body]") {
    auto& you = start_state();
    auto& smoke = give(you, "test_drug_smoked");
    CHECK(use({.who = you, .it = smoke, .name = "consume_drug"}) == 0);

    // Not with `give`, which would fill it with an ammo that it does not have.
    auto& lighter = you.i_add(item::spawn(itype_id("test_lighter"), calendar::turn));
    lighter.charges = 10;
    CHECK(use({.who = you, .it = smoke, .name = "consume_drug"}) == 1);
    CHECK(lighter.charges == 9);
    CHECK(you.has_item_with([](const item& it) {
        return it.is_active() && it.has_flag(flag_id("LITCIG")) && it.get_counter() == 240;
    }));
    const auto around =
        tripoint_range<tripoint_bub_ms>(you.bub_pos() + point(-2, -2), you.bub_pos() + point(2, 2));
    CHECK(std::ranges::any_of(around, [](const tripoint_bub_ms& pos) {
        return get_map().get_field(pos, field_type_id("fd_cigsmoke")) != nullptr;
    }));

    CHECK(use({.who = you, .it = smoke, .name = "consume_drug"}) == 0);
    CHECK(said("already smoking"));
}

/// Ten minutes of the effect are too much, and ten more for each level of the addiction, which the
/// dose itself can start.
TEST_CASE("too much of a drug feels nasty", "[iuse][lua][lua_body]") {
    const auto minutes = GENERATE(9, 11, 19, 21);
    auto& you = start_state();
    you.add_effect(efftype_id("cig"), time_duration::from_minutes(minutes));
    // Not with `give`, which would fill it with an ammo that it does not have.
    auto& lighter = you.i_add(item::spawn(itype_id("test_lighter"), calendar::turn));
    lighter.charges = 10;
    use({.who = you, .it = give(you, "test_drug_smoked"), .name = "consume_drug"});
    const auto level = you.addiction_level(addiction_type_id("nicotine"));
    CHECK(level <= 1);
    CHECK(said("you feel nasty") == (minutes > 10 * (level + 1)));
}

/// The description lists the vitamins that the body needs, and that a syringe is needed.
TEST_CASE("the description of a drug names its vitamins", "[iuse][lua][lua_body]") {
    start_state();
    auto lines = std::vector<iteminfo>{};
    itype_id("test_drug_injected")
        ->get_use("consume_drug")
        ->dump_info(*item::spawn("test_drug_injected"), lines);
    REQUIRE(lines.size() == 2);
    CHECK(lines[0].sName == "Vitamins (RDA): ");
    CHECK(lines[0].sFmt.starts_with(vitamin_id("calcium")->name() + " ("));
    CHECK(lines[0].sFmt.ends_with("%)"));
    CHECK_FALSE(lines[0].sFmt.contains(vitamin_id("test_vitamin")->name()));
    CHECK_THAT(lines[1].sName, Catch::Contains("syringe"));
}

/// The mask replaces the smell until the engine restores it.
TEST_CASE("a scent mask is taken off again", "[iuse][lua][lua_body]") {
    auto& you = start_state();
    const auto scent = you.get_type_of_scent();
    you.set_moves(1000);
    CHECK(use({.who = you, .it = give(you, "test_scent_mask"), .name = "change_scent"}) == 3);
    CHECK(you.get_type_of_scent() == scenttype_id("sc_test"));
    CHECK(you.get_effect_dur(efftype_id("masked_scent")) == 1_hours);
    CHECK(you.has_effect(efftype_id("test_high")));
    CHECK(you.get_value("waterproof_scent") == "true");
    CHECK(you.get_moves() == 800);

    you.restore_scent();
    CHECK(you.get_type_of_scent() == scent);
}

/// Ids are checked when all JSON is loaded, and the report names the item.
TEST_CASE("a drug with an unknown addiction is reported", "[iuse][lua][lua_body]") {
    start_state();
    const auto check = [](const std::string& addiction) {
        return check_use(
            "test_drug_smoked", "consume_drug",
            R"({"type": "consume_drug", "addiction_type_too_much": [["cig", ")" + addiction
                + R"("]]})");
    };
    CHECK(check("test_lua_addiction").empty());
    CHECK_THAT(check("no_such_addiction"),
               Catch::Contains("test_drug_smoked") && Catch::Contains("no_such_addiction"));
}

/// Installing by hand asks first, uses the module up and works at once for a debug surgeon. The
/// second of two equal modules is refused then.
TEST_CASE("a bionic is installed by hand", "[iuse][lua][lua_body]") {
    auto& you = start_state();
    you.set_mutation(trait_id("DEBUG_BIONICS"));
    auto& module = give(you, "test_bionic");
    auto& other_module = give(you, "test_bionic");
    const auto install = std::string("install_bionic");
    const auto allowed = [&](const item& it) {
        return it.type->get_use(install)->can_call(you, it, false, you.bub_pos());
    };
    CHECK(allowed(module).success());
    CHECK(use({.who = you, .it = module, .name = install}) == 0);
    CHECK_FALSE(you.has_bionic(bionic_id("test_bionic")));

    use({.who = you, .it = module, .name = install, .answers = {yes()}});
    CHECK(you.has_bionic(bionic_id("test_bionic")));
    CHECK(allowed(other_module).str() == "You have already installed this bionic.");
}

/// Without the debug trait, the option of the game decides, and the module has to be sterile.
TEST_CASE("installing a bionic by hand has conditions", "[iuse][lua][lua_body]") {
    auto& you = start_state();
    auto& module = give(you, "test_bionic");
    const auto denial = [&] {
        return module.type->get_use("install_bionic")
            ->can_call(you, module, false, you.bub_pos())
            .str();
    };
    CHECK(denial() == "You can't self-install bionics.");

    const auto manual = override_option("MANUAL_BIONIC_INSTALLATION", "true");
    module.faults.insert(fault_id("fault_bionic_nonsterile"));
    CHECK(denial() == "This CBM is not sterile, you can't install it.");
    you.set_mutation(trait_id("INFRESIST"));
    CHECK(denial().empty());
}
