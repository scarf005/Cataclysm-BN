#include "item_actions.h"

#include "avatar.h"
#include "avatar_action.h"
#include "engine_client_contract.h"
#include "examine_item_menu.h"
#include "flag.h"
#include "input.h"
#include "item.h"
#include "item/item_action.h"
#include "item/item_menu.h"
#include "itype.h"
#include "iuse.h"
#include "iuse_actor.h"
#include "output.h"
#include "translations.h"

#include <algorithm>
#include <array>
#include <ranges>
#include <string_view>

namespace engine_client {
namespace {
/// Where an action stands in the menu.
struct place {
    /// The id the protocol gives it.
    std::string_view id;
    /// The action and the input context that name it and hold its keys.
    std::string_view action;
    std::string_view group;
    /// Whether the native action takes an item from the avatar's square. The verbs of a row say so
    /// themselves.
    bool on_ground = true;
    std::string_view context = "INVENTORY_ITEM";
};

constexpr auto places = std::array{
    place{.id = "pickup", .action = "pickup", .group = "take", .context = "DEFAULTMODE"},
    place{.id = "ACTIVATE", .action = "ACTIVATE", .group = "use"},
    place{.id = "EAT", .action = "EAT", .group = "use"},
    place{.id = "READ", .action = "READ", .group = "use"},
    place{.id = "wear", .action = "WEAR", .group = "equip"},
    place{.id = "take_off", .action = "TAKE_OFF", .group = "equip"},
    place{.id = "CHANGE_SIDE", .action = "CHANGE_SIDE", .group = "equip", .on_ground = false},
    place{.id = "wield", .action = "WIELD", .group = "equip"},
    place{.id = "unwield", .action = "UNWIELD", .group = "equip"},
    place{.id = "RELOAD", .action = "RELOAD", .group = "load"},
    place{.id = "PART_RELOAD", .action = "PART_RELOAD", .group = "load"},
    place{.id = "UNLOAD", .action = "UNLOAD", .group = "load"},
    place{.id = "MEND", .action = "MEND", .group = "work", .on_ground = false},
    place{.id = "DISASSEMBLE", .action = "DISASSEMBLE", .group = "work"},
    place{.id = "SALVAGE", .action = "SALVAGE", .group = "work"},
    place{.id = "EXAMINE", .action = "EXAMINE", .group = "info", .context = "INVENTORY"},
    place{.id = "SHOW_KILL_LIST", .action = "SHOW_KILL_LIST", .group = "info"},
    place{.id = "FAVORITE_ADD", .action = "FAVORITE_ADD", .group = "info"},
    place{.id = "FAVORITE_REMOVE", .action = "FAVORITE_REMOVE", .group = "info"},
    place{.id = "REASSIGN", .action = "REASSIGN", .group = "info", .on_ground = false},
    place{.id = "AUTOPICKUP_ADD", .action = "AUTOPICKUP_ADD", .group = "info"},
    place{.id = "AUTOPICKUP_REMOVE", .action = "AUTOPICKUP_REMOVE", .group = "info"},
    place{.id = "DROP_WITH_CLOTHING",
          .action = "DROP_WITH_CLOTHING",
          .group = "info",
          .on_ground = false},
    place{.id = "THROW", .action = "THROW", .group = "drop", .on_ground = false},
    place{.id = "drop", .action = "DROP", .group = "drop"},
};

/// What using `thing` uses: a medicine is taken out of its container.
auto used_part(const item& thing) -> const item& {
    if (thing.is_container_empty()) { return thing; }
    const auto& held = thing.get_contained();
    return held.is_medication() && held.type->has_use() ? held : thing;
}

/// What to call `change`, for which the item data has no better name than "Transform": what it does
/// to a thing that runs on power or fuel; none for any other thing.
auto switch_name(const item& thing, const iuse_transform& change) -> std::optional<std::string> {
    const auto powered =
        thing.ammo_capacity() > 0 || !thing.ammo_types().empty() || thing.has_flag(flag_USE_UPS);
    if (!powered || change.active == thing.is_active()) { return std::nullopt; }
    return change.active ? _("Turn on") : _("Turn off");
}

/// The name the item gives its use, such as "Turn on"; none when it has several to choose from.
auto use_name(const item& thing) -> std::optional<std::string> {
    const auto& used = used_part(thing);
    auto uses = used.type->use_methods;
    uses.merge(used.get_flag_injected_use_methods());
    if (uses.size() != 1) { return std::nullopt; }
    const auto& use = uses.begin()->second;
    auto name = remove_color_tags(use.get_name());
    const auto* const change = dynamic_cast<const iuse_transform*>(use.get_actor_ptr());
    if (change != nullptr
        && name == item_action_generator::generator().get_action_name(use.get_type())) {
        return switch_name(used, *change);
    }
    if (name.empty()) { return std::nullopt; }
    return name;
}

/// Why `thing` has to stay in hand or on the body; none when it can be put away.
auto stays_on(const avatar& you, const item& thing) -> std::optional<std::string> {
    const auto refusal = [](const ret_val<bool>& can) {
        return can.success() ? std::nullopt : std::optional{can.str()};
    };
    if (you.is_wielding(thing)) { return refusal(you.can_unwield(thing)); }
    if (you.is_worn(thing)) { return refusal(you.can_takeoff(thing)); }
    return std::nullopt;
}

/// Why the native lists refuse `at.action` for `thing` now; none when they offer it.
auto reason_against(avatar& you, item& thing, const place& at) -> std::optional<std::string> {
    if (at.action == "RELOAD") { return item_menu::reload_refusal(you, thing); }
    if (at.action == "DROP" || at.action == "THROW" || at.action == "UNWIELD") {
        return stays_on(you, thing);
    }
    if (at.action == "WIELD" && you.is_armed()) {
        if (auto reason = stays_on(you, you.primary_weapon())) { return reason; }
    }
    const auto verdict = item_menu::verdict_of(you, std::string(at.action), thing);
    if (!verdict || verdict->denial.empty()) { return std::nullopt; }
    return verdict->denial;
}

/// Whether the native item menu rates `entry` as something this item is good for.
auto suits(avatar& you, const item& thing, const examine_item_menu::menu_entry& entry) -> bool {
    using examine_item_menu::hint_rating;
    // Anything can be thrown, but not what has to stay in hand, and `stays_on` says so.
    if (entry.action == "THROW") { return true; }
    if (entry.hint == hint_rating::cant) { return false; }
    // Nothing to mend, and nothing worn whose side could change.
    if (entry.action == "MEND" || entry.action == "CHANGE_SIDE") {
        return entry.hint == hint_rating::good;
    }
    // Eating a medicine that has a use is that use.
    if (entry.action == "EAT") {
        const auto& used = used_part(thing);
        if (used.is_medication() && used.has_use()) { return false; }
    }
    const auto verdict = item_menu::verdict_of(you, entry.action, thing);
    return !verdict || verdict->listed;
}
} // namespace

auto item_actions(const world::item_stack& stack) -> std::vector<item_action> {
    auto& you = get_avatar();
    auto& thing = *stack.items.front();
    const auto entries = examine_item_menu::menu_entries(you, thing);
    auto result = std::vector<item_action>{};
    for (const auto& at : places) {
        const auto verb = item_verb_named(at.id).has_value();
        const auto entry =
            std::ranges::find(entries, at.action, &examine_item_menu::menu_entry::action);
        const auto offered =
            verb ? std::ranges::contains(stack.row.actions, at.id)
                 : (at.on_ground || stack.row.slot)
                       && (at.id == "EXAMINE"
                           || (entry != entries.end() && suits(you, thing, *entry)));
        if (!offered) { continue; }
        const auto action = std::string(at.action);
        auto context = input_context(std::string(at.context));
        context.register_action(action);
        auto label = at.id == "ACTIVATE" ? use_name(thing) : std::nullopt;
        if (!label) { label = context.get_action_name(action); }
        if (!verb && entry != entries.end() && entry->number) {
            *label += " (" + std::to_string(*entry->number) + ")";
        }
        auto reason = reason_against(you, thing, at);
        // Choosing what to load is no other thing than loading when neither can be done.
        if (at.id == "PART_RELOAD" && std::ranges::any_of(result, [](const auto& other) {
                return other.id == "RELOAD" && other.reason;
            })) {
            continue;
        }
        result.push_back(
            {.id = std::string(at.id),
             .label = std::move(*label),
             .keys = key_names(inp_mngr.get_input_for_action(action, std::string(at.context))),
             .group = std::string(at.group),
             .reason = std::move(reason)});
    }
    // A gun is loaded more often than anything else, and all it has to use is a tool on its mods.
    if (thing.is_gun()) {
        for (auto& action : result) {
            if (action.id == "ACTIVATE") { action.group = "work"; }
        }
        const auto rank = [](const item_action& action) {
            constexpr auto order =
                std::array<std::string_view, 6>{"take", "load", "equip", "work", "info", "drop"};
            return std::ranges::find(order, action.group) - order.begin();
        };
        std::ranges::stable_sort(result, {}, rank);
    }
    return result;
}

auto can_run_item_action(const world::item_stack& stack, const std::string& id) -> bool {
    return !item_verb_named(id) && std::ranges::any_of(item_actions(stack), [&](const auto& action) {
        return action.id == id && !action.reason;
    });
}

auto run_item_action(const world::item_stack& stack, const std::string& id) -> void {
    auto& you = get_avatar();
    auto& thing = *stack.items.front();
    if (id == "EXAMINE") {
        item_menu::show_info(thing);
        return;
    }
    if (id == "ACTIVATE" && !stack.row.slot) {
        avatar_action::use_item(you, &item_menu::take_for_use(you, thing));
        return;
    }
    const auto run = [&](item& target) {
        const auto entries = examine_item_menu::menu_entries(you, target);
        const auto entry = std::ranges::find(entries, id, &examine_item_menu::menu_entry::action);
        if (entry != entries.end()) { entry->on_select(); }
    };
    if (id != "FAVORITE_ADD" && id != "FAVORITE_REMOVE") {
        run(thing);
        return;
    }
    // The mark is part of what makes items one row, so the whole row takes it.
    for (auto* const each : stack.items) { run(*each); }
}

} // namespace engine_client
