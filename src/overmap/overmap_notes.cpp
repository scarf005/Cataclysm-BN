#include "overmap_notes.h" // IWYU pragma: associated

#include "avatar.h"
#include "cached_options.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "debug.h"
#include "discovery.h"
#include "engine_client/calculation.h"
#include "engine_client/game_session.h"
#include "exploration.h"
#include "game.h"
#include "game/map_constants.h"
#include "overmap.h"
#include "overmapbuffer.h"
#include "overmapbuffer_registry.h"
#include "thread_pool.h"
#include "translations.h"
#include "utils/string_formatter.h"
#include "world.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <expected>
#include <map>
#include <mutex>
#include <ranges>
#include <set>
#include <span>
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
/// The dimension and the place of an overmap.
using region_key = std::pair<std::string, point_abs_om>;
auto key_of(const overmap& om) -> region_key { return {om.get_dimension_id().str(), om.pos()}; }
/// The overmaps with changes that may have no document yet, and the characters who made them. A
/// save must not make a document for a character who changed nothing. Guarded by copy_lock.
auto changed = std::map<region_key, std::set<std::string>>{};
/// The character that each copy was last read for. The server takes a discovery only from one who
/// has read the overmap since the world was opened. Guarded by copy_lock.
auto readers = std::map<region_key, std::string>{};
/// The overmaps whose lost discoveries the player already knows of. A walk makes one in each step,
/// and a message for each would wait for a key every time. Guarded by copy_lock.
auto told_refusals = std::set<region_key>{};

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

/// The server took a change of this character. The caller holds copy_lock.
auto note_changed(const region_key& where) -> void { changed[where].insert(player()); }

/// Throws if an entry is not a place and the ID of an extra. Keeps the order, the repeated squares,
/// the IDs that no loaded mod has, and the places outside the overmap that an old save can have.
auto extras_of(const nlohmann::json& list) -> std::vector<om_map_extra> {
    if (!list.is_array()) { throw std::runtime_error("invalid map extras"); }
    const auto coordinate = [](const nlohmann::json& value) {
        // A larger number would be cut to that of another square.
        if (!value.is_number_integer() || value != nlohmann::json(value.get<int>())) {
            throw std::runtime_error("invalid place of a map extra");
        }
        return value.get<int>();
    };
    return list | std::views::transform([&](const nlohmann::json& extra) {
               if (!extra.is_array() || extra.size() != 3 || !extra[2].is_string()) {
                   throw std::runtime_error("invalid map extra");
               }
               return om_map_extra{
                   .id = string_id<map_extra>(extra[2].get<std::string>()),
                   .p = point_om_omt(coordinate(extra[0]), coordinate(extra[1]))};
           })
         | std::ranges::to<std::vector>();
}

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

/// Throws if the runs do not cover one level exactly.
auto check_squares(const nlohmann::json& runs) -> void {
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
        next += count;
    }
    if (next != OMAPX * OMAPY) { throw std::runtime_error("incomplete map layer"); }
}

/// The checked runs follow rows, but a layer stores columns.
auto read_squares(bool (&squares)[OMAPX][OMAPY], const nlohmann::json& runs) -> void {
    auto next = std::uint64_t{0};
    for (const auto& run : runs) {
        const auto end = next + run[1].get<std::uint64_t>();
        const auto value = run[0].get<bool>();
        for (; next < end; ++next) { squares[next % OMAPX][next / OMAPX] = value; }
    }
}

constexpr auto level_size = OMAPX * OMAPY;
/// The most runs that the server takes in one request.
constexpr auto most_runs = size_t{32768};

/// The number of a square in its overmap: level by level from the deepest, and row by row.
auto index_of(const tripoint_om_omt& at) -> int {
    return (at.z() + OVERMAP_DEPTH) * level_size + at.y() * OMAPX + at.x();
}
auto square_at(const int index) -> tripoint_om_omt {
    return tripoint_om_omt(
        index % OMAPX, index % level_size / OMAPX, index / level_size - OVERMAP_DEPTH);
}

/// Squares with numbers that follow each other. They can go over rows and levels.
struct square_run {
    int start;
    int count;
};

auto runs_of(const std::vector<int>& sorted) -> std::vector<square_run> {
    auto runs = std::vector<square_run>{};
    for (const auto index : sorted) {
        if (!runs.empty() && runs.back().start + runs.back().count == index) {
            ++runs.back().count;
        } else {
            runs.push_back({.start = index, .count = 1});
        }
    }
    return runs;
}

