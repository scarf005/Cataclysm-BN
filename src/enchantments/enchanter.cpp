#include "enchanter.h"

#include "catalua/catalua_impl.h"
#include "catalua_hooks.h"
#include "catalua_sol.h"
#include "character.h"
#include "craft/consume_requirements.h"
#include "enchantments/enchantment.h"
#include "engine_client/detail_list.h"
#include "flag.h"
#include "game.h"
#include "game_inventory.h"
#include "generic_readers.h"
#include "iexamine.h"
#include "item.h"
#include "itype.h"
#include "json.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "messages.h"
#include "output.h"
#include "player.h"
#include "player_activity.h"
#include "requirements.h"
#include "skill.h"
#include "translations.h"
#include "type_id.h"
#include "uistate.h"
#include "utils/generic_factory.h"
#include "utils/string_formatter.h"
#include "utils/string_utils.h"

#include <algorithm>
#include <map>
#include <numeric>
#include <ranges>
#include <string>
#include <type_traits>
#include <vector>

namespace {

auto run_can_make_callback(const std::string id, const std::string ench_id) -> bool {
    auto& state = *DynamicDataLoader::get_instance().lua.get();
    auto func = cata::get_lua_callback(state, "enchanter_can_make", id);
    if (!func) {
        debugmsg("Lua callback %s for `enchanter_can_make` does not exist. Defaulting to true", id);
        return true;
    }
    auto params = state.lua.create_table();
    params["enchant_info_id"] = ench_id;
    sol::protected_function_result res = func(params);

    check_func_result(res);
    if (res.get_type() != sol::type::boolean) {
        debugmsg(
            "Lua callback %s for `enchanter_can_make` expected boolean result. Defaulting to true",
            id);
        return true;
    }
    return res.get<bool>();
}

auto run_can_use_on_callback(const std::string id, const std::string ench_id, const item& itm)
    -> bool {
    auto& state = *DynamicDataLoader::get_instance().lua.get();
    auto func = cata::get_lua_callback(state, "enchanter_can_use_on", id);
    if (!func) {
        debugmsg("Lua callback %s for `enchanter_can_use_on` does not exist. Defaulting to true",
                 id);
        return true;
    }
    auto params = state.lua.create_table();
    params["enchant_info_id"] = ench_id;
    params["item"] = &itm;
    sol::protected_function_result res = func(params);

    check_func_result(res);
    if (res.get_type() != sol::type::boolean) {
        debugmsg(
            "Lua callback %s for `enchanter_can_use_on` expected boolean result. Defaulting to true",
            id);
        return true;
    }
    return res.get<bool>();
}

/// The width the text of an enchantment is folded to: wide enough that a line only breaks where the
/// text does.
constexpr auto text_width = 1000;

/// The row ids of the options. An option is named by its id, and one listed again by its place
/// among its copies.
auto option_row_ids(const std::vector<enchant_info>& options) -> std::vector<std::string> {
    auto result = std::vector<std::string>{};
    auto seen = std::map<std::string, int>{};
    for (const auto& info : options) {
        const auto copy = seen[info.id]++;
        const auto id = "enchant:" + info.id;
        result.push_back(copy == 0 ? id : id + "#" + std::to_string(copy + 1));
    }
    return result;
}

} // namespace

