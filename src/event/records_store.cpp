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
    return true;
}

auto set(const records::pieces& now) -> void {
    if (!open()) { return; }
    auto params = json{{"memorial", {{"log", now.log}, {"lines", now.lines}}}};
    // The server takes no empty diary. One that is left out stays as it is.
    if (!now.diary.empty()) { params["diary"] = now.diary; }
    ask("set", std::move(params));
}

auto discard() -> void {
    if (!is_held()) { return; }
    try {
        ask("discard", json::object());
    } catch (const std::exception& err) {
        DebugLog(DL::Error, DC::Main) << "Could not discard the records: " << err.what();
        return;
    }
    held.reset();
}

auto rename(const std::string& from, const std::string& to) -> void {
    if (held && held->player == from) { held->player = to; }
}

auto forget() -> void { held.reset(); }

} // namespace records_store
