#include "avatar.h"
#include "calendar.h"
#include "catalua/catalua_impl.h"
#include "catalua_sol.h"
#include "catch/catch.hpp"
#include "engine_client/message_feed.h"
#include "faction.h"
#include "game.h"
#include "game_client/client_interaction.h"
#include "game_client/client_memory.h"
#include "init.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "map/map.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "messages.h"
#include "npc.h"
#include "options_helpers.h"
#include "player_activity.h"
#include "player_helpers.h"
#include "sounds.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <functional>
#include <ranges>
#include <set>
#include <string>
#include <vector>

namespace {

auto start_state() -> avatar& {
    clear_all_state();
    Messages::clear_messages();
    calendar::turn = calendar::turn_zero + 12_hours;
    return get_avatar();
}

auto give(const std::string& id) -> item& {
    return get_avatar().i_add(item::spawn(itype_id(id), calendar::turn));
}

using client_screen_test::snapshot_t;
/// What the player does at one read of input.
using answer = std::function<auto(const snapshot_t&)->input_event>;

/// Runs the action of the screen that has this name, such as a direction.
auto act(const std::string& id) -> answer {
    return [id](const snapshot_t&) { return client_screen_test::run_action(id); };
}

/// Enters the text in the field of the prompt.
auto type_in(const std::string& value) -> answer {
    return [value](const snapshot_t& shown) {
        REQUIRE(shown.field);
        return client_screen_test::operate(
            shown,
            {.operation = game_client::interaction_operation::fill,
             .target = shown.field->id,
             .value = value});
    };
}

auto first_row() -> answer {
    return [](const snapshot_t& shown) {
        REQUIRE_FALSE(shown.choices.empty());
        return client_screen_test::choose(shown, shown.choices.front().id);
    };
}

auto escape() -> input_event { return input_event(KEY_ESCAPE, input_event_t::keyboard); }

/// Runs the only use of the item. Whatever prompts it shows read from the current input.
auto invoke(item& tool) -> int {
    const auto& name = tool.type->use_methods.begin()->first;
    return tool.type->invoke(get_avatar(), tool, get_avatar().bub_pos(), name);
}

struct use_options {
    item& tool;
    std::vector<answer> answers = {};
};

/// Runs the only use of the item, giving `answers` at its prompts and then cancelling.
auto use(const use_options& opts) -> int {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        REQUIRE(reads < opts.answers.size() + 10);
        const auto next = reads++;
        return next < opts.answers.size()
                 ? opts.answers[next](game_client::current_interaction())
                 : escape();
    });
    const auto used = invoke(opts.tool);
    game_client::memory::set_input_provider({});
    CHECK(reads >= opts.answers.size());
    return used;
}

auto said(const std::string& part) -> bool {
    return std::ranges::any_of(Messages::feed_since({}), [&](const auto& entry) {
        return entry.text.find(part) != std::string::npos;
    });
}

auto items_at_feet() -> std::vector<item*> {
    auto out = std::vector<item*>{};
    for (auto* const it : get_map().i_at(get_avatar().bub_pos())) { out.push_back(it); }
    return out;
}

auto carries(const std::string& id) -> bool {
    return get_avatar().has_item_with([&](const item& it) { return it.typeId() == itype_id(id); });
}

} // namespace

/// Weighing shows one popup and changes nothing.
TEST_CASE("the scale shows the weight and keeps itself", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& scale = give("test_kit_scale");
    const auto moves = you.get_moves();

    CHECK(use({.tool = scale}) == 0);
    CHECK(carries("test_kit_scale"));
    CHECK(you.get_moves() == moves);
}

