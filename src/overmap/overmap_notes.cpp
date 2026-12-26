#include "overmap_notes.h" // IWYU pragma: associated

#include "avatar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "debug.h"
#include "engine_client/calculation.h"
#include "engine_client/game_session.h"
#include "exploration.h"
#include "game.h"
#include "game/map_constants.h"
#include "overmap.h"
#include "overmapbuffer.h"
#include "overmapbuffer_registry.h"
#include "translations.h"
#include "utils/string_formatter.h"
#include "world.h"

#include <algorithm>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <ostream>
#include <ranges>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace overmap_notes {
namespace {

/// Held from a request until its answer is in the copy, so that two threads cannot put an older
/// answer over a newer one. Recursive, because an answer can tell the player about a repaired file,
/// and drawing that message can open an overmap.
auto copy_lock = std::recursive_mutex{};
/// The overmaps with changes that may have no document yet. Guarded by copy_lock.
auto changed = std::set<std::pair<std::string, point_abs_om>>{};

struct viewer {
    const world* in = nullptr;
    nlohmann::json who;
};
/// What the server was last told with `notes.at`. Guarded by copy_lock.
auto told = viewer{};
/// Where apply() waits for the reason of a refusal on its thread.
thread_local auto* asked_by = static_cast<std::optional<std::string>*>(nullptr);

/// A person_request is held.
thread_local auto by_person = false;

/// The server would take a change of such an overmap, and could not save it without its documents.
auto not_loaded() -> std::string { return _("This part of the overmap could not be loaded."); }

auto nobody() -> nlohmann::json { return {{"player", nullptr}, {"dimension", nullptr}}; }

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

/// The compact runs follow rows, but a layer stores columns.
auto read_squares(bool (&squares)[OMAPX][OMAPY], const nlohmann::json& runs) -> void {
    if (!runs.is_array()) { throw std::runtime_error("invalid map layer"); }
    auto next = std::uint64_t{0};
    for (const auto& run : runs) {
        if (!run.is_array() || run.size() != 2 || !run[0].is_boolean()
            || !run[1].is_number_unsigned()) {
            throw std::runtime_error("invalid map layer run");
        }
        const auto count = run[1].get<std::uint64_t>();
        if (count == 0 || count > OMAPX * OMAPY - next) {
            throw std::runtime_error("invalid map layer run length");
        }
        const auto end = next + count;
        const auto value = run[0].get<bool>();
        for (; next < end; ++next) { squares[next % OMAPX][next / OMAPX] = value; }
    }
    if (next != OMAPX * OMAPY) { throw std::runtime_error("incomplete map layer"); }
}

struct mark_kind {
    /// The member of a request and of its answer. The method is `notes.` and this name.
    const char* name;
    auto (overmap::*cached)(const tripoint_om_omt&) -> bool&;
};
constexpr auto exploration = mark_kind{.name = "explored", .cached = &overmap::explored};
constexpr auto travel_path = mark_kind{.name = "path", .cached = &overmap::path};

struct wanted_mark {
    const mark_kind& kind;
    std::optional<bool> value;
};

/// The cached layer supplies map reads and searches. Only the server can authorize a change.
auto mark(const overmap_with_local_coords& square, const wanted_mark& wanted)
    -> std::expected<mark_result, std::string> {
    if (!square || square.om->failed_to_load() || !overmap::inbounds(square.local)) {
        return std::unexpected(not_loaded());
    }
    const auto& [kind, value] = wanted;
    const auto lock = std::lock_guard(copy_lock);
    auto& cached = (square.om->*kind.cached)(square.local);
    if (!value || cached == *value) { return mark_result{.marked = cached}; }
    const auto pos = square.om->pos();
    const auto at = project_combine(pos, square.local);
    const auto& dimension = square.om->get_dimension_id();
    try {
        const auto answer = g->get_active_world()->request(
            std::string("notes.") + kind.name,
            {{"player", player()},
             {"dimension", dimension.str()},
             {"at", {at.x(), at.y(), at.z()}},
             {kind.name, *value}});
        const auto accepted = answer.result.at(kind.name).get<bool>();
        if (accepted != *value) { throw std::runtime_error("the mark was not applied"); }
        cached = accepted;
        changed.emplace(dimension.str(), pos);
        return mark_result{.marked = cached, .changed = true};
    } catch (const std::exception& err) { return std::unexpected(err.what()); }
}

/// Mark a square for a client, which names the dimension that it shows.
auto mark_for_client(const mark_request& request, const mark_kind& kind)
    -> std::expected<mark_result, std::string> {
    if (!request.dimension.empty() && request.dimension != g->get_current_dimension_id().str()) {
        return std::unexpected(_("That square is in another dimension."));
    }
    return mark(ACTIVE_OVERMAP_BUFFER.get_existing_om_global(request.at),
                {.kind = kind, .value = request.value});
}

auto tell(const world& in, const nlohmann::json& who) -> void {
    {
        // Before the request: it can show a popup, whose input boundary comes here again.
        const auto lock = std::lock_guard(copy_lock);
        told = {.in = &in, .who = who};
    }
    try {
        in.request("notes.at", who);
    } catch (const std::exception& err) {
        DebugLog(DL::Warn, DC::Main) << "exp-server did not take notes.at: " << err.what();
    }
}

/// The seen document of a character who has none needs no terrain, so a saved overmap is not
/// loaded for it. A damaged file cannot be loaded at all.
auto write_seen_document(const dimension_id& dimension, const point_abs_om& pos) -> void {
    // Too large for the stack.
    const auto unseen = std::make_unique<overmap>(pos, dimension);
    unseen->read_notes();
    g->get_active_world()
        ->write_overmap_player_visibility(dimension.str(), pos, [&](std::ostream& out) {
            unseen->serialize_view(out);
        });
}

} // namespace