struct land_change {
    bool seen;
    std::span<const square_run> runs;
};

/// Send one request, and change the copy when the server has confirmed all of it. Returns how many
/// squares changed. Throws, and leaves the copy as it was, if the server did not agree. The caller
/// holds copy_lock.
auto send_land(overmap& om, const land_change& wanted) -> int {
    auto count = 0;
    auto runs = nlohmann::json::array();
    for (const auto& run : wanted.runs) {
        runs.push_back(nlohmann::json::array({run.start, run.count}));
        count += run.count;
    }
    const auto answer = g->get_active_world()->request(
        "notes.discover",
        {{"player", player()},
         {"dimension", om.get_dimension_id().str()},
         {"overmap", {om.pos().x(), om.pos().y()}},
         {"value", wanted.seen},
         {"runs", std::move(runs)}});
    const auto& value = answer.result.at("value");
    const auto& applied = answer.result.at("count");
    if (!value.is_boolean() || value.get<bool>() != wanted.seen || !applied.is_number_unsigned()
        || applied.get<std::uint64_t>() != static_cast<std::uint64_t>(count)) {
        throw std::runtime_error("the discovery was not applied");
    }
    for (const auto& run : wanted.runs) {
        for (const auto index : std::views::iota(run.start, run.start + run.count)) {
            om.seen(square_at(index)) = wanted.seen;
        }
    }
    note_changed(key_of(om));
    told_refusals.erase(key_of(om));
    return count;
}

/// Whether the copy in memory was last read for the character of now, since the world was opened.
auto is_current(const region_key& where) -> bool {
    const auto lock = std::lock_guard(copy_lock);
    const auto found = readers.find(where);
    return found != readers.end() && found->second == player();
}

/// Why an overmap takes no changes, or nothing if it does. A copy of another character, or one that
/// the server has forgotten, is read again first. Call it without copy_lock.
auto refusal_of(const copy& notes) -> std::optional<std::string> {
    if (notes.load_failed) { return not_loaded(); }
    // The menu can draw the map of a world that is closed already.
    if (!g->get_active_world()) { return _("No world is open."); }
    if (is_current({notes.dimension.str(), notes.pos})) { return std::nullopt; }
    // Without the lock, because a message about a damaged document can wait for a key.
    try {
        read(notes);
    } catch (const std::exception& err) { return std::string(err.what()); }
    return std::nullopt;
}

auto tell_refusal(const region_key& where, const std::string& reason) -> void {
    const auto is_new = [&] {
        const auto lock = std::lock_guard(copy_lock);
        return told_refusals.insert(where).second;
    }();
    if (is_new || by_person) {
        calculation::tell_player(
            string_format(_("What you have seen of the map was not changed: %s"), reason));
    } else {
        DebugLog(DL::Warn, DC::Main) << "A discovery was not recorded: " << reason;
    }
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
    /// Take the other value than the one that the character of now has.
    bool toggle = false;
};

/// The cached layer supplies map reads and searches. Only the server can authorize a change.
auto mark(const overmap_with_local_coords& square, const wanted_mark& wanted)
    -> std::expected<mark_result, std::string> {
    if (!square || !overmap::inbounds(square.local)) { return std::unexpected(not_loaded()); }
    if (auto refusal = refusal_of(square.om->notes_copy())) {
        return std::unexpected(std::move(*refusal));
    }
    const auto& kind = wanted.kind;
    const auto lock = std::lock_guard(copy_lock);
    auto& cached = (square.om->*kind.cached)(square.local);
    const auto value = wanted.toggle ? std::optional(!cached) : wanted.value;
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
        note_changed(key_of(*square.om));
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

auto changed_regions() -> std::map<region_key, std::set<std::string>> {
    const auto lock = std::lock_guard(copy_lock);
    return changed;
}

/// Whether the character has a seen document, in the save or in the open one. This does not read
/// it: reading a damaged one throws.
auto has_seen_document(const world& in, const region_key& where) -> bool {
    const auto& [dimension, pos] = where;
    const auto name = nlohmann::json{
        {"kind", "seen"},
        {"player", player()},
        {"dimension", dimension},
        {"at", {pos.x(), pos.y()}}};
    return in.request("world.exists", {{"name", name}}).result.at("found").get<bool>();
}

/// Ask the server to write the whole seen document of the character with the open save.
auto request_document(const world& to, const region_key& where) -> void {
    const auto& [dimension, pos] = where;
    to.request("notes.write",
               {{"player", player()}, {"dimension", dimension}, {"overmap", {pos.x(), pos.y()}}});
}

} // namespace

