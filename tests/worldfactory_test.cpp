#include "cata_utility.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "debug.h"
#include "engine_client/world_profile.h"
#include "filesystem.h"
#include "game/mod_load_order.h"
#include "options.h"
#include "utils/path_info.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <ostream>
#include <set>
#include <string>

TEST_CASE("finding_the_core_skips_missing_mods", "[world][missing_mod]") {
    const auto missing = mod_id("not_installed_for_test");
    const auto core = mod_id("bn");
    auto order = std::vector<mod_id>{missing, core, missing};
    const auto warning = capture_debugmsg_during([&] { order = normalize_mod_load_order(order); });
    CHECK(warning.empty());
    CHECK(order == std::vector<mod_id>{core, missing});
}

/// Change a known option with an uninstalled mod's setting on disk. Its value and metadata
/// must be available when the mod returns, and an option save must not rewrite the mod list.
TEST_CASE("saving_world_options_keeps_uninstalled_mod_settings", "[world][missing_mod]") {
    auto info = WORLDINFO("missing_mod_options");
    REQUIRE_FALSE(dir_exist(info.folder_path()));
    REQUIRE(assure_dir_exist(info.folder_path()));
    const auto cleanup = on_out_of_scope([&] { CHECK(remove_tree(info.folder_path())); });
    const auto file = info.folder_path() + "/" + PATH_INFO::worldoptions();
    const auto mods = info.folder_path() + "/mods.json";
    const auto unknown =
        nlohmann::json{{"name", "MISSING_MOD_OPTION"}, {"value", "only here"}, {"extra", 7}};
    REQUIRE(write_to_file(
        file, [&](std::ostream& out) { out << nlohmann::json::array({unknown}).dump(); }, "test"));
    const auto order = R"([ "bn", "not_installed_for_test" ])";
    REQUIRE(write_to_file(mods, [&](std::ostream& out) { out << order; }, "test"));
    REQUIRE(info.load_options());
    info.WORLD_OPTIONS.at("CITY_SIZE").setValue(4);
    REQUIRE(info.save());
    const auto saved = nlohmann::json::parse(read_entire_file(file));
    CHECK(std::ranges::contains(saved, unknown));
    CHECK(read_entire_file(mods) == order);
    REQUIRE(info.load_options());
    CHECK(info.WORLD_OPTIONS.at("CITY_SIZE").getValue() == "4");
}

/// World drafts use the same defaults, bounds and choices as the native option page.
TEST_CASE("world_window_uses_the_engine_options", "[world][world_profile]") {
    const auto defaults = get_options().get_world_defaults();
    const auto definitions = engine_client::world_options();
    auto seen = std::set<std::string>{};
    for (const auto& option : definitions) {
        const auto id = option.at("id").get<std::string>();
        REQUIRE(seen.insert(id).second);
        const auto& value = defaults.at(id);
        CHECK(option.at("default") == value.getValue(true));
        CHECK(option.at("title") == value.getMenuText());
        if (id == "CITY_SIZE") {
            CHECK(option.at("type") == "int");
            CHECK(option.at("min") == 0);
            CHECK(option.at("max") == 16);
        }
        if (id == "WORLD_END") {
            CHECK(option.at("type") == "select");
            CHECK(option.at("items").size() == value.getItems().size());
            CHECK(option.at("earlier").at(0).at("id") == "DELETE_WORLD");
        }
    }
    CHECK(seen.contains("CITY_SIZE"));
    CHECK(seen.contains("WORLD_END"));
}

TEST_CASE(
    "world reset preserves the save format without retaining saved data",
    "[world][save][world_reset]") {
    const auto format = GENERATE(save_format::V1, save_format::V2_COMPRESSED_SQLITE3);
    CAPTURE(format);

    const auto original_savedir = PATH_INFO::savedir();
    const auto test_savedir = original_savedir + "world_reset/";
    REQUIRE_FALSE(dir_exist(test_savedir));
    REQUIRE(assure_dir_exist(test_savedir));
    const auto cleanup = on_out_of_scope([&]() {
        PATH_INFO::set_savedir(original_savedir);
        CHECK(remove_tree(test_savedir));
    });
    PATH_INFO::set_savedir(test_savedir);

    auto info = WORLDINFO{};
    info.world_name = "reset_world";
    info.world_save_format = format;
    info.WORLD_OPTIONS["WORLD_END"].setValue("reset");
    info.active_mod_order = {mod_id("test_data")};
    REQUIRE(info.save());

    const auto save = save_t::from_save_id("Reset survivor");
    const auto omt = tripoint_abs_omt{1, 2, 0};
    const auto read_map = [](JsonIn& json) { CHECK(json.get_string() == "old map"); };
    {
        auto saved_world = world{&info};
        saved_world.allow_saves();
        REQUIRE(saved_world.write_to_file(save.base_path() + ".sav", [](std::ostream& out) {
            out << "{}";
        }));
        REQUIRE(saved_world.write_map_omt("", omt, [](std::ostream& out) {
            out << R"("old map")";
        }));
        REQUIRE(saved_world.read_map_omt("", omt, read_map));
    }

    auto factory = worldfactory{};
    factory.init();
    auto* loaded = factory.get_world(info.world_name);
    REQUIRE(loaded != nullptr);
    REQUIRE(loaded->world_save_format == format);
    REQUIRE(loaded->save_exists(save));

    SECTION("reset retains metadata and removes saved data after rediscovery") {
        factory.delete_world(info.world_name, false);
        CHECK(loaded->world_saves.empty());
        CHECK(dir_exist(info.folder_path()));
        CHECK(file_exist(info.folder_path() + "/map.sqlite3")
              == (format == save_format::V2_COMPRESSED_SQLITE3));

        factory.init();
        loaded = factory.get_world(info.world_name);
        REQUIRE(loaded != nullptr);
        CHECK(loaded->world_save_format == format);
        CHECK(loaded->world_saves.empty());
        CHECK(loaded->WORLD_OPTIONS.at("WORLD_END").getValue() == "reset");
        CHECK(loaded->active_mod_order == info.active_mod_order);

        auto reset_world = world{loaded};
        reset_world.allow_saves();
        CHECK_FALSE(reset_world.read_map_omt("", omt, read_map));
        REQUIRE(reset_world.write_map_omt("", omt, [](std::ostream& out) {
            out << R"("new map")";
        }));
        CHECK(reset_world.read_map_omt("", omt, [](JsonIn& json) {
            CHECK(json.get_string() == "new map");
        }));
    }

    SECTION("deleting a world does not recreate its metadata") {
        factory.delete_world(info.world_name, true);
        CHECK_FALSE(dir_exist(info.folder_path()));
        CHECK_FALSE(factory.has_world(info.world_name));
        factory.init();
        CHECK_FALSE(factory.has_world(info.world_name));
    }
}

