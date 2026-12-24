#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "game/bodypart.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace {

auto east_of_avatar() -> tripoint_bub_ms { return get_avatar().bub_pos() + point_east; }

auto put_furn(const std::string& id) -> void {
    REQUIRE(furn_str_id(id).is_valid());
    get_map().furn_set(east_of_avatar(), furn_str_id(id));
}

auto put_item(const std::string& id, const int charges = -1) -> void {
    get_map().add_item(east_of_avatar(), item::spawn(itype_id(id), calendar::turn, charges));
}

auto charges_in_furn(const std::string& id) -> int {
    auto sum = 0;
    for (const auto* const it : get_map().i_at(east_of_avatar())) {
        if (it->typeId() == itype_id(id)) { sum += it->charges; }
    }
    return sum;
}

/// Runs `act` with an answer for each prompt in turn: the start of the label of the row to choose,
/// or the number to enter. Refuses later prompts. Returns the enabled rows of the first prompt.
auto answer(const std::vector<std::string>& answers, const std::function<auto()->void>& act)
    -> std::vector<std::string> {
    const auto screen = client_screen_test::screen_guard{};
    auto rows = std::vector<std::string>{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto shown = game_client::current_interaction();
        for (const auto& choice : shown.choices) {
            if (reads == 0 && choice.enabled) { rows.push_back(choice.label); }
        }
        REQUIRE(reads < answers.size() + 5);
        if (reads++ >= answers.size()) { return client_screen_test::cancel(shown); }
        const auto& wanted = answers[reads - 1];
        CAPTURE(wanted, shown.title, shown.message);
        if (shown.field) {
            return client_screen_test::operate(
                shown,
                {.operation = game_client::interaction_operation::fill,
                 .target = shown.field->id,
                 .value = wanted});
        }
        // An item list has no structure here. Its first item is under the cursor.
        if (!shown.structured) { return input_event('\n', input_event_t::keyboard); }
        const auto chosen = std::ranges::find_if(shown.choices, [&](const auto& choice) {
            return choice.enabled && choice.label.starts_with(wanted);
        });
        REQUIRE(chosen != shown.choices.end());
        return client_screen_test::choose(shown, chosen->id);
    });
    act();
    game_client::memory::set_input_provider({});
    return rows;
}

auto examine(const std::vector<std::string>& answers) -> std::vector<std::string> {
    return answer(answers, []() { get_map().examine(get_avatar(), east_of_avatar()); });
}

auto start_day() -> void {
    clear_all_state();
    calendar::turn = calendar::turn_zero + 10_days + 12_hours;
}

auto is_card(const item& it) -> bool { return it.typeId() == itype_id("cash_card"); }

auto carry_card(const int cents) -> void {
    auto card = item::spawn(itype_id("cash_card"), calendar::turn);
    card->charges = cents;
    get_avatar().i_add(std::move(card));
}

auto start_with_backpack() -> void {
    start_day();
    get_avatar().wear_item(item::spawn("test_backpack"), false);
    get_map().ter_set(east_of_avatar(), ter_str_id("t_atm"));
}

} // namespace

/// The rack burns 25 charcoal per liter of food, but 100 at least, and works for six hours.
TEST_CASE("a smoking rack cures its food in six hours", "[examine][lua]") {
    start_day();
    auto& here = get_map();
    auto& you = get_avatar();
    const auto pos = east_of_avatar();
    put_furn("f_smoking_rack");
    you.i_add(item::spawn("test_raw_hide", calendar::turn, 7));
    auto lighter = item::spawn("lighter");
    lighter->ammo_set(lighter->ammo_default());
    you.i_add(std::move(lighter));

    examine({"Insert items", "", "4"});
    CHECK(charges_in_furn("test_raw_hide") == 4);
    CHECK(you.charges_of(itype_id("test_raw_hide")) == 3);
    const auto can_light = [](const auto& row) { return row.starts_with("Light up"); };
    CHECK_FALSE(std::ranges::any_of(examine({}), can_light));

    put_item("charcoal", 130);
    examine({"Light up", "Yes"});
    CHECK(here.furn(pos) == furn_str_id("f_smoking_rack_active"));
    CHECK(charges_in_furn("charcoal") == 30);

    calendar::turn += 5_hours;
    here.process_items();
    CHECK(charges_in_furn("test_raw_hide") == 4);
    calendar::turn += 1_hours;
    here.process_items();
    CHECK(here.furn(pos) == furn_str_id("f_smoking_rack"));
    CHECK(charges_in_furn("test_raw_hide") == 0);
    CHECK(charges_in_furn("test_smoked_hide") == 4);
    CHECK(here.i_at(pos).size() == 2);
}

/// Each grain gives 15 flour. A mill that was braked keeps the grain.
TEST_CASE("a wind mill grinds grain unless it is stopped", "[examine][lua]") {
    const auto stopped = GENERATE(false, true);
    CAPTURE(stopped);
    start_day();
    auto& here = get_map();
    const auto pos = east_of_avatar();
    put_furn("f_wind_mill");
    put_item("test_grain", 3);

    examine({"Remove brake"});
    REQUIRE(here.furn(pos) == furn_str_id("f_wind_mill_active"));
    if (stopped) { examine({"Apply brake"}); }
    calendar::turn += 6_hours;
    here.process_items();

    CHECK(here.furn(pos) == furn_str_id("f_wind_mill"));
    CHECK(here.i_at(pos).size() == 1);
    CHECK(charges_in_furn("test_grain") == (stopped ? 3 : 0));
    CHECK(charges_in_furn("test_flour") == (stopped ? 0 : 45));
}