person_request::person_request(): outer(std::exchange(by_person, true)) {}

person_request::~person_request() { by_person = outer; }

/// The answer has what is not saved yet. `live` says that this program sends its discoveries, and
/// `extras` that it sends its map extras. A wrong answer changes nothing.
auto read(const copy& notes) -> void {
    auto lock = std::unique_lock(copy_lock);
    const auto reader = player();
    const auto answer = g->get_active_world()->request(
        "notes.read",
        {{"player", reader},
         {"dimension", notes.dimension.str()},
         {"overmap", {notes.pos.x(), notes.pos.y()}},
         {"exploration", true},
         {"discovery", true},
         {"path", true},
         {"extras", true},
         {"live", true}});
    const auto& levels = answer.result.at("levels");
    const auto& explored = answer.result.at("explored");
    const auto& visible = answer.result.at("visible");
    const auto& path = answer.result.at("path");
    for (const auto* const layers : {&explored, &visible, &path}) {
        if (!layers->is_array() || layers->size() != notes.layers.size()) {
            throw std::runtime_error("invalid map layers");
        }
        std::ranges::for_each(*layers, check_squares);
    }
    const auto& extra_levels = answer.result.at("extras");
    if (!extra_levels.is_array() || extra_levels.size() != notes.layers.size()) {
        throw std::runtime_error("invalid levels of map extras");
    }
    auto texts = std::vector<std::vector<om_note>>{};
    auto extras = std::vector<std::vector<om_map_extra>>{};
    for (auto i = size_t{0}; i < notes.layers.size(); ++i) {
        texts.push_back(level_of(levels.at(i)));
        extras.push_back(extras_of(extra_levels.at(i)));
    }
    for (auto i = size_t{0}; i < notes.layers.size(); ++i) {
        notes.layers[i].notes = std::move(texts[i]);
        notes.layers[i].extras = std::move(extras[i]);
        read_squares(notes.layers[i].explored, explored.at(i));
        read_squares(notes.layers[i].visible, visible.at(i));
        read_squares(notes.layers[i].path, path.at(i));
    }
    readers.insert_or_assign({notes.dimension.str(), notes.pos}, reader);
    // The server gave up the damaged part, or the whole document, until a save repairs it: the land
    // is lost too, or the world has loose files. The save keeps a copy of the original. In any
    // other world the server refuses the request, and the overmap never replaces the document.
    const auto lost_warning = answer.result.value("lost_warning", std::string{});
    const auto warning = answer.result.value("discovery_warning", std::string{});
    const auto path_warning = answer.result.value("path_warning", std::string{});
    const auto extra_warning = answer.result.value("extra_warning", std::string{});
    // The message can wait for a key, and other threads need the lock.
    lock.unlock();
    for (const auto& lost : {lost_warning, warning}) {
        if (lost.empty()) { continue; }
        debugmsg("what was seen of overmap %s is lost: %s", notes.pos.to_string(), lost);
    }
    if (!path_warning.empty()) {
        debugmsg("the path marks of overmap %s are lost: %s", notes.pos.to_string(), path_warning);
    }
    if (!extra_warning.empty()) {
        debugmsg("the map extras of overmap %s are lost: %s", notes.pos.to_string(), extra_warning);
    }
}

auto toggle_explored(const overmap_with_local_coords& square) -> void {
    const auto result = mark(square, {.kind = exploration, .value = {}, .toggle = true});
    if (!result) {
        calculation::tell_player(
            string_format(_("The exploration mark was not changed: %s"), result.error()));
    }
}

