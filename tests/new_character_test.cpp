#include "avatar.h"
#include "catch/catch.hpp"
#include "engine_client/calculation.h"
#include "filesystem.h"
#include "game.h"
#include "game/bodypart.h"
#include "game/creation.h"
#include "item.h"
#include "itype.h"
#include "json.h"
#include "morale_types.h"
#include "mutation.h"
#include "newcharacter.h"
#include "options_helpers.h"
#include "pldata.h"
#include "profession.h"
#include "ret_val.h"
#include "scenario.h"
#include "state_helpers.h"
#include "type_id.h"
#include "utils/path_info.h"
#include "utils/string_id.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

auto reset_scenario(avatar& u, const scenario* scen) -> void;

static auto operator<<(std::ostream& s, const std::vector<trait_id>& v) -> std::ostream& {
    for (const auto& e : v) { s << e.c_str() << " "; }
    return s;
}

using starting_item_trait_set = std::vector<trait_id>;
using starting_item_trait_sets_t = std::vector<starting_item_trait_set>;

static auto starting_item_trait_sets(const std::vector<trait_id>& traits)
    -> starting_item_trait_sets_t {
    auto ret = starting_item_trait_sets_t{};
    for (const auto& trait : traits) { ret.push_back({trait}); }
    ret.insert(
        ret.end(),
        {
            {trait_id("ANTIWHEAT"), trait_id("MEATARIAN")},
            {trait_id("ANTIWHEAT"), trait_id("VEGETARIAN")},
            {trait_id("ANTIFRUIT"), trait_id("MEATARIAN")},
            {trait_id("ANTIFRUIT"), trait_id("ANTIJUNK")},
            {trait_id("ANTIWHEAT"), trait_id("ANTIJUNK")},
            {trait_id("LACTOSE"), trait_id("VEGETARIAN")},
            {trait_id("ANTIWHEAT"), trait_id("ANTIJUNK"), trait_id("MEATARIAN")},
        });
    return ret;
}

static auto try_set_traits(Character& ch, const std::vector<trait_id>& traits) -> bool {
    ch.clear_mutations();
    newcharacter::add_traits(ch); // mandatory prof/scen traits
    for (const auto& tr : traits) {
        if (newcharacter::has_conflicting_trait(ch, tr) || !g->scen->traitquery(tr)) {
            return false;
        } else if (!ch.has_trait(tr)) {
            ch.set_mutation(tr);
        }
    }
    return true;
}

static auto get_sanitized_player() -> avatar {
    // You'd think that this hp stuff would be in the c'tor...
    // But the ctor is called by game::game, before we load anatomies
    avatar ret = avatar();
    ret.set_body();
    ret.recalc_hp();

    // Set these to starving/parched so can_eat doesn't return TOO_FULL
    ret.set_stored_kcal(100);
    ret.set_thirst(10000);
    return ret;
}

struct failure {
    string_id<profession> prof;
    std::vector<trait_id> mut;
    itype_id item_name;
    std::string reason;

    auto operator<(const failure& rhs) const -> bool { return prof < rhs.prof; }
};

// TODO: According to profiling (interrupt, backtrace, wait a few seconds, repeat) with a sample
// size of 20, 70% of the time is due to the call to Character::set_mutation in try_set_traits.
// When the mutation stuff isn't commented out, the test takes 110 minutes (not a typo)!

TEST_CASE("skin_tone_is_mandatory_with_default", "[new_character][traits]") {
    clear_all_state();

    const auto skin_tone = std::string("skin_tone");
    const auto skin_lighter = trait_id("SKIN_LIGHTER");

    CHECK(mutation_type_exists(skin_tone));
    CHECK(mutation_type_is_mandatory(skin_tone));
    CHECK(mutation_type_swaps_on_conflict(skin_tone));

    const auto defaults = get_default_mutations_for_types();
    CHECK(std::ranges::any_of(defaults, [&](const auto& default_mutation) {
        return default_mutation.type_id == skin_tone && default_mutation.trait == skin_lighter;
    }));

    auto ch = get_sanitized_player();
    ch.clear_mutations();
    newcharacter::add_default_mutation_type_traits(ch);

    CHECK(ch.has_base_trait(skin_lighter));
    CHECK(ch.has_trait(skin_lighter));
}

