#include "avatar.h"
#include "catch/catch.hpp"
#include "coordinates.h"
#include "data_vars_cvt.h"
#include "fstream_utils.h"
#include "game.h"
#include "item.h"
#include "map/map.h"
#include "map/mapbuffer.h"
#include "map/mapbuffer_registry.h"
#include "map_helpers.h"
#include "player_helpers.h"
#include "state_helpers.h"
#include "units_angle.h"
#include "world.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ranges>
#include <string>

namespace fs = std::filesystem;

namespace {

/// The mean time of one call of `f` in `count` calls, in nanoseconds.
template <typename F> auto mean_ns(const int count, F&& f) -> double {
    const auto start = std::chrono::steady_clock::now();
    for (auto i = 0; i < count; ++i) { f(); }
    const auto total = std::chrono::steady_clock::now() - start;
    return std::chrono::duration<double, std::nano>(total).count() / count;
}

/// The character save in the world folder `dir`.
auto save_in(const fs::path& dir) -> save_t {
    const auto files = fs::directory_iterator(dir);
    const auto found = std::ranges::find_if(files, [](const fs::directory_entry& e) {
        return e.path().extension() == ".sav";
    });
    REQUIRE(found != std::ranges::end(files));
    return save_t::from_base_path(found->path().stem().string());
}

} // namespace

/// Times small JSON parses that the game runs during play, to compare JSON readers between two
/// builds. It parses an int item variable through data_vars::json_converter, a tripoint through
/// deserialize_wrapper, and a backpack with a rock through deserialize(). It appends lines
/// "<case> <ns per parse>" to the file that CATA_BENCH_PARSE_OUT names. The [.] tag leaves it
/// out of the normal test run.
TEST_CASE("bench_small_json_parse", "[.][bench_json_parse]") {
    const auto* const out_path = std::getenv("CATA_BENCH_PARSE_OUT");
    REQUIRE(out_path != nullptr);
    auto out = std::ofstream(out_path, std::ios::app);

    const auto var_text = std::string("12345");
    auto var = 0;
    out << "item_var_int " << mean_ns(200000, [&] {
        data_vars::json_converter<int>{}(var_text, var);
    }) << "\n";
    CHECK(var == 12345);

    const auto point_text = std::string("[12,-34,0]");
    auto p = tripoint_bub_ms::zero();
    out << "tripoint " << mean_ns(200000, [&] {
        deserialize_wrapper([&](JsonIn& jsin) { p.deserialize(jsin); }, point_text);
    }) << "\n";
    CHECK(p == tripoint_bub_ms(12, -34, 0));

    auto backpack = item::spawn(itype_id("test_backpack"));
    backpack->put_in(item::spawn(itype_id("test_rock")));
    const auto item_text = serialize(*backpack);
    out << "item " << mean_ns(20000, [&] {
        auto copy = item::spawn(itype_id("test_rock"));
        deserialize(*copy, item_text);
    }) << "\n";
}

/// Saves the game in the legacy file layout and copies the world folder to the folder that
/// CATA_BENCH_SAVE_OUT names. If CATA_BENCH_SAVE_IN names a world folder, it first copies that
/// folder into the world and loads its character. Else it saves a new game with items, a monster,
/// an NPC and a vehicle near the avatar. A CI job loads the save of one build with the other build
/// and compares the saved files, to check that both builds read saves the same way. The [.] tag
/// leaves it out of the normal test run.
TEST_CASE("bench_save_compat", "[.][bench_save]") {
    const auto* const in = std::getenv("CATA_BENCH_SAVE_IN");
    const auto* const out = std::getenv("CATA_BENCH_SAVE_OUT");
    REQUIRE(out != nullptr);
    auto* const w = g->get_active_world();
    w->info->world_save_format = save_format::V1;
    REQUIRE(w->assure_dir_exist("maps"));
    const auto world_dir = fs::path(w->info->folder_path());

    if (in != nullptr) {
        fs::copy(in, world_dir, fs::copy_options::recursive | fs::copy_options::overwrite_existing);
        // Drop the overmaps and submaps in memory, so that the load reads them from the files.
        g->setup(false);
        MAPBUFFER.clear();
        REQUIRE(g->load(save_in(world_dir)));
    } else {
        clear_all_state();
        auto& you = get_avatar();
        auto& here = get_map();
        auto backpack = item::spawn(itype_id("test_backpack"));
        backpack->put_in(item::spawn(itype_id("test_rock")));
        you.wear_item(std::move(backpack), false);
        here.add_item(you.bub_pos() + point(2, 0), item::spawn(itype_id("test_2x4")));
        spawn_test_monster("mon_test_bash", you.bub_pos() + point(4, 0));
        spawn_npc(you.bub_pos() + point(0, 3), "test_talker");
        REQUIRE(
            here.add_vehicle(
                vproto_id("bicycle_test"), you.bub_pos() + point(-4, 0), 0_degrees, 0, 0)
            != nullptr);
    }
    REQUIRE(g->save(false));

    fs::remove_all(out);
    fs::copy(world_dir, out, fs::copy_options::recursive);
}
