#include "map/unread_land.h"

#include "avatar.h"
#include "engine_client/calculation.h"
#include "game.h"
#include "replay/replay.h"
#include "translations.h"
#include "ui.h"
#include "world.h"
#include "worldfactory.h"

#include <atomic>

namespace {

auto standing = std::atomic<bool>(false);
auto any = std::atomic<bool>(false);

/// Whether the character of this game was ever saved.
auto has_last_save() -> bool {
    const auto* const world = g ? g->get_active_world() : nullptr;
    return world != nullptr && world->info->save_exists(save_t::from_save_id(g->u.get_save_id()));
}

} // namespace

namespace unread_land {

auto new_game() -> void {
    standing = false;
    any = false;
}

auto note_held_out() -> void { any = true; }

auto any_held_out() -> bool { return any; }

auto why_no_save() -> std::string {
    const auto reason = std::string(
        _("Part of the saved map could not be read, so this game cannot be saved."));
    if (!has_last_save()) { return reason; }
    return reason + "  " + _("The last save is untouched.");
}

auto stand_on() -> void {
    if (!standing.exchange(true)) { calculation::tell_player(why_no_save()); }
}

auto stands_on() -> bool { return standing; }

auto ask_way_out(const bool has_save) -> way_out {
    if (replay::active()) { return way_out::go_on; }
    auto menu = uilist{};
    menu.text = why_no_save();
    if (has_save) {
        menu.addentry(static_cast<int>(way_out::load), true, 'l', _("Load the last save"));
    }
    menu.addentry(static_cast<int>(way_out::quit), true, 'q', _("Quit without saving"));
    menu.addentry(static_cast<int>(way_out::go_on), true, 'g', _("Go on playing"));
    menu.query();
    return menu.ret < 0 ? way_out::go_on : static_cast<way_out>(menu.ret);
}

} // namespace unread_land
