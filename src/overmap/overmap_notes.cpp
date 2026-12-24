#include "overmap_notes.h" // IWYU pragma: associated

#include "avatar.h"
#include "catacharset.h"
#include "engine_client/calculation.h"
#include "game.h"
#include "game/map_constants.h"
#include "overmap.h"
#include "translations.h"
#include "utils/string_formatter.h"
#include "world.h"

#include <mutex>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace overmap_notes {
namespace {

/// Held from a request until its answer is in the copy, so that two threads cannot put an older
/// answer over a newer one. No popup may open under it: that draws the map, which can ask again.
auto copy_lock = std::mutex{};

/// The character as the server names its documents.
auto player() -> std::string { return base64_encode(get_avatar().get_save_id()); }

auto level_of(const nlohmann::json& list) -> std::vector<om_note> {
    return list | std::views::transform([](const nlohmann::json& note) {
               return om_note{
                   .text = note.at(2).get<std::string>(),
                   .p = point_om_omt(note.at(0).get<int>(), note.at(1).get<int>()),
                   .dangerous = note.at(3).get<bool>(),
                   .danger_radius = note.at(4).get<int>()};
           })
         | std::ranges::to<std::vector>();
}

} // namespace

auto read(const copy& notes) -> void {
    const auto lock = std::lock_guard(copy_lock);
    const auto answer = g->get_active_world()->request(
        "notes.read",
        {{"player", player()},
         {"dimension", notes.dimension.str()},
         {"overmap", {notes.pos.x(), notes.pos.y()}}});
    const auto& levels = answer.result.at("levels");
    for (auto i = size_t{0}; i < notes.layers.size(); ++i) {
        notes.layers[i].notes = level_of(levels.at(i));
    }
}

auto change(const copy& notes, const change_request& wanted) -> void {
    const auto at = project_combine(notes.pos, wanted.at);
    auto refusal = std::string{};
    {
        const auto lock = std::lock_guard(copy_lock);
        try {
            const auto answer = g->get_active_world()->request(
                "notes.change",
                {{"player", player()},
                 {"dimension", notes.dimension.str()},
                 {"at", {at.x(), at.y(), at.z()}},
                 {"change", wanted.change}});
            // The server refuses a level outside the world, so this one exists.
            notes.layers[at.z() + OVERMAP_DEPTH].notes = level_of(answer.result.at("notes"));
        } catch (const std::exception& err) { refusal = err.what(); }
    }
    if (!refusal.empty()) {
        calculation::tell_player(string_format(_("The note was not changed: %s"), refusal));
    }
}

} // namespace overmap_notes
