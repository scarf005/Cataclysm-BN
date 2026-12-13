#include "cata_utility.h"
#include "catch/catch.hpp"
#include "filesystem.h"
#include "fstream_utils.h"
#include "init.h"
#include "json.h"
#include "mapgen/mapgen.h"
#include "type_id.h"
#include "utils/path_info.h"

#include <memory>
#include <string>
#include <vector>

TEST_CASE("connects_to", "[mapgen][connects]") {
    // connects_to returns true if a given oter connects to a given cardinal
    // compass direction, identified by an integer, clockwise from 0:North

    int north = 0;
    int east = 1;
    int south = 2;
    int west = 3;

    // oter suffixes must be one of the following (order matters):
    // ne, ns, es, nes, wn, ew, new, sw, nsw, esw, nesw

    SECTION("two-way connections") {
        // North/South
        CHECK(connects_to(oter_id("sewer_ns"), north));
        CHECK_FALSE(connects_to(oter_id("sewer_ns"), east));
        CHECK(connects_to(oter_id("sewer_ns"), south));
        CHECK_FALSE(connects_to(oter_id("sewer_ns"), west));

        // East/West
        CHECK_FALSE(connects_to(oter_id("sewer_ew"), north));
        CHECK(connects_to(oter_id("sewer_ew"), east));
        CHECK_FALSE(connects_to(oter_id("sewer_ew"), south));
        CHECK(connects_to(oter_id("sewer_ew"), west));

        // North/East
        CHECK(connects_to(oter_id("sewer_ne"), north));
        CHECK(connects_to(oter_id("sewer_ne"), east));
        CHECK_FALSE(connects_to(oter_id("sewer_ne"), south));
        CHECK_FALSE(connects_to(oter_id("sewer_ne"), west));

        // East/South
        CHECK_FALSE(connects_to(oter_id("sewer_es"), north));
        CHECK(connects_to(oter_id("sewer_es"), east));
        CHECK(connects_to(oter_id("sewer_es"), south));
        CHECK_FALSE(connects_to(oter_id("sewer_es"), west));

        // South/West
        CHECK_FALSE(connects_to(oter_id("sewer_sw"), north));
        CHECK_FALSE(connects_to(oter_id("sewer_sw"), east));
        CHECK(connects_to(oter_id("sewer_sw"), south));
        CHECK(connects_to(oter_id("sewer_sw"), west));

        // West/North
        CHECK(connects_to(oter_id("sewer_wn"), north));
        CHECK_FALSE(connects_to(oter_id("sewer_wn"), east));
        CHECK_FALSE(connects_to(oter_id("sewer_wn"), south));
        CHECK(connects_to(oter_id("sewer_wn"), west));
    }

    SECTION("three-way connections") {
        // North/East/South
        CHECK(connects_to(oter_id("sewer_nes"), north));
        CHECK(connects_to(oter_id("sewer_nes"), east));
        CHECK(connects_to(oter_id("sewer_nes"), south));
        CHECK_FALSE(connects_to(oter_id("sewer_nes"), west));

        // East/South/West
        CHECK_FALSE(connects_to(oter_id("sewer_esw"), north));
        CHECK(connects_to(oter_id("sewer_esw"), east));
        CHECK(connects_to(oter_id("sewer_esw"), south));
        CHECK(connects_to(oter_id("sewer_esw"), west));

        // South/West/North
        CHECK(connects_to(oter_id("sewer_nsw"), north));
        CHECK_FALSE(connects_to(oter_id("sewer_nsw"), east));
        CHECK(connects_to(oter_id("sewer_nsw"), south));
        CHECK(connects_to(oter_id("sewer_nsw"), west));

        // West/North/East
        CHECK(connects_to(oter_id("sewer_new"), north));
        CHECK(connects_to(oter_id("sewer_new"), east));
        CHECK_FALSE(connects_to(oter_id("sewer_new"), south));
        CHECK(connects_to(oter_id("sewer_new"), west));
    }

    SECTION("four-way connections") {
        // North/East/South/West
        CHECK(connects_to(oter_id("sewer_nesw"), north));
        CHECK(connects_to(oter_id("sewer_nesw"), east));
        CHECK(connects_to(oter_id("sewer_nesw"), south));
        CHECK(connects_to(oter_id("sewer_nesw"), west));
    }
}

namespace {

/// 24 rows of 24 "é" then 24 `right_key`; `last` replaces the JSON of the last row.
auto rows_json(const std::string& right_key, const std::string& last = "") -> std::string {
    auto row = std::string{};
    for (auto i = 0; i < 24; i++) { row += "é"; }
    for (auto i = 0; i < 24; i++) { row += right_key; }
    auto json = std::string{"["};
    for (auto i = 0; i < 24; i++) {
        json += (i == 0 ? "" : ",") + (i == 23 && !last.empty() ? last : '"' + row + '"');
    }
    return json + "]";
}

/// Sets up both functions of a 2x1 mapgen with `rows`, sharing `cache` as the parallel
/// setup does.
auto setup_two_omt_mapgen(const std::string& rows, mapgen_rows_cache& cache) -> void {
    const auto path = PATH_INFO::user_dir() + "mapgen_rows_" + get_pid_string() + ".json";
    const auto cleanup = on_out_of_scope([&path]() { remove_file(path); });
    REQUIRE(write_to_file(path, [&rows](std::ostream& out) {
        out << R"({ "method": "json", "object": { "terrain": { "é": "t_floor", ".": "t_grass" },)"
            << R"( "rows": )" << rows << " } }";
    }));
    auto jsin = JsonIn(find_json_dom(path), path);
    const auto jo = jsin.get_object();
    const auto load = [&](const int x) {
        return std::dynamic_pointer_cast<mapgen_function_json_base>(
            load_mapgen_function(jo, point_rel_omt(x, 0), point_rel_omt(2, 1)));
    };
    const auto left = load(0);
    const auto right = load(1);
    REQUIRE(left);
    REQUIRE(right);
    left->setup_common(&cache);
    right->setup_common(&cache);
}

} // namespace

/// Multi-OMT mapgens read "rows" once per file setup: the right OMT reuses the rows the left
/// read. The cache must keep UTF-8 as read, reused rows must still raise their source errors,
/// and a read that fails partway must not leave partial rows behind.
TEST_CASE("multi_omt_mapgen_reuses_rows", "[mapgen]") {
    auto cache = mapgen_rows_cache{};
    SECTION("valid rows set up both OMTs from one read") {
        CHECK_NOTHROW(setup_two_omt_mapgen(rows_json("."), cache));
        REQUIRE(cache.size() == 1);
        CHECK(cache.begin()->second.size() == 24);
        CHECK(cache.begin()->second.front().starts_with("éé"));
    }
    SECTION("reused rows keep their errors") {
        CHECK_THROWS_WITH(setup_two_omt_mapgen(rows_json("x"), cache),
                          Catch::Contains("row 1 column 25: 'x' is not in 'terrain'"));
        CHECK(cache.size() == 1);
    }
    SECTION("failed reads are not cached") {
        CHECK_THROWS_AS(setup_two_omt_mapgen(rows_json(".", "5"), cache), JsonError);
        CHECK(cache.empty());
    }
}
