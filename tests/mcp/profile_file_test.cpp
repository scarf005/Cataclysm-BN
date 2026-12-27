#include "cata_utility.h"
#include "catch/catch.hpp"
#include "engine_client/profile_options.h"
#include "options.h"
#include "preload_config.h"
#include "utils/path_info.h"
#include "utils/unread_files.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace {

namespace ec = engine_client;
using nlohmann::json;

/// A config folder of its own, with the options as they are now. The server of the tests has no
/// profile, so it refuses every change of one.
struct profile_folder {
    profile_folder() {
        REQUIRE(std::filesystem::create_directory(dir));
        PATH_INFO::set_config_dir(dir);
        REQUIRE(get_options().save());
    }
    profile_folder(const profile_folder&) = delete;
    auto operator=(const profile_folder&) -> profile_folder& = delete;
    ~profile_folder() {
        ec::assume_profile_server(std::nullopt);
        get_options().get_option("AUTO_PICKUP").setValue(auto_pickup);
        get_options().cache_to_globals();
        PATH_INFO::set_config_dir(config);
        PATH_INFO::set_options(options);
        PATH_INFO::set_autopickup(autopickup);
        auto error = std::error_code{};
        std::filesystem::remove_all(dir, error);
    }
    auto text() const -> std::string { return whole_file(PATH_INFO::options()); }
    auto put(const json& rows) const -> void { std::ofstream(PATH_INFO::options()) << rows; }

    std::string config = PATH_INFO::config_dir();
    std::string options = PATH_INFO::options();
    std::string autopickup = PATH_INFO::autopickup();
    std::string auto_pickup = get_options().get_option("AUTO_PICKUP").getValue(true);
    std::string dir = PATH_INFO::user_dir() + "profile_file_test/";
};

auto value_of(const json& rows, const std::string_view id) -> std::optional<std::string> {
    const auto found = std::ranges::find_if(rows, [&](const auto& row) {
        return row.at("name") == id;
    });
    return found == rows.end() ? std::nullopt : std::optional{found->at("value").get<std::string>()};
}

} // namespace

/// The menus and shortcuts all save through these two functions. With a server that owns the
/// profile, a change that it refuses must not reach the file by another way. Without one the engine
/// writes the file as BN does.
TEST_CASE("only the owner of the profile writes a changed option", "[options][profile_file]") {
    const auto folder = profile_folder();
    const auto before = folder.text();
    auto& option = get_options().get_option("AUTO_PICKUP");
    option.setNext();

    ec::assume_profile_server(true);
    CHECK_FALSE(ec::save_profile_options({"AUTO_PICKUP"}));
    CHECK_FALSE(get_options().save());
    CHECK(folder.text() == before);
    // Another option has not changed, so there is nothing to ask for.
    CHECK(ec::save_profile_options({"SAFEMODE"}));

    ec::assume_profile_server(false);
    CHECK(ec::save_profile_options({"AUTO_PICKUP"}));
    CHECK(value_of(json::parse(folder.text()), "AUTO_PICKUP") == option.getValue(true));
}

/// A start must not replace what the server keeps. It adds only what the file lacks, as after an
/// update, and leaves a complete file alone. The entries of an unknown mod stay as they are.
TEST_CASE("a start keeps the profile of the server", "[options][profile_file]") {
    const auto folder = profile_folder();
    const auto whole = json::parse(folder.text());
    const auto unknown = json{{"name", "GONE_MOD_OPTION"}, {"value", "keep"}, {"extra", 42}};
    auto rows = json::array({unknown});
    for (auto row : whole) {
        if (row.at("name") == "AUTO_PICKUP") { continue; }
        // The game takes the default for a sound pack that is not there.
        if (row.at("name") == "SOUNDPACKS") { row["value"] = "gone_pack"; }
        rows.push_back(row);
    }
    folder.put(rows);

    ec::assume_profile_server(true);
    ec::settle_profile();
    const auto settled = folder.text();
    const auto now = json::parse(settled);
    REQUIRE(now.size() == rows.size() + 1);
    CHECK(std::equal(rows.begin(), rows.end(), now.begin()));
    CHECK(value_of(now, "AUTO_PICKUP") == folder.auto_pickup);
    ec::settle_profile();
    CHECK(folder.text() == settled);

    // A first start has no file yet.
    std::filesystem::remove(PATH_INFO::options());
    ec::settle_profile();
    CHECK(json::parse(folder.text()).size() == whole.size());
}

/// The compute acceleration is in two files. preload.json is read first, but the options decide, so
/// a start writes it again if it was lost or if the program ended between the two.
TEST_CASE("a start repairs the preload file from the options", "[options][profile_file]") {
    const auto folder = profile_folder();
    const auto good = whole_file(PATH_INFO::preload());
    for (const auto* const bad : {"", R"({"compute_acceleration":"gpu_software"})"}) {
        CAPTURE(bad);
        std::filesystem::remove(PATH_INFO::preload());
        if (*bad != '\0') { std::ofstream(PATH_INFO::preload()) << bad; }
        ec::assume_profile_server(true);
        ec::settle_profile();
        CHECK(whole_file(PATH_INFO::preload()) == good);
    }
}

/// A profile from another display can lack the terminal sizes. Fill the gap in menu order so
/// the saved list still matches the catalog, including the metadata of existing rows.
TEST_CASE("a start fills gaps in an ordered profile", "[options][profile_file]") {
    const auto folder = profile_folder();
    auto whole = json::parse(folder.text());
    whole.front()["extra"] = 42;
    auto rows = json::array();
    for (const auto& row : whole) {
        if (row.at("name") != "TERMINAL_X" && row.at("name") != "TERMINAL_Y") {
            rows.push_back(row);
        }
    }
    REQUIRE(rows.size() + 2 == whole.size());
    folder.put(rows);
    ec::assume_profile_server(true);
    ec::settle_profile();
    CHECK((json::parse(folder.text()) == whole));
}
