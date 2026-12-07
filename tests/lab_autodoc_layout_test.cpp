#include "catch/catch.hpp"
#include "fstream_utils.h"
#include "iexamine.h"
#include "json.h"
#include "map/mapdata.h"
#include "math/line.h"
#include "math/point.h"
#include "type_id.h"

#include <algorithm>
#include <string>
#include <vector>

/// Checks that every autodoc in a lab floorplan keeps a usable couch after lab walls are drawn.
/// Lab mapgen calls `draw_walls` in lab.lua. It puts walls on the outer rows and columns (0 and 23)
/// and removes the furniture there. A floorplan rotation can put any outer row on a wall side. If
/// an autodoc or its couch is on an outer row, the autodoc cannot operate. How: read each lab
/// floorplan mapgen. Every autodoc and one adjacent couch must be off the outer rows and columns.
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/10726
TEST_CASE("lab_floorplan_autodocs_keep_a_couch_inside_the_walls", "[mapgen][lab]") {
    const auto inside = [](const point& p) { return p.x > 0 && p.y > 0 && p.x < 23 && p.y < 23; };
    auto autodoc_count = 0;
    read_from_file_json("data/json/mapgen/lab/lab_floorplans.json", [&](JsonIn& jsin) {
        for (JsonObject jo : jsin.get_array()) {
            jo.allow_omitted_members();
            if (!jo.has_object("object")) { continue; }
            const auto obj = jo.get_object("object");
            obj.allow_omitted_members();
            if (!obj.has_array("rows") || !obj.has_object("furniture")) { continue; }
            const auto rows = obj.get_string_array("rows");
            const auto furniture = obj.get_object("furniture");
            furniture.allow_omitted_members();
            const auto find = [&](const auto& is_wanted) {
                auto found = std::vector<point>();
                for (const JsonMember member : furniture) {
                    if (!member.test_string()
                        || !is_wanted(furn_str_id(member.get_string()).obj())) {
                        continue;
                    }
                    for (auto y = 0; y < static_cast<int>(rows.size()); y++) {
                        for (auto x = 0; x < static_cast<int>(rows[y].size()); x++) {
                            if (rows[y][x] == member.name().front()) { found.emplace_back(x, y); }
                        }
                    }
                }
                return found;
            };
            const auto couches = find([](const furn_t& f) { return f.has_flag("AUTODOC_COUCH"); });
            for (const auto& autodoc :
                 find([](const furn_t& f) { return f.examine == &iexamine::autodoc; })) {
                INFO(jo.get_string("//", "unnamed")
                     << ": autodoc at " << autodoc.x << ", " << autodoc.y);
                autodoc_count++;
                CHECK(inside(autodoc));
                CHECK(std::ranges::any_of(couches, [&](const point& couch) {
                    return square_dist(autodoc, couch) == 1 && inside(couch);
                }));
            }
        }
    });
    CHECK(autodoc_count > 0);
}
