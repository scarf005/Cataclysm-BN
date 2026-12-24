#include "item_factory_test.h"

#include "cata_utility.h"
#include "catalua/lua_use_options.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "flag.h"
#include "item/item_action.h"
#include "item_factory.h"
#include "item_group.h"
#include "itype.h"
#include "json.h"
#include "map/mapdata.h"
#include "type_id.h"

#include <fstream>
#include <memory>
#include <ranges>
#include <sstream>
#include <string>
#include <tuple>

namespace item_factory_test {

namespace {
/// A use that does nothing. The factories in this test do not know the uses that Lua defines.
struct idle_use: public iuse_actor {
    explicit idle_use(const std::string& type): iuse_actor(type) {}
    auto load(const JsonObject& /*jo*/) -> void override {}
    auto use(player& /*who*/, item& /*it*/, bool /*is_tick*/, const tripoint_bub_ms& /*pos*/) const
        -> int override {
        return 0;
    }
    auto clone() const -> std::unique_ptr<iuse_actor> override {
        return std::make_unique<idle_use>(*this);
    }
};
} // namespace

/// A mod outside this repository may still name a use that is gone. It gets one message that says
/// what to write, and where, and the rest of its item loads.
TEST_CASE("a removed use action says what replaces it", "[item_factory]") {
    const auto removed = GENERATE(table<std::string, std::string>({
        {"music_player", R"("internal_name": "music_player")"},
        {"portal_link", R"(game.iuse_functions["portal_link"])"},
    }));
    const auto& [type, advice] = removed;
    CAPTURE(type);
    auto factory = Item_factory();
    const auto by_name = capture_debugmsg_during([&] {
        CHECK_FALSE(static_cast<bool>(factory.usage_from_string(type)));
    });
    CHECK_THAT(by_name, Catch::Contains(advice));

    const auto by_object = capture_debugmsg_during([&] {
        auto stream = std::istringstream(
            R"({"type": "GENERIC", "id": "test_removed_use", "name": "test item", "symbol": "*",
                "color": "white", "description": "", "use_action": { "type": ")"
            + type + R"(", "target": "test_rock", "charges_per_use": 1 } })");
        auto jsin = JsonIn(stream, "data/mods/some_mod/items.json");
        auto item = jsin.get_object();
        // The loader of the game reads `type` before this.
        item.allow_omitted_members();
        factory.load_generic(item, "some_mod");
    });
    CHECK_THAT(by_object, Catch::Contains(advice));
    CHECK_THAT(by_object, Catch::Contains("data/mods/some_mod/items.json"));
    CHECK_FALSE(by_object.contains("Invalid or misplaced field"));
}

/// An item that copies another one adds to its uses with `extend` and replaces them otherwise. The
/// base names its uses as text, as a list or not at all.
TEST_CASE("load_tool_use_action", "[item_factory]") {
    std::ifstream file(TEST_ITEM_JSON_FILENAME, std::ios::binary);
    JsonIn jsin(file);
    JsonObject all_test_items(jsin.get_object());
    Item_factory test_factory;
    test_factory.add_actor(std::make_unique<idle_use>(BASE_IUSE_ID));
    test_factory.add_actor(std::make_unique<idle_use>(TEST_IUSE_ID));

    JsonObject test_extends = all_test_items.get_object(TEST_MEMBER_EXTENDS);
    test_extends.allow_omitted_members();
    JsonObject test_sets = all_test_items.get_object(TEST_MEMBER_SETS);
    test_sets.allow_omitted_members();

    SECTION(BASE_MEMBER_IS_STRING) {
        JsonObject test_base_item = all_test_items.get_object(BASE_MEMBER_IS_STRING);
        test_base_item.allow_omitted_members();

        test_factory.load_tool(test_base_item, TEST_ITEM_SOURCE);

        SECTION(TEST_MEMBER_EXTENDS) {
            test_factory.load_tool(test_extends, TEST_ITEM_SOURCE);
            test_factory.finalize();

            const itype* test_item = get_item(test_factory, BASE_ITEM_NAME);
            REQUIRE(test_item->can_use(BASE_IUSE_ID));

            test_item = get_item(test_factory, TEST_ITEM_NAME);
            REQUIRE(test_item->can_use(BASE_IUSE_ID));
            REQUIRE(test_item->can_use(TEST_IUSE_ID));
        }

        SECTION(TEST_MEMBER_SETS) {
            test_factory.load_tool(test_sets, TEST_ITEM_SOURCE);
            test_factory.finalize();

            const itype* test_item = get_item(test_factory, BASE_ITEM_NAME);
            REQUIRE(test_item->can_use(BASE_IUSE_ID));

            test_item = get_item(test_factory, TEST_ITEM_NAME);
            REQUIRE(!test_item->can_use(BASE_IUSE_ID));
            REQUIRE(test_item->can_use(TEST_IUSE_ID));
        }

        // TODO: Implement delete if needed?
    }

    SECTION(BASE_MEMBER_IS_ARRAY) {
        JsonObject test_base_item = all_test_items.get_object(BASE_MEMBER_IS_ARRAY);
        test_base_item.allow_omitted_members();

        test_factory.load_tool(test_base_item, TEST_ITEM_SOURCE);

        SECTION(TEST_MEMBER_EXTENDS) {
            test_factory.load_tool(test_extends, TEST_ITEM_SOURCE);
            test_factory.finalize();

            const itype* test_item = get_item(test_factory, BASE_ITEM_NAME);
            REQUIRE(test_item->can_use(BASE_IUSE_ID));

            test_item = get_item(test_factory, TEST_ITEM_NAME);
            REQUIRE(test_item->can_use(BASE_IUSE_ID));
            REQUIRE(test_item->can_use(TEST_IUSE_ID));
        }

        SECTION(TEST_MEMBER_SETS) {
            test_factory.load_tool(test_sets, TEST_ITEM_SOURCE);
            test_factory.finalize();

            const itype* test_item = get_item(test_factory, BASE_ITEM_NAME);
            REQUIRE(test_item->can_use(BASE_IUSE_ID));

            test_item = get_item(test_factory, TEST_ITEM_NAME);
            REQUIRE(!test_item->can_use(BASE_IUSE_ID));
            REQUIRE(test_item->can_use(TEST_IUSE_ID));
        }

        // TODO: Implement delete if needed?
    }

    SECTION(BASE_MEMBER_MISSING) {
        JsonObject test_base_item = all_test_items.get_object(BASE_MEMBER_MISSING);
        test_base_item.allow_omitted_members();

        test_factory.load_tool(test_base_item, TEST_ITEM_SOURCE);

        SECTION(TEST_MEMBER_EXTENDS) {
            test_factory.load_tool(test_extends, TEST_ITEM_SOURCE);
            test_factory.finalize();

            const itype* test_item = get_item(test_factory, BASE_ITEM_NAME);
            REQUIRE(test_item->has_use() == false);

            test_item = get_item(test_factory, TEST_ITEM_NAME);
            REQUIRE(test_item->can_use(TEST_IUSE_ID));
        }

        SECTION(TEST_MEMBER_SETS) {
            test_factory.load_tool(test_sets, TEST_ITEM_SOURCE);
            test_factory.finalize();

            const itype* test_item = get_item(test_factory, BASE_ITEM_NAME);
            REQUIRE(test_item->has_use() == false);

            test_item = get_item(test_factory, TEST_ITEM_NAME);
            REQUIRE(test_item->can_use(TEST_IUSE_ID));
        }
    }


    all_test_items.allow_omitted_members();
    file.close();
}