/// Checks the save list of a world after a crash.
/// A crash during a save can leave a "<name>.sav.<pid>.temp" file next to "<name>.sav".
/// The test writes both files for "Temp survivor". worldfactory::init must list one save.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/7615
TEST_CASE("lists a save once when a temp save file is left over", "[world][save]") {
    const auto original_savedir = PATH_INFO::savedir();
    const auto test_savedir = original_savedir + "world_temp_save/";
    REQUIRE_FALSE(dir_exist(test_savedir));
    REQUIRE(assure_dir_exist(test_savedir));
    const auto cleanup = on_out_of_scope([&]() {
        PATH_INFO::set_savedir(original_savedir);
        CHECK(remove_tree(test_savedir));
    });
    PATH_INFO::set_savedir(test_savedir);

    auto info = WORLDINFO{};
    info.world_name = "temp_save_world";
    info.world_save_format = save_format::V1;
    info.active_mod_order = {mod_id("test_data")};
    REQUIRE(info.save());
    const auto save = save_t::from_save_id("Temp survivor");
    auto saved_world = world{&info};
    saved_world.allow_saves();
    const auto write_empty = [](std::ostream& out) { out << "{}"; };
    REQUIRE(saved_world.write_to_file(save.base_path() + ".sav", write_empty));
    REQUIRE(saved_world.write_to_file(save.base_path() + ".sav.123.temp", write_empty));

    auto factory = worldfactory{};
    factory.init();
    const auto* loaded = factory.get_world(info.world_name);
    REQUIRE(loaded != nullptr);
    CHECK(loaded->world_saves.size() == 1);
}

TEST_CASE("a world without readable options is not deleted at its end", "[world][save]") {
    const auto original_savedir = PATH_INFO::savedir();
    const auto test_savedir = original_savedir + "world_options/";
    REQUIRE_FALSE(dir_exist(test_savedir));
    REQUIRE(assure_dir_exist(test_savedir));
    const auto cleanup = on_out_of_scope([&]() {
        PATH_INFO::set_savedir(original_savedir);
        CHECK(remove_tree(test_savedir));
    });
    PATH_INFO::set_savedir(test_savedir);

    auto info = WORLDINFO{};
    info.world_name = "options_world";
    REQUIRE(info.save());
    // A folder with neither options nor a save is no world.
    const auto put = [](const std::string& path, const std::string& text) {
        REQUIRE(write_to_file(path, [&](std::ostream& out) { out << text; }, "test"));
    };
    put(info.folder_path() + "/master.gsav", "{}");
    const auto options = info.folder_path() + "/" + PATH_INFO::worldoptions();
    const auto kept = options + ".unreadable";
    auto factory = worldfactory{};
    const auto check_asks = [&] {
        factory.init();
        const auto* loaded = factory.get_world(info.world_name);
        REQUIRE(loaded != nullptr);
        CHECK(loaded->WORLD_OPTIONS.at("WORLD_END").getValue() == "query");
    };

    SECTION("missing") {
        REQUIRE(remove_file(options));
        check_asks();
        CHECK(file_exist(options));
        CHECK_FALSE(file_exist(kept));
    }
    SECTION("damaged") {
        put(options, "[{ first");
        CHECK_FALSE(capture_debugmsg_during(check_asks).empty());
        // It stays until something else is saved, and then a copy does.
        CHECK(read_entire_file(options) == "[{ first");
        CHECK(factory.get_world(info.world_name)->save());
        CHECK(read_entire_file(kept) == "[{ first");
        factory.init();
        CHECK(factory.get_world(info.world_name)->load_options());
    }
}