/// Both bags give the same item group. The copy says in JSON that its armor fits, and the base does
/// not.
TEST_CASE("unpacking a bag leaves its contents at the feet", "[iuse][lua][lua_kit]") {
    const auto id = GENERATE(as<std::string>{}, "test_kit_bag", "test_kit_bag_fitted");
    CAPTURE(id);
    start_state();
    auto& bag = give(id);

    CHECK(use({.tool = bag}) == 0);
    CHECK_FALSE(carries(id));
    CHECK(said("You unpack the"));

    const auto contents = items_at_feet();
    REQUIRE_FALSE(contents.empty());
    const auto count = [&](const std::string& type, const bool only_fitted) {
        return std::ranges::count_if(contents, [&](const item* it) {
            return it->typeId() == itype_id(type) && (!only_fitted || it->has_flag(flag_id("FIT")));
        });
    };
    REQUIRE(count("test_kit_socks", false) == 2);
    REQUIRE(count("test_kit_shirt", false) == 1);
    if (id == "test_kit_bag_fitted") {
        CHECK(count("test_kit_socks", true) == 2);
        CHECK(count("test_kit_shirt", true) == 1);
    }
}

/// Clothes from an item group fit at random, but two of a kind both fit or both do not.
TEST_CASE("the pairs of an unpacked bag fit alike", "[iuse][lua][lua_kit]") {
    auto fitted = std::set<int>{};
    for (auto i = 0; i < 40; ++i) {
        start_state();
        use({.tool = give("test_kit_bag")});
        fitted.insert(std::ranges::count_if(items_at_feet(), [](const item* it) {
            return it->typeId() == itype_id("test_kit_socks") && it->has_flag(flag_id("FIT"));
        }));
    }
    CHECK(fitted == std::set{0, 2});
}

/// Only one of two equal geodes is cracked, and it says what was inside.
TEST_CASE("cracking a geode uses up that geode alone", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& first = give("test_kit_geode");
    give("test_kit_geode");

    use({.tool = first});
    CHECK(you.amount_of(itype_id("test_kit_geode")) == 1);
    CHECK_FALSE(items_at_feet().empty());
    CHECK(said("You split the test geode: "));
}

/// The chosen tile gets the NPC and costs the moves in JSON. Cancelling and a wall place nobody and
/// keep the item.
TEST_CASE("an NPC is placed on the chosen open tile", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    const auto option = override_option("STATIC_NPC", "true");
    auto& here = get_map();
    const auto east = you.bub_pos() + point_east;
    auto& capsule = give("test_place_npc");

    CHECK(use({.tool = capsule}) == 0);
    here.ter_set(east, ter_id("t_wall"));
    CHECK(use({.tool = capsule, .answers = {act("RIGHT")}}) == 0);
    CHECK(said("There is no square to spawn npc in!"));

    here.ter_set(east, ter_id("t_floor"));
    const auto moves = you.get_moves();
    CHECK(use({.tool = capsule, .answers = {act("RIGHT")}}) == 1);
    CHECK(you.get_moves() == moves - 250);
    CHECK(said("Out."));
    g->load_npcs();
    CHECK(g->critter_at<npc>(east) != nullptr);
}

/// A leaking capsule asks for no tile. As before, it picks only tiles that nobody can stand on and
/// then refuses them.
TEST_CASE("a randomly placed NPC never appears", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& capsule = give("test_place_npc_randomly");

    CHECK(use({.tool = capsule}) == 0);
    get_map().ter_set(you.bub_pos() + point_east, ter_id("t_wall"));
    CHECK(use({.tool = capsule}) == 0);
    CHECK(said("There is no square to spawn npc in!"));
}

