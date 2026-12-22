#include "mapgen/grove.h"

#include "engine_client/calculation.h"
#include "game/map_constants.h"
#include "game_constants.h"
#include "map/mapdata.h"
#include "mapgen/mapgen_constructor.h"
#include "type_id.h"

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <vector>

namespace {
using nlohmann::json;

constexpr auto columns = SEEX * 2;
constexpr auto rows = SEEY * 2;

struct grove {
    ter_id tree;
    std::vector<point_omt_ms> squares;
};
} // namespace

auto mx_grove(mapgen_constructor& m, const tripoint_abs_omt& /*abs_omt*/) -> bool {
    auto terrains = std::vector<ter_id>{};
    auto kinds = json::array();
    auto cells = json::array();
    for (auto x = 0; x < columns; ++x) {
        for (auto y = 0; y < rows; ++y) {
            const auto terrain = m.ter(point_omt_ms(x, y));
            const auto known = std::ranges::find(terrains, terrain);
            cells.push_back(known - terrains.begin());
            if (known != terrains.end()) { continue; }
            terrains.push_back(terrain);
            kinds.push_back(
                {{"tree", terrain->has_flag(TFLAG_TREE)},
                 {"shrub", terrain->has_flag(TFLAG_SHRUB)},
                 {"young", terrain->has_flag(TFLAG_YOUNG)}});
        }
    }

    // The whole answer is checked before the first square changes.
    const auto answer = calculation::get<std::optional<grove>>(
        "mapgen.grove/1", {{"kinds", std::move(kinds)}, {"cells", std::move(cells)}},
        [&](const json& result) -> std::optional<grove> {
            if (result.is_null()) { return std::nullopt; }
            auto found = grove{.tree = terrains.at(result.at("kind").get<size_t>()), .squares = {}};
            for (const auto& cell : result.at("cells")) {
                const auto index = cell.get<int>();
                if (index < 0 || index >= columns * rows) {
                    throw std::out_of_range("a square outside the map");
                }
                found.squares.emplace_back(index / rows, index % rows);
            }
            return found;
        });
    if (!answer || !*answer) { return false; }
    for (const auto& square : (*answer)->squares) { m.ter_set(square, (*answer)->tree); }
    return true;
}