person_request::person_request(): outer(std::exchange(by_person, true)) {}

person_request::~person_request() { by_person = outer; }

/// Also takes the exploration marks, the path marks and the seen squares. The last are as the last
/// save has them, so only an overmap that was just made may ask.
auto read(const copy& notes) -> void {
    auto lock = std::unique_lock(copy_lock);
    const auto answer = g->get_active_world()->request(
        "notes.read",
        {{"player", player()},
         {"dimension", notes.dimension.str()},
         {"overmap", {notes.pos.x(), notes.pos.y()}},
         {"exploration", true},
         {"discovery", true},
         {"path", true}});
    const auto& levels = answer.result.at("levels");
    const auto& explored = answer.result.at("explored");
    const auto& visible = answer.result.at("visible");
    const auto& path = answer.result.at("path");
    for (const auto* const layers : {&explored, &visible, &path}) {
        if (!layers->is_array() || layers->size() != notes.layers.size()) {
            throw std::runtime_error("invalid map layers");
        }
    }
    for (auto i = size_t{0}; i < notes.layers.size(); ++i) {
        notes.layers[i].notes = level_of(levels.at(i));
        read_squares(notes.layers[i].explored, explored.at(i));
        read_squares(notes.layers[i].visible, visible.at(i));
        read_squares(notes.layers[i].path, path.at(i));
    }
    // The server gave up damaged squares and kept the rest: the land is lost too, or the world has
    // loose files. The save keeps a copy of the original. In any other world the server refuses the
    // request, and the overmap never replaces the document.
    const auto warning = answer.result.value("discovery_warning", std::string{});
    const auto path_warning = answer.result.value("path_warning", std::string{});
    // The message can wait for a key, and other threads need the lock.
    lock.unlock();
    if (!warning.empty()) {
        debugmsg("what was seen of overmap %s is lost: %s", notes.pos.to_string(), warning);
    }
    if (!path_warning.empty()) {
        debugmsg("the path marks of overmap %s are lost: %s", notes.pos.to_string(), path_warning);
    }
}

auto toggle_explored(const overmap_with_local_coords& square) -> void {
    const auto result =
        mark(square, {.kind = exploration, .value = !square.om->is_explored(square.local)});
    if (!result) {
        calculation::tell_player(
            string_format(_("The exploration mark was not changed: %s"), result.error()));
    }
}

auto toggle_path(const overmap_with_local_coords& square) -> void {
    const auto result =
        mark(square, {.kind = travel_path, .value = !square.om->is_path(square.local)});
    if (!result) {
        calculation::tell_player(
            string_format(_("The path mark was not changed: %s"), result.error()));
    }
}

auto explore(const mark_request& request) -> std::expected<mark_result, std::string> {
    return mark_for_client(request, exploration);
}

auto mark_path(const mark_request& request) -> std::expected<mark_result, std::string> {
    return mark_for_client(request, travel_path);
}

