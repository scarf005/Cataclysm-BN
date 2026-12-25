#include "map_extras.h"

#include "../overmap/overmapbuffer.h"
#include "auto_note.h"
#include "calendar.h"
#include "debug.h"
#include "json.h"
#include "mapgen_async.h"
#include "mapgen_constructor.h"
#include "mapgen_server.h"
#include "options.h"
#include "overmap/overmapbuffer_registry.h"
#include "regional_settings.h"
#include "rng.h"
#include "shared_write.h"
#include "thread_pool.h"
#include "translations.h"
#include "type_id_implement.h"
#include "ui.h"
#include "utils/enum_conversions.h"
#include "utils/generic_factory.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"
#include "weighted_list.h"

#include <map>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace io {

template <> auto enum_to_string<map_extra_method>(map_extra_method data) -> std::string {
    switch (data) {
        // *INDENT-OFF*
        case map_extra_method::null:
            return "null";
        case map_extra_method::map_extra_function:
            return "map_extra_function";
        case map_extra_method::mapgen:
            return "mapgen";
        case map_extra_method::update_mapgen:
            return "update_mapgen";
        case map_extra_method::num_map_extra_methods:
            break;
            // *INDENT-ON*
    }
    debugmsg("Invalid map_extra_method");
    abort();
}

} // namespace io

namespace {

auto extras = generic_factory<map_extra>("Map extras", "map_extra");

} // namespace

IMPLEMENT_STRING_ID(map_extra, extras)

namespace MapExtras {

auto mapExtraFactory() -> const generic_factory<map_extra>& { return extras; }

auto get_all_function_names() -> std::vector<std::string> {
    return extras.get_all() | std::views::filter([](const map_extra& extra) {
               return extra.generator_method != map_extra_method::null;
           })
         | std::views::transform([](const map_extra& extra) { return extra.id.str(); })
         | std::ranges::to<std::vector>();
}

auto apply_function(const string_id<map_extra>& id, mapgen_constructor& m) -> void {
    mapgen_server::change(m, {.task = {{"extra", {{"id", id.str()}}}}, .when = calendar::turn});
}

auto note_extra(const mapgen_constructor& m, const string_id<map_extra>& id) -> void {
    const auto& extra = id.obj();
    const auto abs_omt = m.get_abs_omt();
    auto& omap = get_overmapbuffer(m.get_bound_dimension());
    omap.add_extra(abs_omt, id);

    // auto_note_settings (unordered_sets) is not thread-safe, so autonote
    // processing is deferred to the main thread when called from a map job. Without workers a job
    // runs on the main thread, and its note waits all the same.
    if (!is_pool_worker_thread() && !is_worker_mapgen()) {
        auto_notes::auto_note_settings& autoNoteSettings = get_auto_notes_settings();

        autoNoteSettings.set_discovered(id);

        if (get_option<bool>("AUTO_NOTES") && get_option<bool>("AUTO_NOTES_MAP_EXTRAS")) {
            if (autoNoteSettings.has_auto_note_enabled(id)) {
                std::string sprite_prefix;
                if (extra.looks_like && !extra.looks_like->empty()) {
                    sprite_prefix = "SPRITE:" + *extra.looks_like + ";";
                }
                const std::string mx_note =
                    sprite_prefix
                    + string_format(
                        "%s:%s;<color_yellow>%s</color>: <color_white>%s</color>",
                        extra.get_symbol(), get_note_string_from_color(extra.color), extra.name(),
                        extra.description());
                omap.add_note(abs_omt, mx_note);
            }
        }
    } else {
        push_deferred_autonote({m.get_bound_dimension(), abs_omt, id.str()});
    }
}

void debug_spawn_test() {
    uilist mx_menu;
    std::vector<std::string> mx_names;
    for (std::pair<const std::string, map_extras>& region_extra :
         region_settings_map["default"].region_extras) {
        mx_menu.addentry(-1, true, -1, region_extra.first);
        mx_names.push_back(region_extra.first);
    }

    mx_menu.text = _("Test which map extra list?");
    while (true) {
        mx_menu.query();
        const int index = mx_menu.ret;
        if (index >= static_cast<int>(mx_names.size()) || index < 0) { break; }

        std::map<std::string, int> results;
        for (size_t a = 0; a < 32400; a++) {
            map_extras ex = region_settings_map["default"].region_extras[mx_names[index]];
            if (ex.chance > 0 && one_in(ex.chance)) {
                std::string* extra = ex.values.pick();
                if (extra == nullptr) {
                    results[_("none")]++;
                } else {
                    results[*(ex.values.pick())]++;
                }
            } else {
                results[_("none")]++;
            }
        }

        std::multimap<int, std::string> sorted_results;
        for (std::pair<const std::string, int>& e : results) {
            sorted_results.insert(std::pair<int, std::string>(e.second, e.first));
        }
        uilist results_menu;
        results_menu.text = _("Result of 32400 selections:");
        for (std::pair<const int, std::string>& r : sorted_results) {
            results_menu.entries.emplace_back(
                static_cast<int>(results_menu.entries.size()), true, -2,
                string_format("%d x %s", r.first, r.second));
        }
        results_menu.query();
    }
}

} // namespace MapExtras

void map_extra::load(const JsonObject& jo, const std::string&) {
    mandatory(jo, was_loaded, "name", _name);
    mandatory(jo, was_loaded, "description", _description);
    if (jo.has_object("generator")) {
        JsonObject jg = jo.get_object("generator");
        generator_method =
            jg.get_enum_value<map_extra_method>("generator_method", map_extra_method::null);
        mandatory(jg, was_loaded, "generator_id", generator_id);
    }
    if (jo.has_object("path_cost")) {
        JsonObject jp = jo.get_object("path_cost");
        optional(jp, was_loaded, "on_foot", pathing_cost.on_foot);
        optional(jp, was_loaded, "land_vehicle", pathing_cost.land_vehicle);
    }
    optional(jo, was_loaded, "sym", symbol, unicode_codepoint_from_symbol_reader, NULL_UNICODE);
    color = jo.has_member("color") ? color_from_string(jo.get_string("color")) : c_white;
    optional(jo, was_loaded, "looks_like", looks_like);
    optional(jo, was_loaded, "autonote", autonote, false);
}

void map_extra::check() const {
    if (looks_like && looks_like->empty()) {
        debugmsg("map extra (%s) defines empty looks_like id", id.str());
    }
}