/// An item can give its use a name of its own, as music players do with `transform`. A name that
/// neither a use nor an item has is still a mistake.
TEST_CASE("an item action needs an item with a use of its name", "[item_factory]") {
    auto& generator = item_action_generator::generator();
    const auto check = [&] {
        return capture_debugmsg_during([&] { generator.check_consistency(); });
    };
    REQUIRE(generator.action_exists("music_player"));
    REQUIRE_FALSE(item_controller->has_iuse("music_player"));
    CHECK(check().empty());

    const auto restore = on_out_of_scope([&, saved = generator] { generator = saved; });
    auto stream = std::istringstream(R"([{ "id": "music_palyer", "name": "Listen to music" }])");
    auto jsin = JsonIn(stream);
    jsin.start_array();
    generator.load_item_action(jsin.get_object());
    CHECK_THAT(check(), Catch::Contains("Item action \"music_palyer\" isn't known"));
}

/// Checks that every item with prying quality offers the "Pry crate, window or door" action.
/// Door examine and the activate menu look only for that action, so a crash axe (prying 2) could
/// not pry (#10930). Walks every loaded item type with PRY >= 1, e.g. crash_axe, and expects the
/// CROWBAR use.
TEST_CASE("items_with_prying_quality_can_pry", "[item_factory]") {
    using namespace std::views;
    const auto pry = quality_id("PRY");
    const auto has_pry = [&](const itype* type) -> bool {
        return type->qualities.contains(pry) && type->qualities.at(pry) > 0;
    };
    for (const auto* type : item_controller->all() | filter(has_pry)) {
        CAPTURE(type->get_id());
        CHECK(type->can_use("CROWBAR"));
    }
}

/// Checks that every tool deployed as furniture without ammo is used up when deployed and comes
/// back when the furniture is taken down. Using a tool consumes its charges, and only
/// DESTROY_ON_DECHARGE removes a tool with no ammo, so a deployed folding chair stayed in the
/// player's hands (#8037). Walks every loaded TOOL with the deploy_furn action and no ammo type,
/// e.g. chair_folding, and expects the flag and a deconstruct drop of the tool, e.g.
/// f_chair_folding drops chair_folding.
TEST_CASE("deployable_tools_are_used_up", "[item_factory]") {
    using namespace std::views;
    const auto deploys_without_ammo = [](const itype* type) -> bool {
        return type->tool && type->tool->ammo_id.empty() && type->can_use("deploy_furn");
    };
    for (const auto* type : item_controller->all() | filter(deploys_without_ammo)) {
        CAPTURE(type->get_id());
        CHECK(type->has_flag(flag_DESTROY_ON_DECHARGE));
        const auto furniture = cata::use_option_texts(
            {.type = *type, .action = "deploy_furn", .option = "furn_type"});
        REQUIRE(furniture.size() == 1);
        const auto& deconstruct = furn_str_id(furniture.front()).obj().deconstruct;
        CHECK(deconstruct.can_do);
        CHECK(item_group::group_contains_item(deconstruct.drop_group, type->get_id()));
    }
}

auto get_item(Item_factory& test_factory, const std::string& name) -> const itype* {
    std::vector<const itype*> test_items = test_factory.find([&name](const itype& item) {
        return item.get_id() == itype_id(name);
    });

    REQUIRE(test_items.size() == 1);
    return test_items[0];
}

} // namespace item_factory_test