// Regression test for #9368: picking a new skin tone removed Albino without refunding its trait
// points, so switching back and forth between Albino and another skin tone gave free points.
TEST_CASE("swapping_skin_tone_refunds_albino_trait_points", "[new_character][traits]") {
    clear_all_state();

    const auto albino = trait_id("ALBINO");
    const auto skin_lighter = trait_id("SKIN_LIGHTER");
    REQUIRE(albino->points < 0);
    REQUIRE(skin_lighter->points == 0);

    auto ch = get_sanitized_player();
    ch.clear_mutations();
    ch.toggle_trait(skin_lighter);

    auto points = points_left();
    const auto start_points = points.trait_points;
    auto num_good = 0;
    auto num_bad = 0;

    // Same steps as picking a trait on the traits tab: swap out the conflicting skin tone, then
    // add the new trait and pay its cost.
    const auto pick = [&](const trait_id& new_trait, const trait_id& expected_old) {
        const auto old_trait = newcharacter::find_swapped_trait(ch, new_trait);
        REQUIRE(old_trait);
        CHECK(*old_trait == expected_old);
        newcharacter::remove_trait_and_refund(ch, *old_trait, points, num_good, num_bad);
        ch.toggle_trait(new_trait);
        points.trait_points -= new_trait->points;
        if (new_trait->points > 0) {
            num_good += new_trait->points;
        } else {
            num_bad += new_trait->points;
        }
    };

    for (auto i = 0; i < 5; i++) {
        pick(albino, skin_lighter);
        CHECK(ch.has_trait(albino));
        CHECK_FALSE(ch.has_trait(skin_lighter));
        CHECK(points.trait_points == start_points - albino->points);
        CHECK(num_bad == albino->points);

        pick(skin_lighter, albino);
        CHECK_FALSE(ch.has_trait(albino));
        CHECK(ch.has_trait(skin_lighter));
        CHECK(points.trait_points == start_points);
        CHECK(num_good == 0);
        CHECK(num_bad == 0);
    }
}

/// Rolls a character in exp-server and checks that the avatar becomes what the answer says: the
/// name of the options or any name, points for the chosen pool, and a profession that the scenario
/// permits. New looks or a new person must leave the rest alone.
TEST_CASE("exp_server_rolls_characters", "[new_character]") {
    clear_all_state();
    const auto name = override_option("DEF_CHAR_NAME", "Ada");
    const auto old_scenario = restore_on_out_of_scope<const scenario*>(g->scen);
    g->scen = scenario::generic();
    auto ch = avatar{};
    auto points = points_left{};
    points.limit = points_left::ONE_POOL;

    REQUIRE(creation::roll(ch, points, {.any_scenario = true}));
    CHECK(ch.name == "Ada");
    CHECK(points.limit == points_left::ONE_POOL);
    CHECK(points.is_valid());
    CHECK(std::ranges::contains(g->scen->permitted_professions(), ch.prof));
    CHECK_FALSE(ch.get_body().empty());
    const auto traits = ch.get_base_traits();
    CHECK_FALSE(traits.empty());
    CHECK(ch.get_mutations() == traits);

    REQUIRE(creation::change(ch, points, "person"));
    CHECK(ch.get_base_traits() == traits);
    REQUIRE(creation::reroll(ch, points, "REROLL_APPEARANCE"));
    CHECK(points.limit == points_left::ONE_POOL);
    REQUIRE(creation::roll(ch, points, {.any_name = true}));
    CHECK(ch.name != "Ada");
    CHECK_FALSE(creation::reroll(ch, points, "CONFIRM"));
}