namespace enchanter {
auto total_requirements(const enchant_info& info) -> requirement_data {
    return std::accumulate(
        info.requirements.begin(), info.requirements.end(), requirement_data(),
        [](const requirement_data& lhs, const std::pair<requirement_id, int>& rhs) {
            return lhs + (*rhs.first * rhs.second);
        });
}

auto enchant_item(Character& who, const enchant_options& opts) -> bool {
    auto& target = opts.target;
    const auto& offers = opts.furniture->enchanter;
    const auto offer = std::ranges::find(offers, opts.enchanter_id, &enchant_info::id);
    if (offer == offers.end()) {
        debugmsg("%s does not offer the enchantment %s.", opts.furniture.str(), opts.enchanter_id);
        return false;
    }

    const auto batches =
        offer->volume_batch_effect
            ? static_cast<int>(target.base_volume() / offer->volume_per_batch)
            : 1;
    const auto needed = total_requirements(*offer) * std::max(1, batches);
    who.invalidate_crafting_inventory();
    if (!needed.can_make_with_inventory(who.crafting_inventory(), return_true<item>)) {
        return false;
    }
    crafting::consume_requirements(who, needed, return_true<item>);
    who.invalidate_crafting_inventory();
    target.add_enchantment(offer->to_enchant_with);
    target.set_var(offer->count_var, target.get_var<int>(offer->count_var, 0) + 1);
    if (offer->applied_flag_id.is_valid()) { target.set_flag(offer->applied_flag_id); }
    return true;
}

auto enchantment_info(const enchant_info& info, Character& crafter, int fold_width, item& itm)
    -> std::vector<std::string> {
    units::volume vol = itm.base_volume();
    std::ostringstream oss = std::ostringstream();

    oss << string_format(_("Result Info:\n "));

    for (const std::string& str : info.to_enchant_with->get_effect_string(true)) {
        oss << "  " << str << "\n";
    }

    if (info.max_count > 0) {
        int count = itm.get_var<int>(info.count_var, 0);
        oss << string_format(_("Applications Left: %d"), info.max_count - count);
    }

    if (info.required_skills.size() > 0) {
        oss << "\n";
        oss << string_format(_("Required Skills:\n"));
        for (const auto& [skill_id, level] : info.required_skills) {
            oss << string_format("  <color_cyan>%s</color>: %d\n", skill_id->name(), level);
        }
    }

    oss << "\n";

    oss << string_format(
        _("Time to complete: <color_cyan>%s</color>\n"),
        to_string(info.time_to_enchant
                  * std::max(1, (info.volume_time_effect ? int(vol / info.volume_per_time) : 1))));


    if (info.requirements.size() > 0) {
        auto crafting_inv = crafter.crafting_inventory(true);
        auto real_req =
            total_requirements(info)
            * std::max(1, (info.volume_batch_effect ? int(vol / info.volume_per_batch) : 1));
        std::vector<std::string> tools =
            real_req.get_folded_tools_list(fold_width, c_white, crafting_inv, 1);
        std::vector<std::string> comps = real_req.get_folded_components_list(
            fold_width, c_white, crafting_inv, return_true<item>, 1, "");

        oss << "\n";
        for (const std::string& str : tools) { oss << str << "\n"; }
        for (const std::string& str : comps) { oss << str << "\n"; }
    }

    std::vector<std::string> result = foldstring(oss.str(), fold_width);
    return result;
}

auto enchantment_selector_menu(std::vector<enchant_info> options, Character& user, item& itm)
    -> int {
    const auto vol = itm.base_volume();
    const auto crafting_inv = user.crafting_inventory(true);
    // Why the player cannot apply the option to the item now; empty when they can.
    const auto refusal_of = [&](const enchant_info& info) -> std::string {
        const auto total_reqs =
            total_requirements(info)
            * std::max(1, (info.volume_batch_effect ? int(vol / info.volume_per_batch) : 1));
        if (!total_reqs.can_make_with_inventory(crafting_inv, return_true<item>)) {
            return _("You have insufficient items to make this enchantment.");
        }
        if (itm.get_var<int>(info.count_var, 0) >= info.max_count) {
            return _("You have already applied this enchantment too many times.");
        }
        return {};
    };
    const auto row_ids = option_row_ids(options);
    auto chosen = -1;
    detail_list::show({
        .kind = "enchanter",
        .role = "screen",
        .keys = "CRAFTING",
        .read =
            [&] {
                auto view = detail_list::view{.title = _("Enchantment Options")};
                for (const auto& [id, info] : std::views::zip(row_ids, options)) {
                    const auto refusal = refusal_of(info);
                    view.rows.push_back(
                        {.id = id,
                         .label = info.name,
                         .denial = refusal,
                         .enabled = refusal.empty()});
                }
                return view;
            },
        .describe = [&](const std::size_t index) -> detail_list::details {
            return {.title = _("Enchantment Info"),
                    .text = join(enchantment_info(options[index], user, text_width, itm), "\n")};
        },
        .pick =
            [&](const std::size_t index) {
                const auto refusal = refusal_of(options[index]);
                if (!refusal.empty()) {
                    popup(refusal);
                    return false;
                }
                chosen = static_cast<int>(index);
                return true;
            },
    });
    return chosen;
}

} // namespace enchanter

