#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "game.h"
#include "game_client/client_memory.h"
#include "input.h"
#include "item.h"
#include "itype.h"
#include "map/map.h"
#include "map_helpers.h"
#include "mcp/client_screen_support.h"
#include "messages.h"
#include "npc.h"
#include "options_helpers.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <ranges>
#include <string>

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

struct use_options {
    item& tool;
    std::string keys = {};
};

/// Runs the only use of the item, pressing `keys` at its prompts and then cancelling.
auto use(const use_options& opts) -> int {
    const auto screen = client_screen_test::screen_guard{};
    auto reads = std::size_t{0};
    game_client::memory::set_input_provider([&](const int /*timeout*/) {
        const auto key = reads < opts.keys.size() ? static_cast<int>(opts.keys[reads]) : KEY_ESCAPE;
        REQUIRE(++reads < opts.keys.size() + 10);
        return input_event(key, input_event_t::keyboard);
    });
    const auto& name = opts.tool.type->use_methods.begin()->first;
    const auto used = opts.tool.type->invoke(get_avatar(), opts.tool, get_avatar().bub_pos(), name);
    game_client::memory::set_input_provider({});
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
    const auto fitted = std::ranges::count_if(contents, [](const item* it) {
        return it->is_armor() && it->has_flag(flag_id("FIT"));
    });
    const auto armor = std::ranges::count_if(contents, [](const item* it) {
        return it->is_armor();
    });
    REQUIRE(armor > 0);
    CHECK(fitted == (id == "test_kit_bag_fitted" ? armor : 0));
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
    CHECK(use({.tool = capsule, .keys = "l"}) == 0);
    CHECK(said("There is no square to spawn npc in!"));

    here.ter_set(east, ter_id("t_floor"));
    const auto moves = you.get_moves();
    CHECK(use({.tool = capsule, .keys = "l"}) == 1);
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
    CHECK(use({.tool = small, .keys = "l"}) == 0);
    CHECK(said("There is already furniture"));
    here.furn_set(from + point(2, 0), f_null);

    CHECK(use({.tool = small, .keys = "l"}) == 1);
    CHECK(here.furn(from + point(1, 0)) == furn_id("test_f_tent_door"));
    CHECK(here.furn(from + point(2, 0)) == furn_id("test_f_tent_floor"));
    CHECK(here.furn(from + point(3, 1)) == furn_id("test_f_tent_wall"));
    CHECK(here.furn(from + point(4, 0)) == f_null);

    auto& large = give("test_kit_tent_large");
    CHECK(use({.tool = large, .keys = "h"}) == 1);
    CHECK(here.furn(from + point(-1, 0)) == furn_id("test_f_tent_door"));
    CHECK(here.furn(from + point(-3, 0)) == furn_id("test_f_tent_center"));
    CHECK(here.furn(from + point(-5, 2)) == furn_id("test_f_tent_wall"));
}
