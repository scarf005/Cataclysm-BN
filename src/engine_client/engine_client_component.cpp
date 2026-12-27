#include "engine_client/engine_client_component.h"

#include "action.h"
#include "avatar.h"
#include "engine_client/engine_client_contract.h"
#include "engine_client/engine_client_state.h"
#include "engine_client/screen_lookup.h"
#include "engine_client/squad_followers.h"
#include "game.h"
#include "game_client/client_input.h"
#include "game_client/client_shortcut.h"
#include "game_client/context_interaction.h"
#include "input.h"
#include "map/map.h"
#include "npc.h"
#include "npc/squad_deploy.h"
#include "translations.h"
#include "utils/string_utils.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <ranges>
#include <set>
#include <type_traits>
#include <utility>

namespace engine_client {
namespace {
using game_client::interaction_choice;
using game_client::interaction_snapshot;

struct live_screen {
    std::uint64_t serial = 0;
    const input_context* context = nullptr;
    std::string kind = {};
    std::string role = {};
    view_provider view = {};
    /// What the generic path described the last time the screen was on top, which it still shows
    /// while a prompt it opens covers it; none for a screen with a provider, or one never described
    /// on top.
    std::optional<screen_view> generic = std::nullopt;
};
/// Outermost first, as screens nest.
auto live_screens() -> std::vector<live_screen>& {
    static auto screens = std::vector<live_screen>{};
    return screens;
}
auto mint_serial() -> std::uint64_t {
    static auto last = std::uint64_t{0};
    return ++last;
}

/// Generated affordance ids hold a `:`, which no registered action id does.
auto choose_id(const std::string& component_id) -> std::string {
    return "bn:choose:" + component_id;
}

/// The affordance that sets a list's filter text.
auto filter_id(const std::string& component_id) -> std::string {
    return "bn:filter:" + component_id;
}

/// A list's `select` affordance only moves the cursor; the affordance that runs the row has this
/// prefix before the select's id, which `invoked` takes off again.
constexpr auto activate_prefix = std::string_view{"bn:activate:"};

/// The native name of the first of the actions `ids` that has one: the context's own, else the
/// input manager's default. Empty when native names none: never a word the adapter made up.
auto native_label(const boundary_state& state, const std::vector<std::string>& ids) -> std::string {
    const auto* const context = game_client::active_input_context().context;
    for (const auto& id : ids) {
        const auto found = std::ranges::find(state.actions, id, &action::id);
        if (found != state.actions.end()) { return found->name; }
        // get_action_name answers the id itself when native has no name for it.
        if (context != nullptr && context->get_action_name(id) != id) {
            return context->get_action_name(id);
        }
    }
    return {};
}

/// What the adapter builds besides the tree: the affordances it places, in order.
struct build {
    const interaction_snapshot& native;
    const boundary_state& state;
    std::vector<affordance> affordances = {};
    auto add(affordance value) -> std::string {
        affordances.push_back(std::move(value));
        return affordances.back().id;
    }
};

auto row_of(const interaction_choice& choice) -> row {
    return {
        .id = choice.identity.empty() ? choice.id : choice.identity,
        .native_id = choice.identity.empty() ? std::string{} : choice.id,
        .label = choice.label,
        .description = choice.description,
        .denial = choice.denial,
        .hotkey = choice.hotkey,
        .enabled = choice.enabled,
        .selectable = choice.selectable,
        .selected = choice.selected,
        .columns = choice.columns,
        .favorite = choice.favorite,
        .color = choice.color,
        .key_color = choice.key_color,
        .markup = choice.markup,
        .parent_id = choice.parent_id,
        .nest_color = choice.nest_color,
        .mark = choice.mark,
        .selected_count = choice.selected_count,
        .minimum_count = choice.minimum_count,
        .max = choice.available_count,
        .toggled = choice.toggled,
        .affordance = choice.action_id,
    };
}

/// The registered action that opens a list's filter prompt.
constexpr auto filter_action = "FILTER";

/// The list of the native choices.
constexpr auto choices_id = "list:choices";

auto text_part(std::string id, std::string markup) -> component {
    return {.id = std::move(id), .body = text_body{.markup = std::move(markup)}};
}

auto make_list(build& b) -> std::optional<component> {
    const auto& native = b.native;
    // A filter that leaves no row still shows its list, which is where it is changed.
    if (native.choice_total == 0 && !native.filterable) { return std::nullopt; }
    const auto id = std::string{choices_id};
    auto result = list(
        {.id = id,
         .rows = native.choices | std::views::transform(row_of) | std::ranges::to<std::vector>(),
         .total = native.choice_total,
         .offset = native.choice_offset,
         .filterable = native.filterable});
    // The list says what it holds, also while it is covered and offers no filter.
    if (native.filterable) { std::get<list_body>(result.body).filter = native.filter; }
    if (native.filterable
        && std::ranges::find(b.state.actions, filter_action, &action::id) != b.state.actions.end()) {
        result.affordances.push_back(filter_action);
        // Setting the text runs on the list's screen and opens no prompt; an empty text clears the
        // filter.
        result.affordances.push_back(b.add(
            {.id = filter_id(id),
             .label = native_label(b.state, {filter_action}),
             .args = {.text = text_shape{}},
             .runs = invoke_kind::screen}));
    }
    if (std::get<list_body>(result.body).selection != "none") {
        auto& body = std::get<list_body>(result.body);
        body.activate = b.add(
            {.id = choose_id(id),
             .label = native_label(b.state, {"CONFIRM"}),
             .args = {.row = row_shape{.component_id = id}},
             .runs = invoke_kind::choose});
        result.affordances.push_back(body.activate);
        if (native.follows_cursor) {
            result.affordances.push_back(b.add(
                {.id = "bn:select:" + id,
                 .label = _("Select"),
                 .role = "select",
                 .args = {.row = row_shape{.component_id = id}},
                 .runs = invoke_kind::screen}));
        }
    }
    return result;
}

/// The list below the tabs of its categories, when it has some.
auto make_paged_list(build& b) -> std::optional<component> {
    auto result = make_list(b);
    const auto& [names, shown] = b.native.categories;
    if (!result || names.empty()) { return result; }
    const auto id = std::string{"tabs:categories"};
    auto entries = std::vector<tab_entry>{};
    for (const auto& name : names) {
        const auto index = entries.size();
        entries.push_back(
            {.id = "category:" + std::to_string(index), .label = name, .selected = index == shown});
    }
    return tabs(
        {.id = id,
         .tabs = std::move(entries),
         .select = b.add(
             {.id = "bn:category:" + id,
              .label = _("Show"),
              .args = {.row = row_shape{.component_id = id}},
              .runs = invoke_kind::screen}),
         .child = std::move(*result)});
}

auto make_editors(build& b) -> std::optional<component> {
    auto body = form_body{};
    for (const auto& choice :
         b.native.choices | std::views::filter([](const auto& choice) {
             return choice.editor.has_value();
         })) {
        const auto& editor = *choice.editor;
        body.fields.push_back(
            {.id = choice.id,
             .label = choice.label,
             .description = choice.description,
             .value = editor.value,
             .type = editor.type,
             .max_length = editor.max_length,
             .options =
                 editor.values | std::views::transform([](const auto& value) {
                     return form_option{.id = value.id, .label = value.label};
                 })
                 | std::ranges::to<std::vector>(),
             .min = editor.minimum,
             .max = editor.maximum});
    }
    if (body.fields.empty()) { return std::nullopt; }
    const auto id = std::string{"form:editors"};
    body.submit = b.add(
        {.id = "bn:submit:" + id,
         .label = native_label(b.state, {"CONFIRM"}),
         .args = {.row = row_shape{.component_id = id}, .text = text_shape{}},
         .runs = invoke_kind::submit});
    return component{.id = id, .affordances = {body.submit}, .body = std::move(body)};
}

auto make_field(build& b) -> std::optional<component> {
    if (!b.native.field) { return std::nullopt; }
    const auto& field = *b.native.field;
    const auto id = std::string{"form:field"};
    // The screen's own word for typing is the field's label.
    const auto fill = b.add(
        {.id = "bn:fill:" + id,
         .label = field.label,
         .args = {.text = text_shape{.field_id = field.id}},
         .runs = invoke_kind::fill});
    const auto submit = b.add(
        {.id = "bn:submit:" + id,
         .label = native_label(b.state, {"TEXT.CONFIRM", "CONFIRM"}),
         .role = "confirm",
         .args = {.text = text_shape{.field_id = field.id}},
         .runs = invoke_kind::submit});
    return component{
        .id = id,
        .affordances = {fill, submit},
        .body = form_body{
            .fields =
                {{.id = field.id,
                  .label = field.label,
                  .description = field.description,
                  .value = field.value,
                  .type = field.type,
                  .max_length = field.max_length,
                  .printable = field.printable}},
            .submit = submit}};
}

auto native_affordances(build& b) -> void {
    const auto& native = b.native;
    if (native.allow_cancel) {
        // The cancel is the native QUIT: it takes that action's keys and stands in for it.
        const auto quit = std::ranges::find_if(b.state.actions, [](const action& entry) {
            return entry.id == "QUIT" || entry.id == "TEXT.QUIT";
        });
        const auto found = quit != b.state.actions.end();
        b.add(
            {.id = "bn:cancel",
             .label = native_label(b.state, {"QUIT", "TEXT.QUIT"}),
             .keys = found ? quit->keys : std::vector<std::string>{},
             .role = "cancel",
             .runs = invoke_kind::cancel,
             .covers = found ? quit->id : std::string{}});
    }
    // The keys the screen's handler tests itself are buttons of the screen, never rows of its list.
    for (const auto& key : native.keys) {
        b.add(
            {.id = key.id,
             .label = key.label,
             .keys = key.keys,
             .args = key.of_choice ? arg_shape{.row = row_shape{.component_id = choices_id}}
                                   : arg_shape{},
             .runs = invoke_kind::screen,
             .covers = key.action});
    }
    if (!native.any_key_choice_id.empty()) {
        // The screen's own word: the row any key acknowledges.
        const auto acknowledged =
            std::ranges::find(native.choices, native.any_key_choice_id, &interaction_choice::id);
        b.add(
            {.id = "bn:any_key",
             .label = acknowledged != native.choices.end()
                        ? acknowledged->label
                        : native_label(b.state, {"ANY_INPUT"}),
             .role = "any_key",
             .runs = invoke_kind::choose,
             .target = native.any_key_choice_id});
    }
}

/// Whether `value` or a part inside it is a row of tabs.
auto has_tabs(const component& value) -> bool {
    return std::holds_alternative<tabs_body>(value.body)
        || std::ranges::any_of(value.children, has_tabs);
}

/// The role a registered action plays on every screen that has it: CONFIRM accepts, QUIT leaves,
/// any key acknowledges where a screen names that key, the cursor, paging, tab and scroll actions
/// and the mouse's moves and clicks only navigate, the keybindings menu is the help, and the
/// actions that only resize or rearrange the native window change its layout, and the keys that
/// edit a text field's text are the client's own text box. On the map the cursor keys are steps,
/// which navigate nothing.
auto registered_role(const std::string& id, const bool map) -> std::string {
    // What these change is drawn by the native window alone; the screen publishes the same either
    // way.
    constexpr auto layout = std::array{
        "TOGGLE_WIDE_DISPLAY", "TOGGLE_FULL_HEIGHT_DISPLAY", "TOGGLE_ITEM_INFO", "TOGGLE_EXPANDED",
        "toggle_fullscreen"};
    constexpr auto editing = std::
        array{"TEXT.BACKSPACE", "TEXT.DELETE", "TEXT.CLEAR", "TEXT.PASTE", "TEXT.INPUT_FROM_FILE"};
    constexpr auto navigation = std::array{
        "UP",
        "DOWN",
        "LEFT",
        "RIGHT",
        "LEFTUP",
        "LEFTDOWN",
        "RIGHTUP",
        "RIGHTDOWN",
        "PAGE_UP",
        "PAGE_DOWN",
        "HOME",
        "END",
        "NEXT_TAB",
        "PREV_TAB",
        "NEXT_CATEGORY_TAB",
        "PREV_CATEGORY_TAB",
        "SCROLL_UP",
        "SCROLL_DOWN",
        "MOUSE_MOVE",
        "SELECT",
        "TEXT.LEFT",
        "TEXT.RIGHT",
        "TEXT.UP",
        "TEXT.DOWN",
        "TEXT.HOME",
        "TEXT.END",
        "TEXT.PAGE_UP",
        "TEXT.PAGE_DOWN",
        "LEFT_WIDE",
        "RIGHT_WIDE",
        "UP_WIDE",
        "DOWN_WIDE"};
    return id == "CONFIRM"                    ? "confirm"
         : id == "QUIT"                       ? "cancel"
         : id == "ANY_INPUT"                  ? "any_key"
         : id == "HELP_KEYBINDINGS"           ? "help"
         : std::ranges::contains(layout, id)  ? "layout"
         : std::ranges::contains(editing, id) ? "edit"
         : !map && std::ranges::contains(navigation, id)
             ? "navigate"
             : std::string{};
}

/// Whether the action is a button: only one native names, since the name of an unnamed action is
/// its id.
auto offered(const action& entry) -> bool { return entry.name != entry.id; }

/// Whether the registered action is one of the eight steps of the map.
auto is_step(const std::string& id) -> bool {
    constexpr auto steps = std::array{
        ACTION_MOVE_FORTH, ACTION_MOVE_FORTH_RIGHT, ACTION_MOVE_RIGHT, ACTION_MOVE_BACK_RIGHT,
        ACTION_MOVE_BACK,  ACTION_MOVE_BACK_LEFT,   ACTION_MOVE_LEFT,  ACTION_MOVE_FORTH_LEFT};
    return std::ranges::any_of(steps, [&](const action_id step) {
        return action_ident(step) == id;
    });
}

/// The context's actions as affordances; on the map its steps may be held.
auto registered_affordances(const boundary_state& state, const bool map)
    -> std::vector<affordance> {
    return state.actions | std::views::filter(offered)
         | std::views::transform([&](const auto& entry) {
               return affordance{
                   .id = entry.id,
                   .label = entry.name,
                   .keys = entry.keys,
                   .role = registered_role(entry.id, map),
                   .target = entry.id,
                   .holdable = map && is_step(entry.id)};
           })
         | std::ranges::to<std::vector>();
}

/// Whether the generic path describes the screen: a list of rows, a field and editors, with nothing
/// a screen of its own describes (a target, a drawn window).
auto generic(const interaction_snapshot& native) -> bool {
    using game_client::interaction_kind;
    return native.structured && !native.actions_only
        && (native.kind == interaction_kind::choices || native.kind == interaction_kind::field)
        && !native.target;
}

/// The generic screen of `native`: message, field, list and editors, in reading order.
auto generic_view(const boundary_state& state, const interaction_snapshot& native) -> screen_view {
    auto b = build{.native = native, .state = state};
    auto parts = std::vector<component>{};
    const auto add = [&](std::optional<component> part) {
        if (part) { parts.push_back(std::move(*part)); }
    };
    if (!native.message.empty()) {
        parts.push_back(
            {.id = "text:message",
             .body = text_body{.markup = native.message, .tone = native.message_tone}});
    }
    add(make_field(b));
    // The row any key acknowledges is the `any_key` affordance, not a row to pick.
    const auto only_acknowledgement =
        !native.any_key_choice_id.empty()
        && std::ranges::all_of(native.choices, [&](const auto& choice) {
               return choice.id == native.any_key_choice_id;
           });
    if (!only_acknowledgement) { add(make_paged_list(b)); }
    add(make_editors(b));
    // The message asks what the parts after it answer.
    if (parts.size() > 1 && parts.front().id == "text:message") {
        std::get<text_body>(parts.front().body).role = "prompt";
    }
    native_affordances(b);
    const auto focused =
        std::ranges::find(native.choices, native.focus_choice_id, &interaction_choice::id);
    const auto focus_row =
        focused != native.choices.end() ? row_of(*focused).id
        : native.focus_identity.empty()
            ? native.focus_choice_id
            : native.focus_identity;
    auto result = screen_view{
        .title = native.title,
        .affordances = std::move(b.affordances),
        .focus_row = focus_row,
        .refresh_ms = native.refresh_ms};
    result.root =
        parts.empty() ? text_part("text:message", "")
        : parts.size() == 1
            ? std::move(parts.front())
            : split({.id = "split:root", .children = std::move(parts)});
    // Only a component the tree holds; an off-page row's list may not be there.
    const auto focus =
        !native.focus_choice_id.empty() ? choices_id
        : native.field
            ? "form:field"
            : "";
    if (find_component(*result.root, focus) != nullptr) { result.focus_component = focus; }
    return result;
}

/// A screen that only draws itself: what the terminal shows, and the input its loop reads raw. Its
/// registered actions follow as for any screen. A client's keyboard takes the key, so it is no
/// button.
auto drawn_view(const boundary_state& state) -> screen_view {
    return {
        .title = state.interaction ? state.interaction->title : std::string{},
        .root = component{.id = "canvas:screen", .body = game_client::composed_canvas()},
        .affordances = {key_affordance()},
    };
}

/// One current route or stance marker for each live follower.
auto follower_waypoints(const boundary_state& state) -> std::vector<waypoint_plan> {
    auto result = std::vector<waypoint_plan>{};
    if (!g || !state.ready.game_ready) { return result; }
    constexpr auto colors = std::array{
        "c_light_cyan", "c_yellow", "c_light_green", "c_pink", "c_light_blue", "c_light_red",
    };
    for (const auto* member : squad_followers()) {
        const auto from = map_local_to_abs(g->m, member->bub_pos());
        auto to = from;
        auto label = std::string{member->is_guarding() ? "Guard" : "Follow"};
        // A guard stays put. The path left from following is not where they are headed, and one
        // told to guard in talk has no post recorded but the square they stand on.
        if (const auto deployed = squad_deploy::current(*member)) {
            to = deployed->target;
            label = deployed->state == squad_deploy::progress::holding ? "Hold" : "Deploy";
        } else if (member->is_guarding() && !member->is_patrolling()) {
            if (member->guard_pos != tripoint_abs_ms::min()) { to = member->guard_pos; }
        } else if (member->goto_to_this_pos) {
            to = *member->goto_to_this_pos;
            label = "Move";
        } else if (!member->path.empty()) {
            to = map_local_to_abs(g->m, member->path.back());
            label = squad_route_label(*member);
        } else if (member->guard_pos != tripoint_abs_ms::min()
                   && (member->guard_pos != from || member->is_guarding())) {
            to = member->guard_pos;
            label = "Guard";
        } else if (member->is_following()) {
            to = map_local_to_abs(g->m, g->u.bub_pos());
        }
        result.push_back({
            .actor = member->name,
            .from = squad_position(from),
            .legs = {{.to = squad_position(to), .label = std::move(label)}},
            .color_hint = colors[result.size() % colors.size()],
        });
    }
    return result;
}

/// The map: the streamed world, the map's clicks and item rows, and its actions.
auto map_view(const boundary_state& state) -> screen_view {
    auto result = screen_view{
        .role = "map",
        .root =
            component{
                .id = "map:world",
                .affordances = {"bn:travel", "bn:context"},
                .body =
                    map_body{
                        .item_lists =
                            {
                                {.id = ground_rows, .label = _("Ground"), .verb = _("Pick up")},
                                {.id = inventory_rows, .label = _("Inventory"), .verb = _("Drop")},
                            },
                        .waypoints = follower_waypoints(state),
                    },
            },
        .affordances =
            {
                {.id = "bn:travel",
                 .label = native_label(state, {"SELECT"}),
                 .args = {.pos = pos_shape{}},
                 .runs = invoke_kind::travel},
                {.id = "bn:context",
                 .label = native_label(state, {"SEC_SELECT"}),
                 .args = {.pos = pos_shape{}},
                 .runs = invoke_kind::context},
                {.id = "bn:pickup",
                 .label = native_label(state, {"pickup"}),
                 .args = {.row = row_shape{.component_id = ground_rows},
                          .count = count_shape{.min = 1}},
                 .runs = invoke_kind::pickup},
                {.id = "bn:drop",
                 .label = native_label(state, {"drop"}),
                 .args = {.row = row_shape{.component_id = inventory_rows},
                          .count = count_shape{.min = 1}},
                 .runs = invoke_kind::drop},
            },
    };
    return result;
}

/// The shortcut bar: every data-defined button whose action the map's input context names. The
/// label and keys are the map context's own, so a covered map still shows them; the button runs
/// only while the map is on top.
auto shortcuts_of(const boundary_state& state, const bool top) -> std::vector<shortcut> {
    // The actions and names the map registers are the same for the whole run.
    static const auto context = get_default_mode_input_context();
    static const auto registered = context.get_registered_actions_copy();
    const auto runnable = [&](const std::string& id) {
        return top && state.ready.accepts_registered_actions
            && std::ranges::any_of(state.actions, [&](const action& entry) {
                   return entry.id == id && offered(entry);
               });
    };
    return client_shortcuts::all() | std::views::filter([&](const client_shortcut& entry) {
               return std::ranges::contains(registered, entry.action);
           })
         | std::views::transform([&](const client_shortcut& entry) {
               return shortcut{
                   .affordance_id = entry.action,
                   .label = context.get_action_name(entry.action),
                   .keys = key_names(inp_mngr.get_input_for_action(entry.action, "DEFAULTMODE")),
                   .icon = entry.icon,
                   .glyph = entry.glyph,
                   .enabled = runnable(entry.action)};
           })
         | std::views::filter([&](const shortcut& entry) {
               return entry.label != entry.affordance_id;
           })
         | std::ranges::to<std::vector>();
}

/// One entry of the stack before its content is read.
struct slot {
    std::string id = {};
    std::string kind = {};
    std::string role = {};
    std::string context = {};
    const view_provider* view = nullptr;
    /// The context the live screen reads input in; nullptr for an entry that is no scope.
    const input_context* input = nullptr;
    /// The live screen's last generic description, which `screen_of` keeps; nullptr for an entry
    /// that is no scope.
    std::optional<screen_view>* generic = nullptr;
    bool map = false;
};

auto slots_of(const boundary_state& state) -> std::vector<slot> {
    auto result = std::vector<slot>{};
    if (state.ready.game_ready) {
        result.push_back(
            {.id = "screen:map:" + state.epoch, .kind = "map", .role = "map", .map = true});
    }
    for (auto& screen : live_screens()) {
        result.push_back(
            {.id = "screen:" + std::to_string(screen.serial),
             .kind = screen.kind,
             .role = screen.role,
             .context = screen.context->get_category(),
             .view = &screen.view,
             .input = screen.context,
             .generic = &screen.generic});
    }
    // A view that reads input without a scope lives for one read: its id is new on every boundary,
    // so a key meant for the last one never lands on the next.
    const auto active = game_client::active_input_context();
    const auto scoped =
        active.context != nullptr && std::ranges::any_of(live_screens(), [&](const auto& screen) {
            return screen.context == active.context;
        });
    const auto beside_map = !active.category.empty() && active.category != "DEFAULTMODE";
    if (!scoped && (state.interaction || result.empty() || beside_map)) {
        result.push_back(
            {.id = "screen:read:" + state.id,
             .role = state.ready.game_ready ? "dialog" : "screen",
             .context = state.interaction ? state.interaction->context : std::string{}});
    }
    return result;
}

auto clear_affordances(component& value) -> void;
auto give_reason(bool enabled, std::string& denial) -> void;
auto give_reasons(component& value) -> void;

/// A list that activates through a `select` affordance gets an affordance of its own that runs the
/// row, so the select only moves the cursor. `label` is the native name of CONFIRM.
auto separate_activation(
    component& value, std::vector<affordance>& affordances, const std::string& label) -> void {
    if (auto* const body = std::get_if<list_body>(&value.body);
        body != nullptr && !body->activate.empty()) {
        const auto selecting = std::ranges::find_if(affordances, [&](const affordance& entry) {
            return entry.id == body->activate && entry.role == "select";
        });
        if (selecting != affordances.end()) {
            auto activating = *selecting;
            activating.id = std::string{activate_prefix} + activating.id;
            activating.role.clear();
            activating.covers = "CONFIRM";
            activating.label = label.empty() ? activating.label : label;
            value.affordances.push_back(std::exchange(body->activate, activating.id));
            if (!std::ranges::contains(affordances, activating.id, &affordance::id)) {
                affordances.push_back(std::move(activating));
            }
        }
    }
    for (auto& child : value.children) { separate_activation(child, affordances, label); }
}

/// A pane titled as its screen would repeat the window's title: it goes untitled.
auto untitle(component& value, const std::string& title) -> void {
    if (auto* const body = std::get_if<panel_body>(&value.body);
        body != nullptr && body->title == title) {
        body->title.clear();
    }
    for (auto& child : value.children) { untitle(child, title); }
}

/// A row names only an affordance its screen offers.
auto drop_unoffered(component& value, const std::vector<affordance>& offered_affordances) -> void {
    if (auto* const body = std::get_if<list_body>(&value.body)) {
        const auto unoffered = [&](const row& entry) {
            return !std::ranges::contains(offered_affordances, entry.affordance, &affordance::id);
        };
        for (auto& entry : body->rows | std::views::filter(unoffered)) { entry.affordance.clear(); }
    }
    for (auto& child : value.children) { drop_unoffered(child, offered_affordances); }
}

/// What a covered screen without a provider describes now, read from its own interaction while it
/// still registers one, such as a list under the filter prompt it opened; nullopt for none.
auto covered_interaction(const boundary_state& state, const slot& entry)
    -> std::optional<interaction_snapshot> {
    if (entry.input == nullptr) { return std::nullopt; }
    // No more rows than the top screen shows, so the boundary's byte bound holds for both.
    const auto limit =
        state.interaction && state.interaction->choice_total > 0
            ? state.interaction->choices.size()
            : maximum_rows;
    auto live = game_client::interaction_of(*entry.input, {.limit = limit});
    return live && generic(*live) ? live : std::nullopt;
}

/// The content of an entry. Only the top screen reads the native interaction, for it belongs to the
/// view that is reading input now, and only the top has affordances. A covered screen without a
/// provider shows its own interaction while it registers one, such as a list under the filter
/// prompt it opened, else what the generic path described while it was on top.
auto screen_of(const boundary_state& state, const slot& entry, const bool top) -> screen_view {
    auto result = screen_view{};
    auto described = true;
    auto drawn = false;
    const auto active = game_client::active_input_context();
    const auto provided = entry.view != nullptr && *entry.view;
    // A screen on top that the generic path does not describe now keeps nothing older.
    if (top && entry.generic != nullptr) { entry.generic->reset(); }
    if (entry.map) {
        result = map_view(state);
    } else if (provided) {
        result = (*entry.view)(state);
    } else if (top && state.interaction && generic(*state.interaction)) {
        result = generic_view(state, *state.interaction);
        if (entry.generic != nullptr) { *entry.generic = result; }
    } else if (top && active.context != nullptr) {
        result = drawn_view(state);
        drawn = true;
    } else if (const auto live = top ? std::nullopt : covered_interaction(state, entry); live) {
        result = generic_view(state, *live);
    } else if (!top && entry.generic != nullptr && *entry.generic) {
        result = **entry.generic;
    } else {
        described = false;
    }
    // A drawn screen is named by the context it reads input in, and keeps its id while it reads in
    // it, so an invoke queued behind a read still lands. A later context of the same category is
    // another screen.
    result.screen_id =
        drawn ? "screen:" + std::string{active.category} + ":"
                    + std::to_string(active.context->instance())
              : entry.id;
    result.kind =
        drawn && entry.kind.empty() ? to_lower_case(std::string{active.category}) : entry.kind;
    result.role = drawn ? "screen" : entry.role;
    result.context = drawn ? std::string{active.category} : entry.context;
    if (entry.map) { result.shortcuts = shortcuts_of(state, top); }
    if (!top) {
        result.affordances.clear();
        if (result.root) { clear_affordances(*result.root); }
    } else if (described) {
        // Enter on a row is the native CONFIRM; a screen that registers none has no Enter to offer.
        if (provided && result.root
            && std::ranges::contains(state.actions, "CONFIRM", &action::id)) {
            separate_activation(*result.root, result.affordances, native_label(state, {"CONFIRM"}));
        }
        // The registered actions of the context follow the screen's own affordances.
        auto registered = registered_affordances(state, entry.map);
        // The tab actions only navigate where the screen has tabs; elsewhere, such as the worldgen
        // name field's next tab, they are the screen's buttons.
        if (!result.root || !has_tabs(*result.root)) {
            for (auto& entry_action : registered) {
                if (entry_action.id == "NEXT_TAB" || entry_action.id == "PREV_TAB") {
                    entry_action.role.clear();
                }
            }
        }
        // An affordance that performs a registered action answers to its keys, unless it runs a
        // row, which the client runs from the row itself.
        for (auto& own : result.affordances) {
            const auto covered = std::ranges::find(registered, own.covers, &affordance::id);
            if (own.keys.empty() && !own.args.row && !own.covers.empty()
                && covered != registered.end()) {
                own.keys = covered->keys;
            }
        }
        // A registered action that an affordance of the screen performs is not offered a second
        // time, unless it has a denial. An affordance that runs a row performs it only while its
        // list has a row to run.
        const auto performs = [&](const affordance& own) {
            if (!own.args.row) { return true; }
            const auto* const list = part_of(result, own.args.row->component_id);
            const auto ids = list != nullptr ? row_ids(*list) : std::nullopt;
            return list != nullptr && (!ids || !ids->empty());
        };
        std::erase_if(registered, [&](const affordance& offered_action) {
            const auto denied =
                std::ranges::contains(result.denials, offered_action.id, &denial::id);
            return !denied && std::ranges::any_of(result.affordances, [&](const affordance& own) {
                return own.covers == offered_action.id && performs(own);
            });
        });
        for (const auto& [id, reason] : result.denials) {
            const auto found = std::ranges::find(registered, id, &affordance::id);
            if (found != registered.end()) {
                found->enabled = false;
                found->denial = reason;
            }
        }
        // A role has one holder: the screen's own affordance keeps it over the registered action of
        // that role.
        for (auto& offered_action : registered) {
            if (std::ranges::contains(result.affordances, offered_action.role, &affordance::role)) {
                offered_action.role.clear();
            }
        }
        std::ranges::move(registered, std::back_inserter(result.affordances));
    }
    for (auto& offered : result.affordances) { give_reason(offered.enabled, offered.denial); }
    if (result.root) {
        give_reasons(*result.root);
        untitle(*result.root, result.title);
        drop_unoffered(*result.root, result.affordances);
    }
    return result;
}

/// A covered screen offers nothing, so its components name no affordance either.
auto clear_affordances(component& value) -> void {
    value.affordances.clear();
    if (auto* const body = std::get_if<list_body>(&value.body)) { body->activate.clear(); }
    if (auto* const body = std::get_if<tabs_body>(&value.body)) { body->select.clear(); }
    if (auto* const body = std::get_if<form_body>(&value.body)) { body->submit.clear(); }
    for (auto& child : value.children) { clear_affordances(child); }
}

/// Says why the player cannot pick something that is off, where the screen gave no reason of its
/// own.
auto give_reason(const bool enabled, std::string& denial) -> void {
    if (!enabled && denial.empty()) { denial = _("Not available now."); }
}

/// Every row, tab and cell under `value` that is off and could be picked says why; a row that
/// cannot be picked, such as a heading, needs no reason.
auto give_reasons(component& value) -> void {
    if (auto* const body = std::get_if<list_body>(&value.body)) {
        for (auto& entry : body->rows | std::views::filter(&row::selectable)) {
            give_reason(entry.enabled, entry.denial);
        }
    }
    if (auto* const body = std::get_if<tabs_body>(&value.body)) {
        for (auto& tab : body->tabs) { give_reason(tab.enabled, tab.denial); }
    }
    if (auto* const body = std::get_if<grid_body>(&value.body)) {
        for (auto& cell : body->cells) { give_reason(cell.enabled, cell.denial); }
    }
    for (auto& child : value.children) { give_reasons(child); }
}

auto collect_rows(const component& value, std::vector<std::string>& into) -> bool {
    auto own = true;
    if (const auto* const list = std::get_if<list_body>(&value.body)) {
        own = list->offset == 0 && list->total == list->rows.size();
        // A heading, and a row the screen does not let be picked, is no row an affordance names.
        if (own) {
            std::ranges::transform(
                list->rows | std::views::filter([](const row& entry) {
                    return !entry.header && entry.selectable;
                }),
                std::back_inserter(into), &row::id);
        }
    } else if (const auto* const tabs = std::get_if<tabs_body>(&value.body)) {
        std::ranges::transform(
            tabs->tabs | std::views::filter(&tab_entry::enabled), std::back_inserter(into),
            &tab_entry::id);
    } else if (const auto* const grid = std::get_if<grid_body>(&value.body)) {
        std::ranges::transform(
            grid->cells | std::views::filter(&grid_cell::enabled), std::back_inserter(into),
            &grid_cell::id);
        std::ranges::transform(grid->regions, std::back_inserter(into), &grid_region::id);
    } else if (const auto* const form = std::get_if<form_body>(&value.body)) {
        std::ranges::transform(form->fields, std::back_inserter(into), &form_field::id);
    } else if (const auto* const map_view = std::get_if<map_body>(&value.body)) {
        if (map_view->target) {
            std::ranges::transform(
                map_view->target->candidates, std::back_inserter(into),
                &game_client::interaction_target_candidate::id);
        }
    } else if (std::holds_alternative<game_client::interaction_canvas>(value.body)) {
        // Every cell is a row by its place; the screen's input checks it against the terminal.
        own = false;
    }
    // A pane or a split holds the rows of the lists inside it; the page of a tab strip is not its
    // rows.
    const auto holds_parts =
        std::holds_alternative<split_body>(value.body)
        || std::holds_alternative<panel_body>(value.body);
    return own && (!holds_parts || std::ranges::all_of(value.children, [&](const component& child) {
               return collect_rows(child, into);
           }));
}
} // namespace

auto scope_of(const affordance& value) -> expect_scope {
    const auto& args = value.args;
    return args.row || args.pos || args.text ? expect_scope::boundary : expect_scope::screen;
}

auto component_kind(const component& value) -> std::string {
    constexpr auto names =
        std::array{"list", "tabs", "split", "panel", "form", "text", "grid", "map", "canvas"};
    static_assert(names.size() == std::variant_size_v<component_body>);
    return names[value.body.index()];
}

auto find_component(const component& root, const std::string_view id) -> const component* {
    if (root.id == id) { return &root; }
    for (const auto& child : root.children) {
        if (const auto* const found = find_component(child, id)) { return found; }
    }
    return nullptr;
}

auto part_of(const screen_view& view, const std::string_view id) -> const component* {
    return view.root ? find_component(*view.root, id) : nullptr;
}

auto row_ids(const component& value) -> std::optional<std::vector<std::string>> {
    auto result = std::vector<std::string>{};
    if (!collect_rows(value, result)) { return std::nullopt; }
    return result;
}

auto list(list_options options) -> component {
    auto body = list_body{
        .rows = std::move(options.rows),
        .offset = options.offset,
        .activate = options.activate,
        .filterable = options.filterable,
        .filter = std::move(options.filter),
        .empty = std::move(options.empty),
        .rows_shown = options.rows_shown};
    body.total = std::max(options.total.value_or(0), options.offset + body.rows.size());
    auto seen = std::set<std::string>{};
    for (const auto& entry : body.rows) {
        for (const auto& column : entry.columns) {
            if (seen.insert(column.key).second) {
                body.columns.push_back({.key = column.key, .label = column.label});
            }
        }
    }
    if (options.selection.empty()) {
        // A list with no row on this page is still picked from, by rows read later.
        const auto selectable =
            body.rows.empty() || std::ranges::any_of(body.rows, &row::selectable);
        const auto counted = std::ranges::any_of(body.rows, [](const row& entry) {
            return entry.mark || entry.selected_count || entry.max;
        });
        body.selection = !selectable ? "none" : counted ? "multi" : "single";
    } else {
        body.selection = std::move(options.selection);
    }
    auto result = component{.id = std::move(options.id)};
    if (!body.activate.empty()) { result.affordances.push_back(body.activate); }
    if (!options.search.empty()) { result.affordances.push_back(options.search); }
    if (!options.page.empty()) { result.affordances.push_back(options.page); }
    result.body = std::move(body);
    return result;
}

auto panel(panel_options options) -> component {
    auto result = component{
        .id = std::move(options.id),
        .body = panel_body{
            .title = std::move(options.title),
            .subtitle = std::move(options.subtitle),
            .stats = std::move(options.stats),
            .filter = std::move(options.filter)}};
    if (options.child) { result.children.push_back(std::move(*options.child)); }
    return result;
}

auto split(split_options options) -> component {
    return {
        .id = std::move(options.id),
        .body =
            split_body{.active = std::move(options.active), .relation = std::move(options.relation)},
        .children = std::move(options.children)};
}

auto tabs(tabs_options options) -> component {
    auto result = component{
        .id = std::move(options.id),
        .body = tabs_body{.tabs = std::move(options.tabs), .select = options.select},
        .children = children_of(std::move(options.child))};
    if (!options.select.empty()) { result.affordances.push_back(options.select); }
    return result;
}

auto invoke_affordance(invoke_options options) -> affordance {
    return {
        .id = std::move(options.id),
        .label = std::move(options.label),
        .description = std::move(options.description),
        .keys = std::move(options.keys),
        .enabled = options.enabled,
        .denial = std::move(options.denial),
        .role = std::move(options.role),
        .args = std::move(options.args),
        .runs = invoke_kind::screen,
        .covers = std::move(options.covers),
        .group = std::move(options.group),
    };
}

auto key_affordance() -> affordance {
    return {
        .id = "bn:key",
        .label = _("Press a key"),
        .role = "edit",
        .args = {.text = text_shape{}},
        .runs = invoke_kind::key,
    };
}

auto invoked(const input_event& event) -> std::optional<invoked_affordance> {
    const auto& semantic = event.interaction;
    if (!semantic || semantic->operation != game_client::interaction_operation::invoke
        || !semantic->arguments) {
        return std::nullopt;
    }
    const auto activates = semantic->target_id.starts_with(activate_prefix);
    return invoked_affordance{
        .affordance_id = semantic->target_id.substr(activates ? activate_prefix.size() : 0),
        .activates = activates,
        .args = *semantic->arguments};
}

screen_scope::screen_scope(const input_context& context, std::string kind, screen_options options)
    : serial_(mint_serial()) {
    live_screens().push_back(
        {.serial = serial_,
         .context = &context,
         .kind = std::move(kind),
         .role = std::move(options.role),
         .view = std::move(options.view)});
}

screen_scope::~screen_scope() {
    auto& screens = live_screens();
    const auto found = std::ranges::find(screens, serial_, &live_screen::serial);
    if (found != screens.end()) { screens.erase(found); }
}

auto interaction_stack(const boundary_state& state) -> std::vector<screen_view> {
    const auto slots = slots_of(state);
    auto result = std::vector<screen_view>{};
    result.reserve(slots.size());
    for (const auto& entry : slots) {
        result.push_back(screen_of(state, entry, &entry == &slots.back()));
    }
    return result;
}

auto shown_top(const boundary_state& state) -> std::shared_ptr<const screen_view> {
    if (state.stack && !state.stack->empty() && state.id == live_boundary_of(state.epoch)) {
        return {state.stack, &state.stack->back()};
    }
    return std::make_shared<const screen_view>(screen_of(state, slots_of(state).back(), true));
}

auto top_screen(const boundary_state& state) -> screen_view { return *shown_top(state); }

auto shown_row_native_id(const std::string& row_id) -> std::optional<std::string> {
    for (auto offset = std::size_t{0};; offset += maximum_rows) {
        const auto native = game_client::current_interaction(
            {.offset = offset, .limit = maximum_rows});
        if (!native.structured || native.choices.empty()) { return std::nullopt; }
        for (const auto& choice : native.choices) {
            const auto found = row_of(choice);
            if (found.id == row_id) { return found.native_id.empty() ? found.id : found.native_id; }
        }
    }
}

auto read_rows(const choices_request& request, const boundary_state& state)
    -> std::expected<rows_page, error> {
    if (request.epoch != state.epoch) { return std::unexpected(error::stale_epoch); }
    if (request.boundary_id != state.id) { return std::unexpected(error::stale_boundary); }
    if (request.limit == 0 || request.limit > maximum_rows) {
        return std::unexpected(error::resource_limit);
    }
    const auto top = shown_top(state);
    const auto* const found = part_of(*top, request.component_id);
    const auto* const held = found ? std::get_if<list_body>(&found->body) : nullptr;
    if (held == nullptr) { return std::unexpected(error::validation_failed); }
    auto result = rows_page{
        .boundary_id = state.id, .component_id = request.component_id, .total = held->total};
    if (!row_ids(*found) && found->id == choices_id) {
        // The generic list holds one page of a longer native list: the rest is read from the
        // screen.
        auto native = game_client::current_interaction(
            {.offset = request.offset, .limit = request.limit});
        if (!native.structured) { return std::unexpected(error::not_ready); }
        result.total = native.choice_total;
        result.rows =
            native.choices | std::views::transform(row_of) | std::ranges::to<std::vector>();
        return result;
    }
    // Rows the list holds start at its own offset.
    const auto size = held->rows.size();
    const auto first =
        std::min(request.offset > held->offset ? request.offset - held->offset : 0, size);
    const auto last = std::max(
        first,
        std::min(request.offset + request.limit > held->offset
                     ? request.offset + request.limit - held->offset
                     : 0,
                 size));
    result.rows.assign(held->rows.begin() + first, held->rows.begin() + last);
    return result;
}

auto squad_followers() -> std::vector<npc*> {
    auto result = std::vector<npc*>{};
    for (const auto id : g->get_follower_list()) {
        auto* const member = g->critter_by_id<npc>(id);
        if (member && !member->is_dead_state()
            && member->get_dimension() == g->m.get_bound_dimension()
            && is_in_reality_bubble_bounds(member->bub_pos()) && g->m.inbounds(member->bub_pos())) {
            result.push_back(member);
        }
    }
    return result;
}

auto squad_position(const tripoint_abs_ms& at) -> position {
    return {.dim = g->m.get_bound_dimension().str(), .x = at.x(), .y = at.y(), .z = at.z()};
}

auto squad_route_label(const npc& member) -> std::string {
    if (member.is_guarding()) { return "Guard"; }
    if (member.fetching_item) { return "Pick up"; }
    return "Move";
}
} // namespace engine_client