/// Starts a character from what a roll of exp-server gives: a trait, and an empty list of morale.
/// Before the fix, the morale of the trait was missing, and the first turn of an Optimist or of a
/// character with a bad temper showed "Morale: morale_perm_optimist (9) is inconsistent".
/// Does so for each trait that morale reacts to and checks morale as the first turn does.
TEST_CASE("a_new_character_starts_with_the_morale_of_its_traits", "[new_character][morale]") {
    clear_all_state();
    const auto old_scenario = restore_on_out_of_scope<const scenario*>(g->scen);
    g->scen = scenario::generic();
    const auto trait =
        GENERATE("BADTEMPER", "CENOBITE", "FLOWERS", "LEAVES2", "LEAVES3", "MASOCHIST",
                 "MASOCHIST_MED", "OPTIMISTIC", "ROOTS1", "ROOTS2", "ROOTS3", "UNSTYLISH");
    CAPTURE(trait);
    REQUIRE(trait_id(trait).is_valid());

    auto out = std::ostringstream{};
    auto writer = JsonOut(out);
    avatar().write_template(writer, points_left{});
    auto rolled = nlohmann::json::parse(out.str());
    auto& person = rolled.at(1);
    REQUIRE(person.at("morale").empty());
    person["traits"].push_back(trait);
    person["mutations"][trait] = {{"key", 32}, {"charge", 0}, {"powered", false}};

    auto text = std::istringstream(rolled.dump());
    auto reader = JsonIn(text);
    avatar& ch = get_avatar();
    auto original = std::exchange(ch, avatar());
    const auto restore = on_out_of_scope([&] { get_avatar() = std::move(original); });
    auto points = points_left{};
    ch.read_template(reader, points);
    ch.prof = profession::generic();
    ch.set_body();
    REQUIRE(ch.has_trait(trait_id(trait)));
    ch.begin(character_type::NOW);

    CHECK(ch.check_and_recover_morale());
    const auto is = [&](const std::string& id) { return id == trait; };
    CHECK(ch.get_morale(MORALE_PERM_OPTIMIST) == (is("OPTIMISTIC") ? 9 : 0));
    CHECK(ch.get_morale(morale_type("morale_perm_badtemper")) == (is("BADTEMPER") ? -9 : 0));
}

/// A transfer without body parts or legacy HP needs a right arm before the loader equips the
/// saved knife. An avatar created before game data loaded can start with no body at all.
TEST_CASE(
    "a transfer restores a missing body before wielding", "[new_character][transfer_template]") {
    clear_all_state();
    const auto old_scenario = restore_on_out_of_scope<const scenario*>(g->scen);
    g->scen = scenario::generic();
    auto source = avatar{};
    source.recalc_hp();
    REQUIRE_FALSE(source.set_primary_weapon(item::spawn("pockknife")));
    auto points = points_left{};
    points.limit = points_left::TRANSFER;
    auto out = std::ostringstream{};
    auto writer = JsonOut(out);
    source.write_template(writer, points);
    auto saved = nlohmann::json::parse(out.str());
    auto& person = saved.at(1);
    auto loaded = avatar{};
    SECTION("missing body") {
        person.erase("body");
        loaded.get_body().clear();
    }
    SECTION("empty body") { person["body"] = nlohmann::json::object(); }
    SECTION("incomplete legacy HP does not replace the saved body") {
        person["hp_cur"] = {1, 2, 3, 4, 5, 6};
        if (GENERATE(false, true)) { person["hp_max"] = {10}; }
    }

    auto text = std::istringstream(saved.dump());
    auto reader = JsonIn(text);
    auto restored = points_left{};
    loaded.read_template(reader, restored);
    CHECK(restored.limit == points_left::TRANSFER);
    CHECK(loaded.get_body().size() == source.get_body().size());
    if (person.contains("hp_cur")) {
        const auto arm = bodypart_str_id("arm_r");
        CHECK(loaded.get_part_hp_cur(arm) == source.get_part_hp_cur(arm));
        CHECK(loaded.get_part_hp_max(arm) == source.get_part_hp_max(arm));
    }
    CHECK(loaded.primary_weapon().typeId() == itype_id("pockknife"));
}

/// A full reroll keeps the transfer point limit. Check that both actions give the new survivor
/// a fresh arm even when the transferred survivor was wounded.
TEST_CASE("rerolling a transfer starts with a fresh body", "[new_character][transfer_template]") {
    clear_all_state();
    const auto old_scenario = restore_on_out_of_scope<const scenario*>(g->scen);
    g->scen = scenario::generic();
    const auto action = GENERATE("REROLL_CHARACTER", "REROLL_CHARACTER_WITH_SCENARIO");
    CAPTURE(action);
    auto ch = avatar{};
    const auto arm = bodypart_str_id("arm_r");
    const auto fresh_hp = ch.get_part_hp_cur(arm);
    ch.set_part_hp_cur(arm, 1);
    auto points = points_left{};
    points.limit = points_left::TRANSFER;
    REQUIRE(creation::reroll(ch, points, action));
    CHECK(points.limit == points_left::TRANSFER);
    REQUIRE(ch.get_body().contains(arm));
    CHECK(ch.get_part_hp_cur(arm) == fresh_hp);
}