/// The radius and the furniture come from JSON, so two tents differ in size. Cancelling and a tile
/// in the way put up nothing.
TEST_CASE("a tent is put up in the chosen direction", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& here = get_map();
    const auto from = you.bub_pos();
    auto& small = give("test_kit_tent");
    const auto in_the_way = furn_id("test_f_tent_center");

    CHECK(use({.tool = small}) == 0);
    here.furn_set(from + point(2, 0), in_the_way);
    CHECK(use({.tool = small, .answers = {act("RIGHT")}}) == 0);
    CHECK(said("There is already furniture"));
    here.furn_set(from + point(2, 0), f_null);

    CHECK(use({.tool = small, .answers = {act("RIGHT")}}) == 1);
    CHECK(here.furn(from + point(1, 0)) == furn_id("test_f_tent_door"));
    CHECK(here.furn(from + point(2, 0)) == furn_id("test_f_tent_floor"));
    CHECK(here.furn(from + point(3, 1)) == furn_id("test_f_tent_wall"));
    CHECK(here.furn(from + point(4, 0)) == f_null);

    auto& large = give("test_kit_tent_large");
    CHECK(use({.tool = large, .answers = {act("LEFT")}}) == 1);
    CHECK(here.furn(from + point(-1, 0)) == furn_id("test_f_tent_door"));
    CHECK(here.furn(from + point(-3, 0)) == furn_id("test_f_tent_center"));
    CHECK(here.furn(from + point(-5, 2)) == furn_id("test_f_tent_wall"));
}

/// The options say how long a honk takes and what it says. Without charges the horn refuses, and
/// the full horn beside it still works.
TEST_CASE("a horn honks while it has charges", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& horn = give("test_kit_horn");
    auto& other = give("test_kit_horn");
    const auto& honk = horn.type->use_methods.begin()->second;

    const auto moves = you.get_moves();
    CHECK(use({.tool = horn}) == 1);
    CHECK(you.get_moves() == moves - 70);
    CHECK(said("You honk the test horn."));

    horn.charges = 0;
    CHECK_FALSE(honk.can_call(you, horn, false, you.bub_pos()).success());
    CHECK(honk.can_call(you, other, false, you.bub_pos()).success());
}

/// A torch lights into the item that JSON names. Without fuel or under water it stays as it is, and
/// a damp one that never catches still spends fuel.
TEST_CASE("a fire weapon lights unless it cannot", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& torch = give("test_kit_torch_off");
    const auto& light = torch.type->use_methods.begin()->second;

    torch.charges = 0;
    CHECK_FALSE(light.can_call(you, torch, false, you.bub_pos()).success());
    torch.charges = 5;
    you.set_underwater(true);
    CHECK_FALSE(light.can_call(you, torch, false, you.bub_pos()).success());
    you.set_underwater(false);

    auto& damp = give("test_kit_torch_damp");
    CHECK(use({.tool = damp}) == 1);
    CHECK(said("The test torch smokes."));
    CHECK(damp.typeId() == itype_id("test_kit_torch_damp"));

    CHECK(use({.tool = torch}) == 1);
    CHECK(said("The test torch flares."));
    CHECK(torch.typeId() == itype_id("test_kit_torch_on"));
    CHECK(torch.is_active());
}

/// An NPC rates a fire weapon that it can light as the burning one.
TEST_CASE("an NPC values an unlit fire weapon as lit", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    const auto off = item::spawn(itype_id("test_kit_torch_off"), calendar::turn);
    const auto on = item::spawn(itype_id("test_kit_torch_on"), calendar::turn);
    CHECK(npc_ai::melee_value(you, *off) == Approx(npc_ai::melee_value(you, *on)));
}

/// Choosing a burning torch, or a turn under water, puts it out. Each turn above water it burns on.
TEST_CASE("a burning weapon goes out when chosen or under water", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    const auto under_water = GENERATE(false, true);
    CAPTURE(under_water);
    auto& torch = give("test_kit_torch_on");
    torch.activate();

    torch.type->tick(you, torch, you.bub_pos());
    CHECK(said("The test torch burns."));
    CHECK(torch.is_active());

    you.set_underwater(under_water);
    if (under_water) {
        torch.type->tick(you, torch, you.bub_pos());
        CHECK(said("The test torch drowns."));
    } else {
        CHECK(use({.tool = torch}) == 0);
        CHECK(said("You smother the test torch."));
    }
    you.set_underwater(false);
    CHECK(torch.typeId() == itype_id("test_kit_torch_off"));
    CHECK_FALSE(torch.is_active());
}

