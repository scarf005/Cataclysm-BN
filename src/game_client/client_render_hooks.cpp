#include "game_client/client_render_hooks.h"

#include "json.h"

#include <algorithm>
#include <vector>

namespace {

auto declared() -> std::vector<game_client::mod_tileset_declaration>& {
    static auto list = std::vector<game_client::mod_tileset_declaration>{};
    return list;
}

} // namespace

auto game_client::declared_mod_tilesets() -> const std::vector<mod_tileset_declaration>& {
    return declared();
}

auto game_client::load_mod_tileset(
    const JsonObject& object, const std::string& base_path, const std::string& full_path) -> void {
    const auto index =
        1 + std::ranges::count(declared(), full_path, &mod_tileset_declaration::full_path);
    declared().push_back(
        {.base_path = base_path,
         .full_path = full_path,
         .index = static_cast<int>(index),
         .compatibility = object.get_string_array("compatibility")});
    object.allow_omitted_members();
}

auto game_client::reset_mod_tileset() -> void { declared().clear(); }
