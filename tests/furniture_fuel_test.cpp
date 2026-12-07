#include "../src/map/map.h"
#include "../src/map/mapdata.h"
#include "avatar.h"
#include "catch/catch.hpp"
#include "game.h"
#include "iexamine.h"
#include "inventory.h"
#include "item.h"
#include "itype.h"
#include "math/point.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>

/// Checks that a furniture tool accepts and uses every item of its ammo type. A player could
/// not load coal into a rock forge, because the forge only knew charcoal, the default item of
/// its ammo type. `test_f_fuel_forge` uses `test_fuel_forge_tool` with ammo type `test_fuel`.
/// The test puts 50 `test_fuel_alt` (not the default item) in the forge. It expects the reload
/// list to show it, the crafting inventory to count 50 charges, and crafting to use 20 of them.
/// A direct use of the forge tool (5 charges for each use) then uses 5 more.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/10973
TEST_CASE("uses every fuel of the ammo type of a furniture tool", "[crafting][furniture]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto forge = you.bub_pos() + point_east;
    g->m.furn_set(forge, furn_str_id("test_f_fuel_forge"));
    g->m.add_item(forge, item::spawn("test_fuel_alt", calendar::turn, 50));

    const auto ammo = g->m.furn(forge)->crafting_ammo_item_types();
    CHECK(std::ranges::any_of(ammo, [](const itype& t) {
        return t.get_id() == itype_id("test_fuel_alt");
    }));

    you.invalidate_crafting_inventory();
    CHECK(you.crafting_inventory().charges_of(itype_id("test_fuel_forge_tool")) == 50);

    auto quantity = 20;
    g->m.use_charges(you.bub_pos(), 1, itype_id("test_fuel_forge_tool"), quantity);
    CHECK(quantity == 0);
    REQUIRE(g->m.i_at(forge).size() == 1);
    CHECK(g->m.i_at(forge).only_item().charges == 30);

    iexamine::use_furn_fake_item(you, forge);
    REQUIRE(g->m.i_at(forge).size() == 1);
    CHECK(g->m.i_at(forge).only_item().charges == 25);
}

/// Checks that the reload capacity of a furniture tool counts every fuel of its ammo type.
/// A forge full of charcoal took the same amount of coal again. `test_f_fuel_forge` holds 5 L.
/// The test puts 150 `test_fuel_main` (3.75 L) in it and expects room for 50 `test_fuel_alt`
/// (1.25 L).
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/10973
TEST_CASE("counts every fuel in the reload capacity of a furniture tool", "[crafting][furniture]") {
    clear_all_state();
    auto& you = get_avatar();
    const auto forge = you.bub_pos() + point_east;
    g->m.furn_set(forge, furn_str_id("test_f_fuel_forge"));
    g->m.add_item(forge, item::spawn("test_fuel_main", calendar::turn, 150));

    CHECK(iexamine::reload_furniture_capacity(forge, *itype_id("test_fuel_alt")) == 50);
}