/// Playing starts and stops on the same choice. Sleep stops it, and an instrument that is only
/// carried is not played.
TEST_CASE("an instrument plays until the player stops or sleeps", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& carried = give("test_kit_flute");
    use({.tool = carried});
    CHECK_FALSE(carried.is_active());
    CHECK(said("You need to hold or wear"));

    you.set_primary_weapon(item::spawn(itype_id("test_kit_flute"), calendar::turn));
    auto& flute = you.primary_weapon();
    use({.tool = flute});
    CHECK(flute.is_active());
    use({.tool = flute});
    CHECK_FALSE(flute.is_active());

    use({.tool = flute});
    REQUIRE(flute.is_active());
    you.add_effect(efftype_id("sleep"), 1_hours);
    flute.type->tick(you, flute, you.bub_pos());
    CHECK_FALSE(flute.is_active());
    CHECK(said("You stop playing your"));
}

/// Monsters are not told which side the player of an instrument is on, unlike with other sounds.
TEST_CASE("music does not tell monsters whose side it is from", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    const auto& sounds = get_map().m_sound_cache.sound_instances;
    REQUIRE(sounds.empty());
    auto& lua = DynamicDataLoader::get_instance().lua->lua;
    lua["test_user"] = you.as_character();
    lua.script(R"(gapi.sound({
        pos = test_user:get_pos_ms(), volume = "70 dB", category = "music", text = "music", source = test_user,
    }))");
    REQUIRE(sounds.size() == 1);
    CHECK(sounds.back().sound.monfaction == you.get_faction()->mon_faction);

    you.set_primary_weapon(item::spawn(itype_id("test_kit_loud_flute"), calendar::turn));
    use({.tool = you.primary_weapon()});
    REQUIRE(sounds.size() == 2);
    CHECK(sounds.back().sound.from_player);
    CHECK(sounds.back().sound.faction == you.get_faction()->id);
    // The faction without a name is a real one, and that of a sound nobody made.
    CHECK(sounds.back().sound.monfaction == mfaction_str_id(""));
}

/// The activity takes as long as JSON says, and the use costs a charge. Without one it refuses.
TEST_CASE("a massager starts its activity", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& toy = give("test_kit_massager");
    const auto& relax = toy.type->use_methods.begin()->second;

    CHECK(use({.tool = toy}) == 1);
    REQUIRE(you.has_activity(activity_id("ACT_VIBE")));
    CHECK(you.activity->moves_total == 1200);
    you.cancel_activity();

    toy.charges = 0;
    CHECK_FALSE(relax.can_call(you, toy, false, you.bub_pos()).success());
}

/// The field takes only digits. The hours that the player types set how long the training takes. No
/// number starts nothing, and a skill at the limit of the item cannot train.
TEST_CASE("training takes the hours that are typed", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& trainer = give("test_kit_trainer");
    const auto survival = skill_id("survival");

    CHECK(use({.tool = trainer}) == 0);
    CHECK_FALSE(you.has_activity(activity_id("ACT_TRAIN_SKILL")));
    for (const auto* const nothing : {"", "0", "-2"}) {
        CAPTURE(nothing);
        CHECK(use({.tool = trainer, .answers = {type_in(nothing)}}) == 0);
        CHECK_FALSE(you.has_activity(activity_id("ACT_TRAIN_SKILL")));
    }
    use({.tool = trainer, .answers = {type_in("2")}});
    REQUIRE(you.has_activity(activity_id("ACT_TRAIN_SKILL")));
    CHECK(you.activity->moves_total == 720000);
    CHECK(you.get_value("training_iuse_skill") == "survival");
    you.cancel_activity();

    you.set_skill_level(survival, 3);
    use({.tool = trainer});
    CHECK_FALSE(you.has_activity(activity_id("ACT_TRAIN_SKILL")));
    CHECK(said("using that."));
}