/// Transferred characters start on the overview. It has no appearance reroll.
TEST_CASE("a transfer refuses an appearance reroll", "[new_character]") {
    clear_all_state();
    auto points = points_left{};
    points.limit = points_left::TRANSFER;
    CHECK_FALSE(creation::reroll(get_avatar(), points, "REROLL_APPEARANCE"));
}

/// Takes exp-server away and rolls. The player gets a message, and the character stays the same.
TEST_CASE("a_roll_without_exp_server_changes_nothing", "[new_character]") {
    clear_all_state();
    auto ch = avatar{};
    ch.name = "Bea";
    ch.str_max = 11;
    auto points = points_left{};
    const auto restore = on_out_of_scope([] {
        calculation::use_server(calculation::configured_server());
    });
    calculation::use_server({});
    CHECK_FALSE(creation::roll(ch, points, {}));
    CHECK(ch.name == "Bea");
    CHECK(ch.str_max == 11);
}

TEST_CASE("scenario_reset_preserves_or_defaults_hair_style", "[new_character][scenario][traits]") {
    clear_all_state();

    const auto* target_scenario = &string_id<scenario>("wilderness").obj();
    const auto default_hair_style = trait_id("hair_medium");
    const auto bald_hair_style = trait_id("HAIR_BALD");

    auto ch = get_sanitized_player();
    ch.male = true;
    ch.prof = profession::generic();
    g->scen = scenario::generic();

    SECTION("uses the default hair style when no hair style is selected") {
        reset_scenario(ch, target_scenario);

        CHECK(ch.has_trait(default_hair_style));
        CHECK(!ch.has_trait(bald_hair_style));
    }

    SECTION("preserves explicitly selected bald hair style") {
        ch.set_mutation(bald_hair_style);

        reset_scenario(ch, target_scenario);

        CHECK(ch.has_trait(bald_hair_style));
        CHECK(!ch.has_trait(default_hair_style));
    }

    g->scen = scenario::generic();
}

/// Checks that a character made from a template starts without the quest progress of its old world.
/// Quest progress is stored in `npctalk_var_*` values on the player (issue #11080).
/// Saves a template with a completed Hub 01 quest var and a `THIEF_MODE` setting, then loads it.
/// Expects the quest var to be gone and `THIEF_MODE` to stay `THIEF_STEAL`.
TEST_CASE("drops_dialogue_vars_when_loading_character_template", "[new_character]") {
    const auto quest_var = std::string{
        "npctalk_var_dialogue_intercom_completed_robofac_intercom_1"};
    const auto template_name = std::string{"test_template_dialogue_vars"};
    auto saved = avatar{};
    saved.set_value(quest_var, "yes");
    saved.set_value("THIEF_MODE", "THIEF_STEAL");
    saved.save_template(template_name, points_left{});

    auto loaded = avatar{};
    auto points = points_left{};
    REQUIRE(loaded.load_template(template_name, points));
    remove_file(PATH_INFO::templatedir() + template_name + ".template");

    CHECK(loaded.get_value(quest_var).empty());
    CHECK(loaded.get_value("THIEF_MODE") == "THIEF_STEAL");
}

