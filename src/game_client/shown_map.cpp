#include "game_client/shown_map.h"

#include "cursesdef.h"
#include "engine_client/engine_client_contract.h"
#include "game.h"

#include <algorithm>

namespace game_client::shown_map {

auto declare(const point squares) -> void {
    declared() = squares;
    // A menu or the look cursor holds the view offset and puts it back when it closes.
    if (!g || g->driving_view_offset == point_zero || !engine_client::map_reads_input()) { return; }
    const auto limit = maximum_offset();
    g->set_driving_view_offset(
        point(std::clamp(g->driving_view_offset.x, -limit.x, limit.x),
              std::clamp(g->driving_view_offset.y, -limit.y, limit.y)));
}

auto size() -> point {
    const auto window = point(catacurses::getmaxx(g->w_terrain), catacurses::getmaxy(g->w_terrain));
    const auto client = declared().value_or(window);
    return point(std::min(client.x, window.x), std::min(client.y, window.y));
}

auto maximum_offset() -> point {
    constexpr auto border = 2;
    const auto shown = size();
    return point(std::max(0, (shown.x + 1) / 2 - border - 1),
                 std::max(0, (shown.y + 1) / 2 - border - 1));
}

} // namespace game_client::shown_map