auto change(const copy& notes, const change_request& wanted) -> void {
    const auto at = project_combine(notes.pos, wanted.at);
    auto refusal = std::string{};
    if (notes.load_failed) {
        refusal = not_loaded();
    } else {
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
            changed.emplace(notes.dimension.str(), notes.pos);
        } catch (const std::exception& err) { refusal = err.what(); }
    }
    if (refusal.empty()) { return; }
    if (asked_by) {
        *asked_by = refusal;
    } else if (by_person) {
        calculation::tell_player(string_format(_("The note was not changed: %s"), refusal));
    } else {
        DebugLog(DL::Warn, DC::Main) << "A note was not changed: " << refusal;
    }
}

auto write_unsaved() -> void {
    const auto pending = [] {
        const auto lock = std::lock_guard(copy_lock);
        return changed;
    }();
    for (const auto& [name, pos] : pending) {
        auto& world = *g->get_active_world();
        const auto dimension = dimension_id(name);
        if (!world.overmap_exists(name, pos)) {
            get_overmapbuffer(dimension).get(pos);
            continue;
        }
        // The server can put the notes into a seen document by itself, but cannot make one.
        // Another character of the world can have saved the overmap and this one not. The server
        // is only asked whether the document is there: reading a damaged one throws.
        const auto seen = nlohmann::json{
            {"kind", "seen"}, {"player", player()}, {"dimension", name}, {"at", {pos.x(), pos.y()}}};
        if (world.request("world.exists", {{"name", seen}}).result.at("found").get<bool>()) {
            const auto lock = std::lock_guard(copy_lock);
            changed.erase({name, pos});
            continue;
        }
        // The save writes every loaded overmap, except one that failed to load.
        const auto loaded = get_overmapbuffer(dimension).loaded_overmaps();
        const auto written = std::ranges::any_of(loaded, [&](const overmap* om) {
            return om->pos() == pos && !om->failed_to_load();
        });
        if (!written) { write_seen_document(dimension, pos); }
    }
}

auto discard(const dimension_id& dimension) -> void {
    const auto lock = std::lock_guard(copy_lock);
    g->get_active_world()
        ->request("notes.discard", {{"player", player()}, {"dimension", dimension.str()}});
    forget_changed(dimension);
}

auto forget_changed(const std::optional<dimension_id>& dimension) -> void {
    const auto lock = std::lock_guard(copy_lock);
    std::erase_if(changed, [&](const auto& one) {
        return !dimension || one.first == dimension->str();
    });
    // The world was opened again, and the server has not heard who plays in it.
    if (!dimension) { told = {}; }
}

auto apply(const client_change& wanted) -> std::optional<std::string> {
    const auto& [dimension, at, change] = wanted;
    if (!dimension.empty() && dimension != g->get_current_dimension_id().str()) {
        return _("That square is in another dimension.");
    }
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    // Its notes were not read, so it would seem to have none.
    const auto* const om = buffer.get_existing(project_to<coords::om>(at.xy()));
    if (om && om->failed_to_load()) { return not_loaded(); }
    const auto set = change.is_object() && change.contains("set");
    // The overmap screen offers the others only on a note, and the buffer ignores them without one.
    if (!set && !buffer.has_note(at)) { return _("There is no note on this square."); }
    auto refusal = std::optional<std::string>{};
    const auto restore = restore_on_out_of_scope(asked_by);
    asked_by = &refusal;
    if (set) {
        buffer.add_note(at, change.at("set").get<std::string>());
    } else if (change == "delete") {
        buffer.delete_note(at);
    } else {
        const auto& danger = change.at("danger");
        buffer.mark_note_dangerous(at, danger.at("radius").get<int>(), danger.at("on").get<bool>());
    }
    return refusal;
}

auto tell_viewer() -> void {
    const auto* const in = g ? g->get_active_world() : nullptr;
    if (!in) { return; }
    const auto playing = game_session::running();
    const auto last = [] {
        const auto lock = std::lock_guard(copy_lock);
        return told;
    }();
    if (!playing && last.in != in) { return; }
    const auto who =
        playing ? nlohmann::
                      json{{"player", player()}, {"dimension", g->get_current_dimension_id().str()}}
                : nobody();
    if (last.in != in || last.who != who) { tell(*in, who); }
}

auto forget_viewer(const world& closing) -> void {
    const auto last = [] {
        const auto lock = std::lock_guard(copy_lock);
        return told;
    }();
    if (last.in != &closing) { return; }
    if (last.who != nobody()) { tell(closing, nobody()); }
    const auto lock = std::lock_guard(copy_lock);
    told = {};
}

} // namespace overmap_notes
