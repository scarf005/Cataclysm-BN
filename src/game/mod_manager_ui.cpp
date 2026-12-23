#include "catalua.h"
#include "color.h"
#include "debug.h"
#include "mod_manager.h" // IWYU pragma: associated
#include "output.h"
#include "translations.h"
#include "utils/dependency_tree.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"

#include <algorithm>
#include <exception>
#include <iterator>
#include <utility>
#include <vector>

mod_ui::mod_ui(mod_manager& mman): active_manager(mman), mm_tree(active_manager.get_tree()) {}

auto mod_ui::get_information(const MOD_INFORMATION* mod) -> std::string {
    if (mod == nullptr) { return ""; }

    std::string info;

    if (mod->obsolete) {
        info +=
            colorize(_("This mod is marked as obsolete and may contain severe errors."), c_yellow);
        info += "\n";
    }

    if (!mod->license.empty()) {
        info += colorize(_("License"), c_light_blue) + ": ";
        if ((mod->license == "All Rights Reserved") || (mod->license == "Source Available")) {
            // Mod is not FOSS, so color red to indicate they likely do not have rights to create
            // derivatives
            info += colorize(mod->license, c_light_red);
        } else {
            // Mod is (assumed) to be FOSS, so color green
            info += colorize(mod->license, c_light_green);
        }
        info += "\n";
    }

    if (!mod->authors.empty()) {
        info += colorize(vgettext("Author", "Authors", mod->authors.size()), c_light_blue) + ": "
              + enumerate_as_string(mod->authors);
        if (mod->maintainers.empty()) {
            info += "\n";
        } else {
            info += "  ";
        }
    }

    if (!mod->maintainers.empty()) {
        const char8_t* const non_breaking_space = u8":\u00a0";
        info +=
            colorize(vgettext("Maintainer", "Maintainers", mod->maintainers.size()), c_light_blue) +
            // HACK: Cannot fix that without switching whole project to std::u8string.
            +reinterpret_cast<const char*>(non_breaking_space)
            + enumerate_as_string(mod->maintainers) + "\n";
    }

    if (!mod->dependencies.empty()) {
        const auto& deps = mod->dependencies;
        auto str = enumerate_as_string(deps.begin(), deps.end(), [&](const mod_id& e) {
            if (e.is_valid()) {
                return string_format("[%s]", e->name());
            } else {
                return string_format("[<color_red>%s</color>]", e.c_str());
            }
        });
        info += colorize(vgettext("Dependency", "Dependencies", deps.size()), c_light_blue) + ": "
              + str + "\n";
    }

    if (!mod->conflicts.empty()) {
        const auto& list = mod->conflicts;
        auto str = enumerate_as_string(list.begin(), list.end(), [&](const mod_id& e) {
            if (e.is_valid()) {
                return string_format("[%s]", e->name());
            } else {
                return string_format("[<color_dark_gray>%s</color>]", e.str());
            }
        });
        //~ Followed by list of mods the current mod conflicts with
        info += colorize(vgettext("Conflict", "Conflicts", list.size()), c_light_blue) + ": " + str
              + "\n";
    }

    if (!mod->version.empty()) {
        info += colorize(_("Mod version"), c_light_blue) + ": " + mod->version + "\n";
    }

    if (mod->lua_api_version) {
        nc_color col_lua = c_light_blue;
        int this_api = cata::get_lua_api_version();
        nc_color col_api = this_api == *mod->lua_api_version ? c_white : c_yellow;
        info += string_format(
            _("%s: API version %s\n"), colorize(_("Needs Lua"), col_lua),
            colorize(string_format("%d", *mod->lua_api_version), col_api));
    }

    if (!mod->description().empty()) { info += mod->description() + "\n"; }

    info += colorize(_("Mod info path"), c_light_blue) + ": " + mod->path_full + "\n";

    std::string note =
        !mm_tree.is_available(mod->ident) ? mm_tree.get_node(mod->ident)->s_errors() : "";
    if (!note.empty()) { info += colorize(note, c_red); }

    return info;
}

struct conflict_pair {
    mod_id what;
    mod_id with;
};

static auto fmt_conflicts(const std::vector<conflict_pair>& list) -> std::string {
    std::string ret;

    for (const conflict_pair& elem : list) {
        //~ Single entry in the list of which mods conflict with which mods.
        //~ Please be mindful of spaces.
        //~ "%s [%s]" parts are mod names with internal ids.
        //~ The final result reads as "Mod X [id_x] with Mod Y [id_y]"
        ret += string_format(
            _("  %s [%s]\n    with %s [%s]\n"), elem.what->name(), elem.what, elem.with->name(),
            elem.with);
    }

    return ret;
}