auto toggle_path(const overmap_with_local_coords& square) -> void {
    const auto result = mark(square, {.kind = travel_path, .value = {}, .toggle = true});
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
    auto refusal = refusal_of(notes).value_or("");
    if (refusal.empty()) {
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
            note_changed({notes.dimension.str(), notes.pos});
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

auto place_extra(const copy& notes, const extra_request& wanted) -> bool {
    assert(!is_pool_worker_thread());
    const auto ask = [&]() -> std::optional<std::string> {
        const auto at = project_combine(notes.pos, wanted.at);
        const auto id = wanted.id.is_null() ? nlohmann::json{} : nlohmann::json(wanted.id.str());
        const auto lock = std::lock_guard(copy_lock);
        const auto& cached = notes.layers[wanted.at.z() + OVERMAP_DEPTH].extras;
        if (wanted.id.is_null()
            && !std::ranges::contains(cached, wanted.at.xy(), &om_map_extra::p)) {
            return std::nullopt;
        }
        try {
            const auto answer = g->get_active_world()->request(
                "notes.extra",
                {{"player", player()},
                 {"dimension", notes.dimension.str()},
                 {"at", {at.x(), at.y(), at.z()}},
                 {"id", id}});
            auto extras = extras_of(answer.result.at("extras"));
            const auto placed = std::ranges::find(extras, wanted.at.xy(), &om_map_extra::p);
            // An old save can repeat a square, so a removal can leave another extra on it.
            if (!wanted.id.is_null() && (placed == extras.end() || placed->id != wanted.id)) {
                throw std::runtime_error("the map extra was not applied");
            }
            // The server refuses a level outside the world, so this one exists.
            notes.layers[at.z() + OVERMAP_DEPTH].extras = std::move(extras);
            note_changed({notes.dimension.str(), notes.pos});
            return std::nullopt;
        } catch (const std::exception& err) { return std::string(err.what()); }
    };
    // An old save can have an extra outside its overmap, but nothing may put one there.
    auto refusal =
        overmap::inbounds(wanted.at)
            ? refusal_of(notes)
            : std::optional<std::string>(_("That square is outside the world."));
    if (!refusal) { refusal = ask(); }
    if (!refusal) { return true; }
    if (by_person) {
        calculation::tell_player(string_format(_("The map extra was not changed: %s"), *refusal));
    } else {
        DebugLog(DL::Warn, DC::Main) << "A map extra was not changed: " << *refusal;
    }
    return false;
}

auto write_unsaved() -> void {
    const auto& world = *g->get_active_world();
    for (const auto& [where, players] : changed_regions()) {
        const auto& [name, pos] = where;
        if (!world.overmap_exists(name, pos)) {
            get_overmapbuffer(dimension_id(name)).get(pos);
        } else if (players.contains(player()) && has_seen_document(world, where)) {
            const auto lock = std::lock_guard(copy_lock);
            const auto found = changed.find(where);
            if (found == changed.end()) { continue; }
            found->second.erase(player());
            if (found->second.empty()) { changed.erase(found); }
        }
    }
}

auto save_seen(const dimension_id& dimension, const point_abs_om& pos) -> void {
    const auto where = region_key{dimension.str(), pos};
    if (is_current(where)) { request_document(*g->get_active_world(), where); }
}

auto complete_save(const world& saving) -> void {
    for (const auto& [where, players] : changed_regions()) {
        // The server has the changes of another character, and refuses the save if they need more.
        if (players.contains(player()) && !has_seen_document(saving, where)) {
            request_document(saving, where);
        }
    }
}

auto rename_character(const std::string& from, const std::string& to) -> void {
    if (from == to) { return; }
    const auto lock = std::lock_guard(copy_lock);
    for (auto& [where, players] : changed) {
        // Whoever had the new name before is gone.
        players.erase(to);
        if (players.erase(from) != 0) { players.insert(to); }
    }
    std::erase_if(changed, [](const auto& one) { return one.second.empty(); });
    // The server moves what the character has read to the new name too.
    std::erase_if(readers, [&](const auto& one) { return one.second == to; });
    for (auto& [where, reader] : readers) {
        if (reader == from) { reader = to; }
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
    const auto is_gone = [&](const region_key& one) {
        return !dimension || one.first == dimension->str();
    };
    std::erase_if(told_refusals, is_gone);
    std::erase_if(changed, [&](const auto& one) { return is_gone(one.first); });
    std::erase_if(readers, [&](const auto& one) { return is_gone(one.first); });
    // The world was opened again, and the server has not heard who plays in it.
    if (!dimension) { told = {}; }
}

auto apply(const client_change& wanted) -> std::optional<std::string> {
    const auto& [dimension, at, change] = wanted;
    if (!dimension.empty() && dimension != g->get_current_dimension_id().str()) {
        return _("That square is in another dimension.");
    }
    auto& buffer = ACTIVE_OVERMAP_BUFFER;
    // Without its notes, or with those of another character, the check below would be wrong.
    if (auto* const om = buffer.get_existing(project_to<coords::om>(at.xy()))) {
        if (auto closed = refusal_of(om->notes_copy())) { return closed; }
    }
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

struct discovery::square_change {
    bool seen;
    bool makes_ore;
};

discovery::discovery(overmapbuffer& overmaps): overmaps(overmaps) {
    // What another character has seen must not count as seen in this step.
    for (auto* const om : overmaps.loaded_overmaps()) { region_of(*om); }
}

discovery::~discovery() {
    try {
        commit();
    } catch (const std::exception& err) {
        DebugLog(DL::Error, DC::Main) << "Could not end a discovery: " << err.what();
    }
}

auto discovery::seen(const tripoint_abs_omt& p) -> bool {
    const auto place = project_remain<coords::om>(p);
    if (const auto land = regions.find(place.quotient); land != regions.end()) {
        const auto& squares = land->second.squares;
        const auto waiting = squares.find(index_of(place.remainder_tripoint));
        if (waiting != squares.end()) { return waiting->second; }
    }
    return overmaps.seen(p);
}

auto discovery::set(const tripoint_abs_omt& p, const bool seen) -> void {
    change(p, {.seen = seen, .makes_ore = true});
}

auto discovery::mark(const tripoint_abs_omt& p, const bool seen) -> void {
    change(p, {.seen = seen, .makes_ore = false});
}

auto discovery::change(const tripoint_abs_omt& p, const square_change& wanted) -> void {
    const auto square = overmaps.get_om_global(p);
    auto& om = *square.om;
    auto& land = region_of(om);
    const auto is_seen = [&] { return std::as_const(om).seen(square.local); };
    if (land.closed || !overmap::inbounds(square.local)) {
        if (is_seen() != wanted.seen) {
            land.refused = land.closed.value_or(_("That square is outside the world."));
        }
        return;
    }
    const auto index = index_of(square.local);
    const auto waiting = land.squares.find(index);
    const auto was_seen = waiting != land.squares.end() ? waiting->second : is_seen();
    // Check the seen flag first: most tiles are already seen, and the terrain match is slow.
    if (wanted.makes_ore && !was_seen
        && is_ot_match("empty_rock", overmaps.ter(p), ot_match_type::type)) {
        om.spawn_ores(p);
    }
    if (is_seen() == wanted.seen) {
        land.squares.erase(index);
    } else {
        land.squares.insert_or_assign(index, wanted.seen);
    }
}

auto discovery::reveal(const reveal_area& area) -> bool {
    const auto& [center, radius, filter] = area;
    auto found = false;
    for (auto x = -radius; x <= radius; ++x) {
        for (auto y = -radius; y <= radius; ++y) {
            const auto p = center + point(x, y);
            if (seen(p)) { continue; }
            if (trigdist && x * x + y * y > radius * radius) { continue; }
            if (filter && !filter(overmaps.ter(p))) { continue; }
            found = true;
            set(p, true);
        }
    }
    return found;
}

auto discovery::commit() -> discovered {
    struct refusal {
        region_key where;
        std::string reason;
    };
    auto result = discovered{};
    auto refusals = std::vector<refusal>{};
    const auto send = [&](overmap& om, const std::unordered_map<int, bool>& squares) {
        const auto lock = std::lock_guard(copy_lock);
        for (const auto value : {true, false}) {
            auto wanted = std::vector<int>{};
            for (const auto& [index, seen] : squares) {
                if (seen == value && std::as_const(om).seen(square_at(index)) != value) {
                    wanted.push_back(index);
                }
            }
            std::ranges::sort(wanted);
            const auto runs = runs_of(wanted);
            // The libc++ of the Windows build has no std::views::chunk.
            for (auto rest = std::span(runs); !rest.empty();) {
                const auto part = rest.first(std::min(rest.size(), most_runs));
                rest = rest.subspan(part.size());
                result.count += send_land(om, {.seen = value, .runs = part});
            }
        }
    };
    const auto collected = std::exchange(regions, {});
    for (const auto& [pos, land] : collected) {
        auto reason = land.refused;
        if (!land.squares.empty()) {
            // Looked up again: no overmap has to stay in memory for this.
            auto& om = overmaps.get(pos);
            if (const auto closed = refusal_of(om.notes_copy())) {
                reason = closed;
            } else {
                try {
                    send(om, land.squares);
                } catch (const std::exception& err) { reason = err.what(); }
            }
        }
        if (reason) {
            refusals.push_back(
                {.where = {overmaps.get_dimension_id().str(), pos}, .reason = *reason});
        }
    }
    result.refused = !refusals.empty();
    // Last, because a message draws the map and can start another discovery.
    for (const auto& [where, reason] : refusals) { tell_refusal(where, reason); }
    return result;
}

auto discovery::region_of(overmap& om) -> region& {
    const auto [found, is_new] = regions.try_emplace(om.pos());
    if (is_new) { found->second.closed = refusal_of(om.notes_copy()); }
    return found->second;
}

} // namespace overmap_notes
