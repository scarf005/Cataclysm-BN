#include "event/records_store.h"

#include "avatar.h"
#include "catacharset.h"
#include "debug.h"
#include "engine_client/calculation.h"
#include "event/records.h"
#include "game.h"
#include "overmap/overmap_store.h"
#include "world.h"

#include <cstdint>
#include <exception>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <utility>

namespace records_store {
namespace {
using nlohmann::json;

/// Whose files the server has. They end with the open world, and a renamed character has others.
struct holder {
    std::uint64_t session = 0;
    std::string player;
    auto operator==(const holder&) const -> bool = default;
};
auto held = std::optional<holder>{};

/// A set belongs to one character save. A deferral lasts until the server finishes a
/// transaction, even if the first world.begin fails.
enum class stage { clean, ready, saving, deferred };
auto pending = stage::clean;

/// Nothing if no server can keep files of this game.
auto present() -> std::optional<holder> {
    return overmap_store::session().transform([](const std::uint64_t session) {
        return holder{.session = session, .player = base64_encode(get_avatar().get_save_id())};
    });
}

auto ask(const std::string& method, json params) -> void {
    params["player"] = base64_encode(get_avatar().get_save_id());
    g->get_active_world()->request("records_store." + method, std::move(params));
}
} // namespace

auto is_held() -> bool { return held && held == present(); }

auto is_saved() -> bool { return is_held() && pending != stage::deferred; }

auto open() -> bool {
    if (is_held()) { return true; }
    held.reset();
    const auto now = present();
    if (!now) { return false; }
    try {
        ask("open", json::object());
    } catch (const calculation::world_in_use&) { throw; } catch (const std::exception& err) {
        DebugLog(DL::Error, DC::Main)
            << "The engine writes the diary and the memorial log itself: " << err.what();
        return false;
    }
    held = now;
    pending = stage::clean;
    return true;
}

auto set(const records::pieces& now) -> void {
    if (!open() || pending == stage::deferred) { return; }
    auto params = json{{"memorial", {{"log", now.log}, {"lines", now.lines}}}};
    // The server takes no empty diary. One that is left out stays as it is.
    if (!now.diary.empty()) { params["diary"] = now.diary; }
    ask("set", std::move(params));
    pending = stage::ready;
}

auto begin_save() -> void {
    if (!is_held()) { return; }
    if (pending == stage::ready) {
        pending = stage::saving;
    } else if (pending == stage::saving) {
        // No commit since the last begin, and no fresh set for this save (travel or death).
        ask("unstage", json::object());
        pending = stage::clean;
    }
}

auto finish_save(const bool saved) -> void {
    if (saved || pending == stage::deferred) { pending = stage::clean; }
}

auto defer() -> void {
    if (!open()) { return; }
    ask("defer", json::object());
    pending = stage::deferred;
}

auto discard() -> void {
    if (!is_held()) { return; }
    try {
        ask("discard", json::object());
        held.reset();
    } catch (const std::exception& err) {
        DebugLog(DL::Error, DC::Main) << "Could not discard the records: " << err.what();
    }
}

auto rename(const std::string& from, const std::string& to) -> void {
    if (held && held->player == from) { held->player = to; }
}

auto forget() -> void { held.reset(); }

} // namespace records_store