TEST_CASE("starting_items", "[slow]") {
    clear_all_state();
    // Every starting trait that interferes with food/clothing
    const std::vector<trait_id> mutations =
        {trait_id("ANTIFRUIT"), trait_id("ANTIJUNK"), trait_id("ANTIWHEAT"),
         // trait_id( "ARM_TENTACLES" ),
         // trait_id( "BEAK" ),
         trait_id("CANNIBAL"),
         // trait_id( "CARNIVORE" ),
         // trait_id( "HERBIVORE" ),
         // trait_id( "HOOVES" ),
         trait_id("LACTOSE"),
         // trait_id( "LEG_TENTACLES" ),
         trait_id("MEATARIAN"),
         // trait_id( "RAP_TALONS" ),
         // trait_id( "TAIL_FLUFFY" ),
         // trait_id( "TAIL_LONG" ),
         trait_id("VEGETARIAN"), trait_id("WOOLALLERGY")};
    // Prof/scen combinations that need to be checked.
    std::unordered_map<const scenario*, std::vector<string_id<profession>>> scen_prof_combos;
    for (const auto& id : scenario::generic()->permitted_professions()) {
        scen_prof_combos[scenario::generic()].push_back(id);
    }
    // Traits take long to set, so professions with the same ones follow each other.
    for (auto& [scen, profs] : scen_prof_combos) {
        std::ranges::stable_sort(profs, {}, [](const string_id<profession>& id) {
            return id->get_locked_traits();
        });
    }
    // Traits that restrict gear, horns and the wool allergy, which Lua checks, decide what a
    // character can wear. The other traits above only concern food. So the same clothes are put on
    // once for each set of the traits without them.
    auto other_traits = [&](const Character& who) {
        auto result = who.get_mutations();
        std::erase_if(result, [&](const trait_id& trait) {
            return std::ranges::contains(mutations, trait) && trait->restricts_gear.empty()
                && trait != trait_id("WOOLALLERGY");
        });
        return result;
    };
    auto put_on = std::set<std::pair<std::vector<trait_id>, std::vector<itype_id>>>{};

    std::set<failure> failures;

    avatar& ch = get_avatar();
    // The case replaces the avatar and the scenario; later cases get them back as they were.
    auto original = std::move(ch);
    const auto* const original_scenario = g->scen;
    const auto restore = on_out_of_scope([&] {
        get_avatar() = std::move(original);
        g->scen = original_scenario;
    });

    ch = get_sanitized_player();

    // Avoid false positives from ingredients like salt and cornmeal.
    const avatar control = get_sanitized_player();

    for (const auto& traits : starting_item_trait_sets(mutations)) {
        for (const auto& pair : scen_prof_combos) {
            g->scen = pair.first;
            auto set_traits = std::optional<std::vector<trait_id>>{};
            auto is_possible = false;
            for (const auto& prof : pair.second) {
                ch.prof = prof;
                if (auto wanted = prof->get_locked_traits(); wanted != set_traits) {
                    is_possible = try_set_traits(ch, traits);
                    set_traits = std::move(wanted);
                }
                if (!is_possible) {
                    continue; // Trait conflict: this prof/scen/trait combo is impossible to attain
                }
                for (const auto male : {true, false}) {
                    ch.male = male;
                    std::vector<detached_ptr<item>> items = prof->items(ch.male, traits);
                    auto clothes = std::vector<itype_id>{};
                    for (const auto& it : items) {
                        if (it->is_armor()) { clothes.push_back(it->typeId()); }
                    }
                    const auto is_dressing =
                        put_on.emplace(other_traits(ch), std::move(clothes)).second;
                    if (is_dressing) {
                        ch.worn.clear();
                        ch.reset_encumbrance();
                    }
                    /*
                    for( item * const &it : items ) {
                        const std::vector<item *> it_contents = it->contents.all_items_top();
                        for( item * const &top_content_item : it_contents ) {
                            items.push_back( top_content_item );
                        }
                    }*/

                    for (detached_ptr<item>& det_it : items) {
                        item* it = &*det_it;
                        const bool is_food =
                            !it->is_seed() && it->is_food() && !ch.can_eat(*it).success()
                            && control.can_eat(*it).success();
                        const bool is_armor =
                            is_dressing && it->is_armor() && ch.wear_item(std::move(det_it), false);
                        // Seeds don't count- they're for growing things, not eating
                        if (is_food || is_armor) {
                            failures.insert(
                                failure{prof->ident(), ch.get_mutations(), it->typeId(),
                                        is_food ? "Couldn't eat it" : "Couldn't wear it."});
                        }

                        const bool is_holster = it->is_armor() && it->type->get_use("holster");
                        if (is_holster) {
                            const item& holstered_it = it->get_contained();
                            const bool empty_holster = holstered_it.is_null();
                            if (!empty_holster && !it->can_holster(holstered_it, true)) {
                                failures.insert(
                                    failure{prof->ident(), ch.get_mutations(), it->typeId(),
                                            "Couldn't put item back to holster"});
                            }
                        }
                    }
                } // all genders
            } // all profs
        } // all scens
    }
    std::stringstream failure_messages;
    for (const failure& f : failures) {
        failure_messages << f.prof.c_str() << " " << f.mut << " " << f.item_name.str() << ": "
                         << f.reason << "\n";
    }
    INFO(failure_messages.str());
    REQUIRE(failures.empty());
}
