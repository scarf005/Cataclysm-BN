#include "larger_map_helpers.h"

#include "avatar.h"
#include "calendar.h"
#include "catch/catch.hpp"
#include "game.h"
#include "game/map_constants.h"
#include "game_constants.h"
#include "map/field_type.h"
#include "map/lightmap.h"
#include "map/map.h"
#include "state_helpers.h"
#include "type_id.h"

#include <algorithm>
#include <ranges>
#include <string>

larger_bubble::larger_bubble(const int size)
    : size_(size),
      old_size_(g_reality_bubble_size),
      old_position_(get_avatar().abs_pos()),
      old_origin_(get_map().get_abs_sub()),
      option_("REALITY_BUBBLE_SIZE", std::to_string(size)) {
    // Clear all the ground while sight is still short: that costs far less.
    auto& here = get_map();
    const auto width = 2 * size + 3;
    here.resize(width);
    here.load(old_origin_, false);
    clear_all_state();
    cleared_ = here.get_abs_sub();
    middle_ = map_local_to_abs(
        here, tripoint_bub_ms(width / 2 * SEEX + SEEX / 2, width / 2 * SEEY + SEEY / 2, 0));
    get_avatar().setpos(middle_);
    g->resize_reality_bubble_to(size);
}

larger_bubble::~larger_bubble() {
    get_avatar().setpos(old_position_);
    g->resize_reality_bubble_to(old_size_);
    get_map().load(old_origin_, false);
    clear_all_state();
}

auto larger_bubble::require_ready() const -> void {
    REQUIRE(get_avatar().abs_pos() == middle_);
    REQUIRE(get_map().get_abs_sub() == cleared_);
    REQUIRE(get_map().getmapsize() == 2 * size_ + 3);
    REQUIRE(g_mapsize == 2 * size_ + 3);
}

auto larger_bubble::last_tile() const -> tripoint_bub_ms {
    const auto width = get_map().getmapsize();
    return tripoint_bub_ms(width * SEEX - 1, width * SEEY - 1, 0);
}

auto check_light_and_sight(const larger_bubble& bubble) -> void {
    auto& here = get_map();
    auto& you = get_avatar();
    const auto last_tile = bubble.last_tile();
    const auto rebuild = [&] {
        g->reset_light_level();
        here.invalidate_map_cache(0);
        here.build_map_cache(0);
        here.update_visibility_cache(0);
    };
    const auto light_at = [&](const tripoint_bub_ms& p) {
        const auto& level = here.access_cache(p.z());
        return level.lm[level.idx(p.x(), p.y())];
    };

    calendar::turn = calendar::turn_zero;
    rebuild();
    const auto dark = light_at(last_tile);
    here.add_field(last_tile, field_type_id("fd_fire"), 3);
    rebuild();
    CHECK(light_at(last_tile) > dark + 1.0f);
    CHECK(light_at(last_tile + point(-2, 0)) > dark);

    calendar::turn = calendar::turn_zero + 12_hours;
    // Farther than the 60 tiles that sight reaches on the map of the other cases.
    const auto distance = std::min(90, g_max_view_distance - 9);
    CHECK(distance > 70);
    const auto far = you.bub_pos() + point(distance, 0);
    const auto beside = you.bub_pos() + point(distance, 30);
    rebuild();
    CHECK(you.sees(far));
    CHECK(you.sees(beside));
    const auto old_ground = here.ter(you.bub_pos() + point(45, 0));
    const auto set_wall = [&](const ter_id& to) {
        for (const auto y : std::views::iota(-3, 4)) {
            here.ter_set(you.bub_pos() + point(45, y), to);
        }
    };
    set_wall(ter_id("t_wall"));
    rebuild();
    CHECK_FALSE(you.sees(far));
    CHECK(you.sees(beside));

    set_wall(old_ground);
    here.remove_field(last_tile, field_type_id("fd_fire"));
    calendar::turn = calendar::turn_zero;
    rebuild();
}
