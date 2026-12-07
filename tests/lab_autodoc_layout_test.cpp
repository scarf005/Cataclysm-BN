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

namespace {

constexpr auto lab_tile_edge = 23;

/// Lab tiles go through `draw_walls` in data/json/lua/mapgen/lab.lua. It puts walls on the outer
/// rows and columns, and the floorplan rotation can move any outer row to the wall side.
auto is_on_lab_edge(const point& p) -> bool {
    return p.x == 0 || p.y == 0 || p.x == lab_tile_edge || p.y == lab_tile_edge;
}

struct autodoc_layout {
    std::string name;
    std::vector<point> autodocs;
    std::vector<point> couches;
};

auto read_autodoc_layouts(const std::string& path) -> std::vector<autodoc_layout> {
    auto layouts = std::vector<autodoc_layout>();
    read_from_file_json(path, [&](JsonIn& jsin) {
        for (JsonObject jo : jsin.get_array()) {
            jo.allow_omitted_members();
            if (jo.get_string("type") != "mapgen" || !jo.has_object("object")) { continue; }
            const auto obj = jo.get_object("object");
            obj.allow_omitted_members();
            if (!obj.has_array("rows") || !obj.has_object("furniture")) { continue; }
            const auto furniture = obj.get_object("furniture");
            furniture.allow_omitted_members();
            const auto rows = obj.get_string_array("rows");
            auto layout = autodoc_layout{.name = jo.get_string("//", "unnamed")};
            for (const JsonMember member : furniture) {
                if (!member.test_string()) { continue; }
                const auto& furn = furn_str_id(member.get_string()).obj();
                const auto symbol = member.name().front();
                const auto is_autodoc = furn.examine == &iexamine::autodoc;
                const auto is_couch = furn.has_flag("AUTODOC_COUCH");
                for (auto y = 0; y < static_cast<int>(rows.size()); y++) {
                    for (auto x = 0; x < static_cast<int>(rows[y].size()); x++) {
                        if (rows[y][x] != symbol) { continue; }
                        if (is_autodoc) { layout.autodocs.emplace_back(x, y); }
                        if (is_couch) { layout.couches.emplace_back(x, y); }
                    }
                }
            }
            if (!layout.autodocs.empty()) { layouts.push_back(layout); }
        }
    });
    return layouts;
}

} // namespace

/// Checks that every autodoc in a lab floorplan keeps a usable couch after lab walls are drawn.
/// `draw_walls` in lab.lua sets the outer rows and columns to wall and removes their furniture.
/// An autodoc or couch on those rows is lost, and the autodoc cannot operate.
/// How: read each lab floorplan mapgen with an autodoc. Every autodoc and one adjacent couch must
/// be off the outer rows and columns (0 and 23).
/// https://github.com/cataclysmbn/Cataclysm-BN/issues/10726
TEST_CASE("lab_floorplan_autodocs_keep_a_couch_inside_the_walls", "[mapgen][lab]") {
    const auto layouts = read_autodoc_layouts("data/json/mapgen/lab/lab_floorplans.json");
    REQUIRE_FALSE(layouts.empty());

    for (const auto& layout : layouts) {
        for (const auto& autodoc : layout.autodocs) {
            INFO(layout.name << ": autodoc at " << autodoc.x << ", " << autodoc.y);
            CHECK_FALSE(is_on_lab_edge(autodoc));
            CHECK(std::ranges::any_of(layout.couches, [&](const point& couch) {
                return square_dist(autodoc, couch) == 1 && !is_on_lab_edge(couch);
            }));
        }
    }
}