/// Only a fresh corpse of a zombie at the feet can be chosen. Cancelling leaves it alone.
TEST_CASE("a corpse is chosen to be enslaved", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    you.set_skill_level(skill_id("survival"), 5);
    you.set_skill_level(skill_id("firstaid"), 5);
    auto& kit = give("test_kit_scalpel");

    CHECK(use({.tool = kit}) == 0);
    CHECK(said("No suitable corpses"));

    get_map().add_item(you.bub_pos(), item::make_corpse(mtype_id("mon_zombie")));
    get_map().add_item(you.bub_pos(), item::make_corpse(mtype_id("mon_zombie")));
    CHECK(use({.tool = kit}) == 0);
    CHECK(said("Make love, not zlave."));
    CHECK(use({.tool = kit, .answers = {first_row()}}) == 3);
    CHECK(you.has_activity(activity_id("ACT_MAKE_ZLAVE")));
}

/// A belt is made only if the reload starts: not without a linkage of its kind, not without rounds,
/// and not if the choice is cancelled. The loose linkage is a copy that the belt does not take.
TEST_CASE("a refused or cancelled reload leaves no empty belt", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    const auto moves = you.get_moves();
    auto& loose = give("test_kit_loose_linkage");

    CHECK(use({.tool = loose}) == 0);
    CHECK(said("Insufficient ammunition to assemble"));
    CHECK_FALSE(carries("test_kit_belt"));

    auto& linkage = give("test_kit_linkage");
    use({.tool = linkage});
    CHECK(said("to reload your"));
    CHECK_FALSE(carries("test_kit_belt"));

    give("test_kit_round");
    use({.tool = linkage});
    CHECK_FALSE(carries("test_kit_belt"));
    CHECK(you.get_moves() == moves);

    use({.tool = linkage, .answers = {first_row()}});
    CHECK(carries("test_kit_belt"));
    CHECK(you.has_activity(activity_id("ACT_RELOAD")));
    CHECK(you.get_moves() == moves);
}

/// The rounds that the player set as favourite are offered in the menu, not taken without asking.
TEST_CASE("the player chooses the rounds for a belt, favourites too", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& linkage = give("test_kit_linkage");
    you.ammo_location = &give("test_kit_round");

    use({.tool = linkage});
    CHECK_FALSE(carries("test_kit_belt"));
    CHECK_FALSE(you.has_activity(activity_id("ACT_RELOAD")));

    use({.tool = linkage, .answers = {first_row()}});
    CHECK(carries("test_kit_belt"));
    CHECK(you.has_activity(activity_id("ACT_RELOAD")));
}

/// An NPC gets the belt and loads it without a menu.
TEST_CASE("an NPC assembles a belt", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& other = spawn_npc(you.bub_pos() + point(2, 0), "test_talker");
    auto& linkage = other.i_add(item::spawn(itype_id("test_kit_linkage"), calendar::turn));
    const auto assemble = [&] {
        const auto& name = linkage.type->use_methods.begin()->first;
        return linkage.type->invoke(other, linkage, other.bub_pos(), name);
    };
    CHECK(assemble() == 0);
    CHECK_FALSE(other.has_amount(itype_id("test_kit_belt"), 1));

    other.i_add(item::spawn(itype_id("test_kit_round"), calendar::turn));
    CHECK(assemble() == 0);
    CHECK(other.has_amount(itype_id("test_kit_belt"), 1));
    CHECK(other.as_character()->has_activity(activity_id("ACT_RELOAD")));
}

