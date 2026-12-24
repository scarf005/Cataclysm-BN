#include "catalua/item_uses_map.h"

#include "avatar.h"
#include "catalua/catalua_coord.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna_doc.h"
#include "coordinates.h"
#include "item.h"
#include "magic/magic.h"
#include "magic/spellbook_callback.h"
#include "map/submap_load_manager.h"
#include "overmap/overmap_ui.h"
#include "overmap/overmapbuffer.h"
#include "overmap/overmapbuffer_registry.h"
#include "player.h"
#include "popup.h"
#include "type_id.h"
#include "ui.h"
#include "uistate.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace {

/// Makes the overmaps under a square area in parallel. They are made in rings from the center
/// outwards, so that each has neighbors for its roads and rivers to go on from.
auto generate_around(const tripoint_abs_omt& center, const int radius) -> void {
    const auto reach = point_rel_omt(radius, radius);
    const auto middle = project_to<coords::om>(center.xy());
    const auto first = project_to<coords::om>(center.xy() - reach);
    const auto last = project_to<coords::om>(center.xy() + reach);
    auto rings = std::map<int, std::vector<point_abs_om>>{};
    for (auto x = first.x(); x <= last.x(); ++x) {
        for (auto y = first.y(); y <= last.y(); ++y) {
            const auto place = point_abs_om(x, y);
            rings[manhattan_dist(middle, place)].push_back(place);
        }
    }
    // A worker that still loads a border could ask for an overmap that is only half made.
    submap_loader.drain_lazy_loads();
    auto& buffer = get_active_overmapbuffer();
    for (const auto& [distance, places] : rings) { buffer.generate(places); }
}

auto highlight(const sol::table& places) -> void {
    auto& highlighted = uistate.overmap_highlighted_omts;
    highlighted.clear();
    for (auto i = std::size_t{1}; i <= places.size(); ++i) {
        highlighted.insert(places.get<tripoint_abs_omt>(i));
    }
}

auto query_spells(uilist& menu, const sol::table& spells) -> int {
    auto details = spellbook_callback{};
    for (auto i = std::size_t{1}; i <= spells.size(); ++i) {
        details.add_spell(spells.get<spell_id>(i));
    }
    menu.w_width_setup = 80;
    menu.w_height_setup = 24;
    menu.pad_left_setup = 38;
    menu.callback = &details;
    menu.query();
    menu.callback = nullptr;
    return menu.ret;
}

} // namespace

auto cata::item_uses_map::reg_game_api(luna::userlib& lib) -> void {
    DOC("Highlights these places on the overmap, and no others.");
    DOC_PARAMS("places: TripointAbsOmt[]");
    luna::set_fx(lib, "highlight_on_overmap", &highlight);
    DOC("Opens the overmap with this place in the center.");
    luna::set_fx(lib, "show_overmap", [](const tripoint_abs_omt& center) -> void {
        ui::omap::choose_point(center);
    });
}

auto cata::item_uses_map::reg_overmapbuffer(luna::userlib& lib) -> void {
    DOC("Makes all overmaps within a square radius, in parallel. A search of a large area is much faster after this.");
    DOC_PARAMS("center: TripointAbsOmt", "radius: integer");
    luna::set_fx(lib, "generate_around", &generate_around);
}

auto cata::item_uses_map::reg_methods(sol::state& lua) -> void {
    auto search = lua.get<sol::usertype<omt_find_params>>("OmtFindParams");
    DOC("Shows a text while the next search runs.");
    luna::set_fx(
        search, "show_while_searching",
        [](omt_find_params& params, const std::string& text) -> void {
            params.popup = make_shared_fast<throbber_popup>(text);
        });

    auto cast = lua.get<sol::usertype<spell>>("Spell");
    DOC("How many moves this character needs to cast the spell.");
    luna::set_fx(cast, "casting_time", [](const spell& sp, const Character& who) -> int {
        return sp.casting_time(who);
    });

    auto menu = lua.get<sol::usertype<uilist>>("UiList");
    DOC("Like `query`, for a menu with one entry for each of these spells: shows the details of the one under the cursor.");
    DOC_PARAMS("spells: SpellTypeId[]");
    luna::set_fx(menu, "query_spells", &query_spells);

    auto it = lua.get<sol::usertype<item>>("Item");
    DOC("Whether this character has used the item before, such as a map or a book.");
    luna::set_fx(it, "is_used_by", [](const item& used, const Character& who) -> bool {
        return used.already_used_by_player(*who.as_player());
    });
    DOC("Notes that this character has used the item.");
    luna::set_fx(it, "mark_used_by", [](item& used, const Character& who) -> void {
        used.mark_as_used_by_player(*who.as_player());
    });
}