void enchant_info::deserialize(JsonIn& jin) {
    JsonObject obj = jin.get_object();
    mandatory(obj, false, "id", id);
    mandatory(obj, false, "name", name);
    mandatory(obj, false, "enchant", to_enchant_with);
    mandatory(obj, false, "time_to_enchant", time_to_enchant, time_reader());
    optional(obj, false, "volume_per_time", volume_per_time, volume_reader());
    optional(obj, false, "volume_time_effect", volume_time_effect, false);
    optional(obj, false, "volume_per_batch", volume_per_batch, volume_reader());
    optional(obj, false, "volume_batch_effect", volume_batch_effect, false);
    optional(obj, false, "applied_flag", applied_flag_id, flag_NULL);
    optional(obj, false, "count_var", count_var, "ENCH_COUNT");
    optional(obj, false, "max_count", max_count, -1);
    optional(obj, false, "can_make", can_make, "");
    optional(obj, false, "can_use_on", can_use_on, "");
    // Requirements
    if (obj.has_string("using")) {
        requirements = {{requirement_id(obj.get_string("using")), 1}};
    } else if (obj.has_array("using")) {
        requirements.clear();
        for (JsonArray cur : obj.get_array("using")) {
            requirements.emplace_back(requirement_id(cur.get_string(0)), cur.get_int(1));
        }
    } else {
        requirements.clear();
        // Construct a requirement to capture "components", "qualities", and
        // "tools" that might be listed.
        requirement_id req_id;
        int i = 0;
        do {
            req_id = requirement_id(string_format("inline_enchanter_requirements_%s_%d", name, i));
        } while (req_id.is_valid());
        requirement_data::load_requirement(obj, req_id);
        requirements.emplace_back(req_id, 1);
    }
    // Skills
    if (obj.has_array("skill_levels")) {
        for (JsonValue val : obj.get_array("skill_levels")) {
            JsonObject iobj = val.get_object();
            required_skills[skill_id(iobj.get_string("skill"))] = iobj.get_int("level");
        }
    }
}

void iexamine::enchanter(player& p, const tripoint_bub_ms& pos) {
    map& here = get_map();
    const furn_id& furn_id = here.furn(pos);
    if (furn_id->enchanter.size() == 0) { debugmsg("Enchanter iuse has no enchanter info"); }
    std::vector<enchant_info> valid_infos;
    for (enchant_info info : furn_id->enchanter) {
        bool quit = false;
        for (const auto& [skill_id, level] : info.required_skills) {
            if (p.get_skill_level(skill_id, false) < level) {
                quit = true;
                break;
            }
        }
        if (quit) { continue; }

        if (info.can_make != "" && !run_can_make_callback(info.can_make, info.id)) { continue; }

        valid_infos.push_back(info);
    }
    if (valid_infos.size() == 0) {
        popup("You are unable to make anything here yet.");
        return;
    }

    item* to_ench = g->inv_map_splice(
        [&](const item& e) {
            for (enchant_info info : valid_infos) {
                if (e.get_var<int>(info.count_var, 0) >= info.max_count) { continue; }
                if (info.can_use_on != ""
                    && !run_can_use_on_callback(info.can_use_on, info.id, e)) {
                    continue;
                }
                return true;
            }
            return false;
        },
        _("Enchant What?"), 1, _("You dont have a suitable item to enchant here"));

    if (!to_ench) { return; }

    std::vector<enchant_info> infos;
    for (enchant_info info : valid_infos) {
        if (info.can_use_on != "" && !run_can_use_on_callback(info.can_use_on, info.id, *to_ench)) {
            continue;
        }
        infos.push_back(info);
    }

    int index = enchanter::enchantment_selector_menu(infos, p, *to_ench);
    if (index != -1) {
        auto info = infos[index];
        const auto moves =
            to_moves<int>(info.time_to_enchant)
            * std::max(
                1,
                (info.volume_time_effect ? int(to_ench->base_volume() / info.volume_per_time) : 1));
        auto act = std::make_unique<player_activity>(activity_id("ACT_ENCHANT"), moves);
        act->name = to_ench->display_name();
        act->add_tool(to_ench);
        act->str_values = {furn_id.id().str(), info.id};
        p.assign_activity(std::move(act));
    }
}