static void check_conflict(
    const mod_id& what, const mod_id& with, std::vector<conflict_pair>& ret) {
    auto it = std::find(what->conflicts.begin(), what->conflicts.end(), with);
    if (it != what->conflicts.end()) {
        ret.emplace_back(conflict_pair{what, with});
        return;
    }

    it = std::find(with->conflicts.begin(), with->conflicts.end(), what);
    if (it != with->conflicts.end()) { ret.emplace_back(conflict_pair{what, with}); }
}

static void check_conflicts(
    const mod_id& mod, const std::vector<mod_id>& active_list, std::vector<conflict_pair>& ret) {
    for (const auto& elem : active_list) {
        if (elem.is_valid()) { check_conflict(mod, elem, ret); }
    }
}

auto mod_ui::try_add(const mod_id& mod_to_add, std::vector<mod_id>& active_list) -> ret_val<bool> {
    if (std::ranges::contains(active_list, mod_to_add)) {
        // The same mod can not be added twice. That makes no sense.
        return ret_val<bool>::make_failure(_("The mod is already on the list."));
    }
    if (!mod_to_add.is_valid()) {
        return ret_val<bool>::make_failure(_("Unable to find mod with id \"%s\"."), mod_to_add);
    }
    const MOD_INFORMATION& mod = *mod_to_add;
    dependency_node* checknode = mm_tree.get_node(mod.ident);
    if (!checknode) {
        return ret_val<bool>::make_failure(_("Failed to build dependency tree for the mod."));
    }
    if (checknode->has_errors()) {
        return ret_val<bool>::
            make_failure(_("The mod has dependency problem(s):\n\n%s"), checknode->s_errors());
    }

    // get dependencies of selection in the order that they would appear from the top of the active
    // list
    std::vector<mod_id> dependencies = mm_tree.get_dependencies_of_X_as_strings(mod.ident);

    std::vector<conflict_pair> conflicts;
    check_conflicts(mod_to_add, active_list, conflicts);
    for (const auto& dep : dependencies) { check_conflicts(dep, active_list, conflicts); }
    if (!conflicts.empty()) {
        return ret_val<bool>::make_failure(
            _("The mod or some of its dependencies has conflict(s) with active mods:\n\n%s"),
            fmt_conflicts(conflicts));
    }

    const auto remove_core = [&] {
        const auto core = std::ranges::find_if(active_list, [](const mod_id& id) {
            return id.is_valid() && id->core;
        });
        if (core != active_list.end()) {
            try_rem(std::distance(active_list.begin(), core), active_list);
        }
    };
    if (mod.core) {
        remove_core();
        active_list.insert(active_list.begin(), mod_to_add);
    } else {
        // now check dependencies and add them as necessary
        std::vector<mod_id> mods_to_add;
        bool new_core = false;
        for (auto& i : dependencies) {
            if (!std::ranges::contains(active_list, i)) {
                if (i->core) {
                    mods_to_add.insert(mods_to_add.begin(), i);
                    new_core = true;
                } else {
                    mods_to_add.push_back(i);
                }
            }
        }

        if (new_core) {
            remove_core();
            active_list.insert(active_list.begin(), mods_to_add[0]);
            mods_to_add.erase(mods_to_add.begin());
        }
        // now add the rest of the dependencies serially to the end
        for (auto& i : mods_to_add) { active_list.push_back(i); }
        // and finally add the one we are trying to add!
        active_list.push_back(mod.ident);
    }

    return ret_val<bool>::make_success();
}

void mod_ui::try_rem(size_t selection, std::vector<mod_id>& active_list) {
    if (selection >= active_list.size()) { return; }
    const auto selected = active_list[selection];
    const auto dependents = mm_tree.get_dependents_of_X_as_strings(selected);
    std::erase_if(active_list, [&](const mod_id& id) {
        return id == selected || std::ranges::contains(dependents, id);
    });
}

void mod_ui::try_shift(char direction, size_t& selection, std::vector<mod_id>& active_list) {
    if (direction == '+' && can_shift_up(selection, active_list)) {
        std::swap(active_list[selection], active_list[selection - 1]);
        --selection;
    } else if (direction == '-' && can_shift_down(selection, active_list)) {
        std::swap(active_list[selection], active_list[selection + 1]);
        ++selection;
    }
}

auto mod_ui::can_shift_up(size_t selection, const std::vector<mod_id>& active_list) -> bool {
    if (selection == 0 || selection >= active_list.size()) { return false; }
    const auto& before = active_list[selection - 1];
    return !(before.is_valid() && before->core)
        && !std::ranges::
               contains(mm_tree.get_dependencies_of_X_as_strings(active_list[selection]), before);
}

auto mod_ui::can_shift_down(size_t selection, const std::vector<mod_id>& active_list) -> bool {
    return selection < active_list.size() && can_shift_up(selection + 1, active_list);
}