/// The copy of the crank takes another time and gives other charges than its base, as JSON says.
TEST_CASE("cranking takes as long as the options of the crank say", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    const auto id = GENERATE(as<std::string>{}, "test_kit_crank", "test_kit_crank_fast");
    CAPTURE(id);
    auto& crank = give(id);
    const auto& turn_crank = crank.type->use_methods.begin()->second;
    CHECK_FALSE(turn_crank.can_call(you, crank, false, you.bub_pos()).success());

    crank.put_in(item::spawn(itype_id("test_kit_battery"), calendar::turn));
    CHECK(turn_crank.can_call(you, crank, false, you.bub_pos()).success());
    CHECK(use({.tool = crank}) == 0);
    REQUIRE(you.has_activity(activity_id("ACT_HAND_CRANK")));
    CHECK(you.activity->moves_total == (id == "test_kit_crank" ? 720000 : 120000));
    you.cancel_activity();

    auto& battery = *crank.magazine_current();
    battery.ammo_set(battery.ammo_default(), battery.ammo_capacity());
    use({.tool = crank});
    CHECK(said("already charged"));
    CHECK_FALSE(you.has_activity(activity_id("ACT_HAND_CRANK")));
}

/// Each prompt still takes its answer after another item was used while it was open: a scale with
/// its own popup, a horn and a massager.
TEST_CASE("a prompt stays open over the use of another item", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& tent = give("test_kit_tent");
    auto& scale = give("test_kit_scale");
    auto& horn = give("test_kit_horn");
    auto& toy = give("test_kit_massager");
    const auto from = you.bub_pos();

    const auto others = answer{[&](const snapshot_t&) {
        invoke(scale);
        CHECK(invoke(horn) == 1);
        CHECK(invoke(toy) == 1);
        return client_screen_test::run_action("RIGHT");
    }};
    const auto close = answer{[](const snapshot_t&) { return escape(); }};
    CHECK(use({.tool = tent, .answers = {others, close}}) == 1);
    CHECK(get_map().furn(from + point(1, 0)) == furn_id("test_f_tent_door"));
    CHECK(said("You honk the test horn."));
    CHECK(you.has_activity(activity_id("ACT_VIBE")));
}

/// The tent leaves the inventory while the player chooses where to put it up. It goes up all the
/// same, as before.
TEST_CASE("a tent that vanishes at the prompt still goes up", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    auto& tent = give("test_kit_tent");
    const auto from = you.bub_pos();
    auto gone = detached_ptr<item>{};

    const auto take_away = answer{[&](const snapshot_t&) {
        gone = you.remove_item(tent);
        return client_screen_test::run_action("RIGHT");
    }};
    CHECK(use({.tool = tent, .answers = {take_away}}) == 1);
    CHECK(get_map().furn(from + point(1, 0)) == furn_id("test_f_tent_door"));
    CHECK_FALSE(carries("test_kit_tent"));
}

/// An instrument that leaves the hands stops at its next turn.
TEST_CASE("an instrument that is taken away stops", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    you.set_primary_weapon(item::spawn(itype_id("test_kit_flute"), calendar::turn));
    auto& flute = you.primary_weapon();
    use({.tool = flute});
    REQUIRE(flute.is_active());

    const auto gone = you.remove_item(flute);
    flute.type->tick(you, flute, you.bub_pos());
    CHECK_FALSE(flute.is_active());
    CHECK(said("You need to hold or wear"));
}

/// The corpse is taken from the ground while its menu is open. The work starts all the same and
/// costs its charges, as before.
TEST_CASE("a corpse that vanishes at the menu still starts the work", "[iuse][lua][lua_kit]") {
    auto& you = start_state();
    you.set_skill_level(skill_id("survival"), 5);
    you.set_skill_level(skill_id("firstaid"), 5);
    auto& kit = give("test_kit_scalpel");
    get_map().add_item(you.bub_pos(), item::make_corpse(mtype_id("mon_zombie")));
    auto gone = detached_ptr<item>{};

    const auto take_away = answer{[&](const snapshot_t& shown) {
        gone = get_map().i_rem(you.bub_pos(), items_at_feet().front());
        return first_row()(shown);
    }};
    CHECK(use({.tool = kit, .answers = {take_away}}) == 3);
    CHECK(you.has_activity(activity_id("ACT_MAKE_ZLAVE")));
}