/// A clone is either an embryo of the sampled kind, or remains next to a dirty womb.
TEST_CASE("a cloning vat ends with an embryo or with remains", "[examine][lua]") {
    start_day();
    auto& here = get_map();
    const auto pos = east_of_avatar();
    auto embryos = 0;
    for (auto i = 0; i < 40; ++i) {
        here.i_clear(pos);
        put_furn("f_cloning_vat_active");
        auto timer = item::spawn("fake_cloning_vat_item");
        timer->activate();
        timer->set_counter(1);
        timer->set_var("specimen_sample", "mon_dog");
        here.add_item(pos, std::move(timer));
        calendar::turn += 1_turns;
        here.process_items();

        REQUIRE(here.furn(pos) == furn_str_id("f_cloning_vat"));
        REQUIRE_FALSE(here.i_at(pos).empty());
        const auto& first = **here.i_at(pos).begin();
        const auto lives = first.typeId() == itype_id("embryo");
        embryos += lives;
        CHECK(here.i_at(pos).size() == (lives ? 1 : 2));
        CHECK(first.get_var("place_monster_override") == (lives ? "mon_dog" : ""));
    }
    CHECK(embryos > 20);
}

/// No action of the machine makes or loses money, except the price of a new card.
TEST_CASE("a cash machine moves money without changing its sum", "[examine][lua]") {
    start_with_backpack();
    auto& you = get_avatar();
    you.cash = 50000;
    carry_card(700);
    const auto on_cards = [&]() { return you.charges_of(itype_id("cash_card")); };

    examine({"Withdraw onto cash card", "1300"});
    CHECK(on_cards() == 2000);
    CHECK(you.cash == 48700);
    examine({"Deposit from cash card", "500"});
    CHECK(on_cards() == 1500);
    CHECK(you.cash == 49200);
    examine({"Purchase cash card", "Yes"});
    CHECK(on_cards() == 1500);
    CHECK(you.cash == 48200);
    CHECK(you.items_with(is_card).size() == 2);
}

/// Combining cards takes time. ACT_ATM goes on with it without the menu.
TEST_CASE("combining cash cards goes on over several turns", "[examine][lua]") {
    start_with_backpack();
    auto& you = get_avatar();
    for (auto i = 1; i <= 5; ++i) { carry_card(i * 100); }

    you.set_moves(15);
    examine({"Combine cash cards"});
    REQUIRE(you.activity->id() == activity_id("ACT_ATM"));
    CHECK(you.charges_of(itype_id("cash_card")) == 1500);
    you.set_moves(100);
    CHECK(answer({}, [&]() { you.activity->do_turn(you); }).empty());

    CHECK_FALSE(*you.activity);
    CHECK(std::ranges::
              count_if(you.items_with(is_card), [](const item* card) { return card->charges > 0; })
          == 1);
    CHECK(you.charges_of(itype_id("cash_card")) == 1500);
}

/// The machine splints the patient on its couch from its own supply, and treats each wound.
TEST_CASE("an Autodoc treats the patient on its couch", "[examine][lua]") {
    start_day();
    auto& here = get_map();
    auto& you = get_avatar();
    put_furn("f_autodoc");
    here.furn_set(you.bub_pos(), furn_str_id("f_autodoc_couch"));
    const auto arm = bodypart_str_id("arm_l");
    you.set_part_hp_cur(arm.id(), 0);
    you.add_effect(efftype_id("disabled"), 1_turns, arm);
    put_item("arm_splint");

    examine({"Splint broken limbs"});
    CHECK(you.worn_with_flag(flag_id("SPLINT"), arm.id()));
    CHECK(here.i_at(east_of_avatar()).empty());
    CHECK(you.get_part_hp_cur(arm.id()) == you.get_part_hp_max(arm.id()) / 2);

    you.add_effect(efftype_id("bleed"), 10_minutes, arm);
    you.add_effect(efftype_id("infected"), 10_minutes, arm);
    examine({"Treat wounds"});
    CHECK_FALSE(you.has_effect(efftype_id("bleed"), arm));
    CHECK(you.has_effect(efftype_id("strong_antibiotic")));
}

/// Installing takes the bionic and anesthetic, and puts the patient under. Refusing takes nothing.
TEST_CASE("an Autodoc installs a bionic", "[examine][lua]") {
    const auto agrees = GENERATE(false, true);
    CAPTURE(agrees);
    start_day();
    auto& you = get_avatar();
    put_furn("f_autodoc");
    get_map().furn_set(you.bub_pos(), furn_str_id("f_autodoc_couch"));
    auto cbm = item::spawn("bio_alarm");
    cbm->set_flag(flag_id("NO_PACKED"));
    cbm->set_flag(flag_id("NO_STERILE"));
    you.i_add(std::move(cbm));
    auto kit = item::spawn("anesthetic_kit");
    kit->ammo_set(kit->ammo_default());
    you.i_add(std::move(kit));
    const auto anesthetic = you.charges_of(itype_id("anesthetic_kit"));

    examine({"Choose Compact Bionic Module", "", agrees ? "Yes" : "No"});

    CHECK((you.activity->id() == activity_id("ACT_OPERATION")) == agrees);
    CHECK(you.has_effect(efftype_id("narcosis")) == agrees);
    CHECK(player_has_item_of_type("bio_alarm") != agrees);
    CHECK((you.charges_of(itype_id("anesthetic_kit")) < anesthetic) == agrees);
}
