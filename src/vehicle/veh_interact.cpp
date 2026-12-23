#include "veh_interact.h"

#include "../overmap/overmapbuffer.h"
#include "activity_handlers.h"
#include "avatar.h"
#include "avatar_functions.h"
#include "calendar.h"
#include "cata_utility.h"
#include "catacharset.h"
#include "character.h"
#include "character_functions.h"
#include "character_id.h"
#include "craft/consume_requirements.h"
#include "debug.h"
#include "engine_client/engine_client_component.h"
#include "engine_client/engine_client_state.h"
#include "enums.h"
#include "faction.h"
#include "game.h"
#include "game_constants.h"
#include "handle_liquid.h"
#include "item.h"
#include "item/fault.h"
#include "itype.h"
#include "magic/magic.h"
#include "map/map.h"
#include "map/map_selector.h"
#include "math/point.h"
#include "math/tileray.h"
#include "messages.h"
#include "monster.h"
#include "npc.h"
#include "options.h"
#include "output.h"
#include "player.h"
#include "player_activity.h"
#include "requirements.h"
#include "skill.h"
#include "string_input_popup.h"
#include "translations.h"
#include "ui.h"
#include "ui_manager.h"
#include "units.h"
#include "units/units_utility.h"
#include "utils/scaled_by.h"
#include "utils/string_formatter.h"
#include "utils/string_id.h"
#include "utils/string_utils.h"
#include "value_ptr.h"
#include "veh_type.h"
#include "veh_utils.h"
#include "vehicle.h"
#include "vehicle_display.h"
#include "vehicle_part.h"
#include "vehicle_selector.h"
#include "vpart_position.h"
#include "vpart_range.h"
#include "wheel_dimensions.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <numeric>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if defined(TILES)
#    include "vehicle_preview.h"
#else
struct vehicle_preview_window {};
#endif

static const itype_id fuel_type_battery("battery");

static const itype_id itype_battery("battery");
static const itype_id itype_plut_cell("plut_cell");

static const skill_id skill_mechanics("mechanics");

static const quality_id qual_HOSE("HOSE");
static const quality_id qual_JACK("JACK");
static const quality_id qual_LIFT("LIFT");
static const quality_id qual_SELF_JACK("SELF_JACK");

static const trait_id trait_DEBUG_HS("DEBUG_HS");
static const trait_id trait_DEBUG_HT("DEBUG_HT");

static const activity_id ACT_VEHICLE("ACT_VEHICLE");

static const std::string flag_MOUNTABLE("MOUNTABLE");

namespace {

auto spawn_debug_install_base(const vpart_info& vpinfo) -> detached_ptr<item> {
    auto spawned = item::spawn(vpinfo.item);
    if (vpinfo.fuel_type == fuel_type_battery && spawned->ammo_capacity() > 0) {
        spawned->ammo_set(spawned->ammo_default(), -1);
    }
    return spawned;
}

namespace ec = engine_client;

constexpr auto blueprint_id = "veh:blueprint";
constexpr auto parts_id = "veh:parts";
constexpr auto overview_id = "veh:overview";
constexpr auto install_tabs_id = "veh:install:tabs";
constexpr auto install_list_id = "veh:install:list";
constexpr auto cursor_action = "veh:cursor";
constexpr auto parts_select = "veh:parts:select";
constexpr auto overview_select = "veh:overview:select";
constexpr auto install_tab = "veh:install:tab";
constexpr auto install_select = "veh:install:select";
constexpr auto install_filter = "veh:install:filter";
/// The tabs of the install list by id, in the order of its tab names.
constexpr auto install_tab_ids = std::array<
    std::string_view, 8>{"all", "cargo", "light", "util", "hull", "internal", "other", "filter"};
/// Descriptions a client gets are left unfolded, as it folds them to its own width.
constexpr auto unfolded_width = 1000;

/// A task of the main mode bar: the registered action that starts it and its `cant_do` mode.
struct task_action {
    std::string_view action;
    char mode = ' ';
};
constexpr auto task_actions = std::array{
    task_action{.action = "INSTALL", .mode = 'i'},
    task_action{.action = "REPAIR", .mode = 'r'},
    task_action{.action = "MEND", .mode = 'm'},
    task_action{.action = "REFILL", .mode = 'f'},
    task_action{.action = "REMOVE", .mode = 'o'},
    task_action{.action = "SIPHON", .mode = 's'},
    task_action{.action = "UNLOAD", .mode = 'd'},
    task_action{.action = "ASSIGN_CREW", .mode = 'w'},
    task_action{.action = "RELABEL", .mode = 'a'},
    task_action{.action = "CHANGE_SHAPE", .mode = 'p'},
};

/// What the screen says when the task of `mode` cannot start for `reason`, and then leaves
/// everything as it was; none when the task starts.
auto refusal_of(const char mode, const task_reason reason) -> std::optional<std::string> {
    if (reason == CAN_DO) { return std::nullopt; }
    const auto blocked = _("It's too hard to reach the vehicle with the other vehicle in the way");
    switch (mode) {
        case 'i':
            if (reason == INVALID_TARGET) { return _("Cannot install any part here."); }
            break;
        case 'r':
            switch (reason) {
                case DOUBLE_STACK:
                    return blocked;
                case LOW_MORALE:
                    return _("Your morale is too low to repair…");
                case LOW_LIGHT:
                    return _("It's too dark to see what you are doing…");
                case MOVING_VEHICLE:
                    return _("You can't repair stuff while driving.");
                case INVALID_TARGET:
                    return _("There are no damaged parts on this vehicle.");
                default:
                    break;
            }
            break;
        case 'm':
            switch (reason) {
                case DOUBLE_STACK:
                    return blocked;
                case LOW_MORALE:
                    return _("Your morale is too low to mend…");
                case LOW_LIGHT:
                    return _("It's too dark to see what you are doing…");
                case INVALID_TARGET:
                    return _("No faulty parts require mending.");
                case MOVING_VEHICLE:
                    return _("You can't mend stuff while driving.");
                default:
                    break;
            }
            break;
        case 'f':
            switch (reason) {
                case DOUBLE_STACK:
                    return _(
                        "You can't refill that fuel tank, it's too hard to reach with the other vehicle in the way");
                case MOVING_VEHICLE:
                    return _("You can't refill a moving vehicle.");
                case INVALID_TARGET:
                    return _("No parts can currently be refilled.");
                default:
                    break;
            }
            break;
        case 'o':
            if (reason == INVALID_TARGET) { return _("No parts here."); }
            break;
        case 's':
            switch (reason) {
                case DOUBLE_STACK:
                    return _(
                        "It's too hard to siphon from the vehicle with the other vehicle in the way");
                case INVALID_TARGET:
                    return _("The vehicle has no liquid fuel left to siphon.");
                case LACK_TOOLS:
                    return _("You need a <color_red>hose</color> to siphon liquid fuel.");
                case MOVING_VEHICLE:
                    return _("You can't siphon from a moving vehicle.");
                default:
                    break;
            }
            break;
        case 'd':
            switch (reason) {
                case DOUBLE_STACK:
                    return _("You cant unloade with the other vehicle in the way");
                case INVALID_TARGET:
                    return _("The vehicle has no solid fuel left to remove.");
                case MOVING_VEHICLE:
                    return _("You can't unload from a moving vehicle.");
                default:
                    break;
            }
            break;
        case 'w':
            return _("Need at least one seat and an ally to assign crew members.");
        case 'p':
            if (reason == INVALID_TARGET) {
                return _(
                    "No parts here or the part visible from your position does not have different shapes");
            }
            break;
        case 'a':
            if (reason == INVALID_TARGET) { return _("There are no parts here to label."); }
            break;
        default:
            break;
    }
    return std::nullopt;
}

/// The symbol the vehicle view draws for the part shown at the mount of `p`, turned as the view
/// turns the vehicle.
auto part_glyph(const vehicle& veh, const int p) -> int {
    const auto part_direction = normalize(
        270_degrees + veh.part_display_direction(p) - veh.face.dir());
    return special_symbol(tileray(part_direction).dir_symbol(veh.part_sym(p)));
}

/// The name the details pane gives the bonus of `part`; empty for a bonus it does not show.
auto bonus_label_of(const vpart_info& part, const bool small_mode) -> std::string {
    if (part.has_flag(VPFLAG_SEATBELT)) { return small_mode ? _("Str") : _("Strength"); }
    if (part.has_flag("HORN")) { return _("Noise"); }
    if (part.has_flag("MUFFLER")) { return small_mode ? _("NoisRed") : _("Noise Reduction"); }
    if (part.has_flag(VPFLAG_EXTENDS_VISION)) { return _("Range"); }
    if (part.has_flag(VPFLAG_LIGHT) || part.has_flag(VPFLAG_CONE_LIGHT)
        || part.has_flag(VPFLAG_WIDE_CONE_LIGHT) || part.has_flag(VPFLAG_CIRCLE_LIGHT)
        || part.has_flag(VPFLAG_DOME_LIGHT) || part.has_flag(VPFLAG_AISLE_LIGHT)
        || part.has_flag(VPFLAG_EVENTURN) || part.has_flag(VPFLAG_ODDTURN)
        || part.has_flag(VPFLAG_ATOMIC_LIGHT)) {
        return _("Light");
    }
    return {};
}

/// The flags of `part` the details pane lists: whether it is opaque, openable and boardable.
auto flag_labels_of(const vpart_info& part) -> std::string {
    const auto flags = std::array{
        std::pair{"OPAQUE", _("opaque")}, std::pair{"OPENABLE", _("openable")},
        std::pair{"BOARDABLE", _("boardable")}};
    auto label = std::string{};
    for (const auto& [flag, flag_label] : flags) {
        if (part.has_flag(flag)) { label += (label.empty() ? "" : " ") + std::string{flag_label}; }
    }
    return label;
}

/// The power the details pane shows for `part`: its own, else its item's engine displacement.
auto part_power_of(const vpart_info& part) -> int {
    // TODO!: push up
    return part.power != 0 ? part.power : item::spawn_temporary(part.item)->engine_displacement();
}

/// Whether the details pane shows the battery capacity of `part` in place of its power.
auto shows_battery_capacity(const vpart_info& part) -> bool {
    return part.fuel_type == itype_battery && !part.has_flag(VPFLAG_ENGINE)
        && !part.has_flag(VPFLAG_ALTERNATOR);
}

/// What the details pane says of a part the player may install, as stats.
auto part_details(const vpart_info& part) -> std::vector<ec::panel_stat> {
    auto result = std::vector<ec::panel_stat>{
        {.key = "durability", .label = _("Durability"), .value = std::to_string(part.durability)},
        {.key = "damage", .label = _("Damage"), .value = std::to_string(part.dmg_mod), .unit = "%"},
        {.key = "weight",
         .label = _("Weight"),
         .value = string_format("%.1f", convert_weight(part.item->weight)),
         .unit = weight_units()},
    };
    if (part.folded_volume != 0_ml) {
        result.push_back(
            {.key = "folded_volume",
             .label = _("Folded Volume"),
             .value = format_volume(part.folded_volume),
             .unit = volume_units_abbr()});
    }
    if (part.size > 0_ml && part.has_flag(VPFLAG_CARGO)) {
        result.push_back(
            {.key = "capacity",
             .label = _("Capacity"),
             .value = format_volume(part.size),
             .unit = volume_units_abbr()});
    }
    if (const auto label = bonus_label_of(part, false); part.bonus > 0 && !label.empty()) {
        result.push_back({.key = "bonus", .label = label, .value = std::to_string(part.bonus)});
    }
    if (part.has_flag(VPFLAG_WHEEL)) {
        const auto& wheel = part.item->wheel;
        result.push_back(
            {.key = "wheel_diameter",
             .label = _("Wheel Diameter"),
             .value = wheel_dimensions::format_for_display(wheel ? wheel->diameter : 0)});
        result.push_back(
            {.key = "wheel_width",
             .label = _("Wheel Width"),
             .value = wheel_dimensions::format_for_display(wheel ? wheel->width : 0)});
    }
    if (part.epower != 0) {
        result.push_back(
            {.key = "epower",
             .label = _("Electric Power"),
             .value = string_format("%+d", part.epower)});
    }
    if (!part.fuel_type.is_null()) {
        result.push_back(
            {.key = "charge", .label = _("Charge"), .value = item::nname(part.fuel_type)});
    }
    if (part.energy_consumption != 0) {
        result.push_back(
            {.key = "drain",
             .label = _("Drain"),
             .value = string_format("%+d", -part.energy_consumption)});
    }
    if (const auto flags = flag_labels_of(part); !flags.empty()) {
        result.push_back({.key = "flags", .label = _("Flags"), .value = flags});
    }
    if (shows_battery_capacity(part)) {
        if (const auto& battery = part.item->magazine) {
            result.push_back(
                {.key = "battery_capacity",
                 .label = _("Battery Capacity"),
                 .value = std::to_string(battery->capacity)});
        }
    } else if (const auto power = part_power_of(part); power != 0) {
        result.push_back(
            {.key = "power", .label = _("Power"), .value = string_format("%+d", power)});
    }
    return result;
}

/// How the wheels and the hull of a vehicle carry it, as the stats pane colors them.
struct wheel_state {
    /// The vehicle goes on land: it has wheels, or no hull either.
    bool land = false;
    bool boat = false;
    std::string wheels;
    bool wheels_ok = false;
    std::string hull;
    bool floats = false;
};

auto wheel_state_of(const vehicle& veh) -> wheel_state {
    const auto is_boat = !veh.floating.empty();
    const auto suf_land = veh.sufficient_wheel_config();
    const auto bal_land = veh.balanced_wheel_config();
    const auto steer = veh.steering_effectiveness();
    const auto wheels =
        !suf_land && is_boat ? _("<color_light_red>disabled</color>")
        : !suf_land          ? _("<color_light_red>lack</color>")
        : !bal_land          ? _("<color_light_red>unbalanced</color>")
        : steer < 0          ? _("<color_light_red>no steering</color>")
        : steer < 0.033      ? _("<color_light_red>broken steering</color>")
        : steer < 0.5
            ? _("<color_light_red>poor steering</color>")
            : _("<color_light_green>enough</color>");
    const auto floats = veh.can_float();
    return {
        .land = !veh.wheelcache.empty() || !is_boat,
        .boat = is_boat,
        .wheels = wheels,
        .wheels_ok = suf_land && bal_land && steer >= 0.5,
        .hull =
            floats ? _("<color_light_blue>floats</color>") : _("<color_light_red>sinks</color>"),
        .floats = floats,
    };
}

/// The id of the blueprint square over the mount `at`.
auto mount_id(const point& at) -> std::string {
    return "mount:" + std::to_string(at.x) + "," + std::to_string(at.y);
}

/// The mount a blueprint square's id names; none for another id.
auto mount_of(const std::string_view id) -> std::optional<point> {
    constexpr auto prefix = std::string_view{"mount:"};
    if (!id.starts_with(prefix)) { return std::nullopt; }
    const auto rest = id.substr(prefix.size());
    const auto comma = rest.find(',');
    if (comma == std::string_view::npos) { return std::nullopt; }
    const auto read = [](const std::string_view text, int& value) {
        const auto [end, failed] = std::from_chars(text.data(), text.data() + text.size(), value);
        return failed == std::errc{} && end == text.data() + text.size();
    };
    auto result = point{};
    if (!read(rest.substr(0, comma), result.x) || !read(rest.substr(comma + 1), result.y)) {
        return std::nullopt;
    }
    return result;
}

/// The row id of the vehicle's part `index`.
auto part_row_id(const int index) -> std::string { return "part:" + std::to_string(index); }

/// The row id of a part the player may install.
auto vpart_row_id(const vpart_info* part) -> std::string { return "vpart:" + part->get_id().str(); }

/// The row id of the vehicle's part `index` in the overview section `key`, where a part may be
/// listed in more than one.
auto overview_row_id(const std::string& key, const int index) -> std::string {
    return "overview:" + key + ":" + std::to_string(index);
}

/// The heading of an overview section.
auto section_label(const std::string& key) -> std::string {
    return key == "ENGINE"          ? _("Engines")
         : key == "TANK"            ? _("Tanks")
         : key == "BATTERY"         ? _("Batteries")
         : key == "POWER_GENERATOR" ? _("Power generators")
         : key == "REACTOR"         ? _("Reactors")
         : key == "TURRET"          ? _("Turrets")
         : key == "SEAT"
             ? _("Seats")
             : key;
}

struct blueprint_options {
    const vehicle& veh;
    tripoint_mnt_veh cursor;
    /// A client moves the cursor by picking a square.
    bool pickable = false;
};

/// The vehicle as its view draws it, front up: a square for each mount with a part and for each
/// square around them, where a frame may go, with the cursor on the square it is over.
auto blueprint(const blueprint_options& opts) -> ec::component {
    const auto& veh = opts.veh;
    auto low = opts.cursor.xy().raw();
    auto high = low;
    for (const auto p : veh.all_standalone_parts()) {
        const auto at = veh.cpart(p).mount.xy().raw();
        low = point(std::min(low.x, at.x), std::min(low.y, at.y));
        high = point(std::max(high.x, at.x), std::max(high.y, at.y));
    }
    low -= point(1, 1);
    high += point(1, 1);
    // The view turns the vehicle so that its front, the mount's +x, is up.
    const auto square_of = [&](const point& at) {
        return ec::grid_point{.x = at.y - low.y, .y = high.x - at.x};
    };
    const auto affordance = opts.pickable ? std::string{cursor_action} : std::string{};
    auto cells = std::vector<ec::grid_cell>{};
    for (auto x = low.x; x <= high.x; ++x) {
        for (auto y = low.y; y <= high.y; ++y) {
            const auto at = point(x, y);
            const auto shown = veh.part_displayed_at(tripoint_mnt_veh(x, y, opts.cursor.z()));
            auto cell = ec::grid_cell{
                .at = square_of(at), .id = mount_id(at), .glyph = " ", .affordance = affordance};
            if (shown >= 0) {
                cell.glyph = string_from_int(part_glyph(veh, shown));
                cell.label = veh.cpart(shown).name();
                cell.color = string_from_color(veh.part_color(shown));
            }
            cells.push_back(std::move(cell));
        }
    }
    return {
        .id = blueprint_id,
        .affordances =
            opts.pickable ? std::vector<std::string>{cursor_action} : std::vector<std::string>{},
        .body =
            ec::grid_body{
                .cols = high.y - low.y + 1,
                .rows = high.x - low.x + 1,
                .cursor = square_of(opts.cursor.xy().raw()),
                .cells = std::move(cells),
                .blank = ec::grid_cell{.glyph = " ", .affordance = affordance},
            },
    };
}

/// What the description pane says of each of `parts` of `veh`, unfolded.
auto descriptions_of(const vehicle& veh, const std::vector<int>& parts) -> std::string {
    auto result = std::string{};
    for (const auto index : parts) {
        const auto& part = veh.cpart(index);
        result += colorize(part.name(), part.is_broken() ? c_dark_gray : c_light_green) + "\n";
        part.info().format_description(
            result, part.is_broken() ? c_dark_gray : c_light_gray, unfolded_width);
        if (part.has_flag(vehicle_part::carrying_flag)) {
            result += std::string{_("Carrying a vehicle on a rack.")} + "\n";
        }
        if (part.has_flag(vehicle_part::carried_flag)) {
            result += string_format(_("  Part of a %s carried on a rack.\n"), part.carried_name());
        }
        result += "\n";
    }
    return result;
}

struct vehicle_stats_options {
    const vehicle& veh;
    /// What the status line says of the vehicle's damage.
    std::string durability;
    const vehicle_part* most_damaged = nullptr;
    const vehicle_part* most_repairable = nullptr;
};

/// What the stats pane says of the vehicle: how fast and heavy it is, its cargo, damage, drag and
/// fuel.
auto vehicle_stats(const vehicle_stats_options& opts) -> std::vector<ec::panel_stat> {
    const auto& veh = opts.veh;
    auto result = std::vector<ec::panel_stat>{};
    const auto speed_unit = std::string{velocity_units(VU_VEHICLE)};
    const auto speed = [](const double vel) {
        return std::to_string(static_cast<int>(convert_velocity(vel, VU_VEHICLE)));
    };
    const auto idle = !veh.engine_on;
    const auto is_boat = !veh.floating.empty();
    const auto is_ground = !veh.wheelcache.empty() || !is_boat;
    if (veh.is_aircraft() && veh.is_flying_in_air()) {
        result.push_back(
            {.key = "air_speed",
             .label = _("Air safe/top speed"),
             .value = speed(veh.safe_aircraft_velocity(false, idle)) + "/"
                    + speed(veh.max_air_velocity(false, idle)),
             .unit = speed_unit});
        result.push_back(
            {.key = "air_acceleration",
             .label = _("Air acceleration"),
             .value = speed(veh.aircraft_acceleration(false, idle)),
             .unit = speed_unit + "/s"});
    } else {
        if (is_ground) {
            result.push_back(
                {.key = "speed",
                 .label = _("Safe/top speed"),
                 .value = speed(veh.safe_ground_velocity(false, idle)) + "/"
                        + speed(veh.max_ground_velocity(false, idle)),
                 .unit = speed_unit});
            result.push_back(
                {.key = "acceleration",
                 .label = _("Acceleration"),
                 .value = speed(veh.ground_acceleration(false, idle)),
                 .unit = speed_unit + "/s"});
        }
        if (is_boat) {
            result.push_back(
                {.key = "water_speed",
                 .label = _("Water safe/top speed"),
                 .value = speed(veh.safe_water_velocity(false, idle)) + "/"
                        + speed(veh.max_water_velocity(false, idle)),
                 .unit = speed_unit});
            result.push_back(
                {.key = "water_acceleration",
                 .label = _("Water acceleration"),
                 .value = speed(veh.water_acceleration(false, idle)),
                 .unit = speed_unit + "/s"});
        }
    }
    result.push_back(
        {.key = "mass",
         .label = _("Mass"),
         .value = string_format("%.0f", convert_weight(veh.total_mass())),
         .unit = weight_units()});
    if (veh.has_lift()) {
        const auto lift = [&](const bool passive) {
            return string_format(
                "%.0f",
                convert_weight(units::from_newton(veh.total_lift(true, false, idle, passive))));
        };
        result.push_back(
            {.key = "lift",
             .label = _("Maximum lift (act/idle)"),
             .value = lift(false) + "/" + lift(true),
             .unit = weight_units()});
        if (veh.has_part("WING")) {
            result.push_back(
                {.key = "liftoff_speed",
                 .label = _("Liftoff speed"),
                 .value = std::to_string(veh.get_takeoff_speed()),
                 .unit = speed_unit});
        }
    }
    if (is_boat) {
        result.push_back(
            {.key = "buoyancy",
             .label = _("Maximum buoyancy"),
             .value = string_format(
                 "%.0f",
                 convert_weight(units::from_newton(veh.max_buoyancy() + veh.total_balloon_lift()))),
             .unit = weight_units()});
    }
    auto total_cargo = 0_ml;
    auto free_cargo = 0_ml;
    for (const auto& vp : veh.get_any_parts("CARGO")) {
        total_cargo += veh.max_volume(vp.part_index());
        free_cargo += veh.free_volume(vp.part_index());
    }
    result.push_back(
        {.key = "cargo",
         .label = _("Cargo Volume"),
         .value = format_volume(total_cargo - free_cargo),
         .max = format_volume(total_cargo),
         .unit = volume_units_abbr()});
    result.push_back(
        {.key = "status", .label = _("Status:"), .value = remove_color_tags(opts.durability)});
    const auto wheels = wheel_state_of(veh);
    if (wheels.land) {
        result.push_back(
            {.key = "wheels",
             .label = _("Wheels"),
             .value = remove_color_tags(wheels.wheels),
             .tone = wheels.wheels_ok ? "good" : "bad"});
    }
    if (wheels.boat) {
        result.push_back(
            {.key = "boat",
             .label = _("Boat"),
             .value = remove_color_tags(wheels.hull),
             .tone = wheels.floats ? "good" : "bad"});
    }
    if (opts.most_damaged != nullptr && opts.most_damaged->damage_percent()) {
        result.push_back(
            {.key = "most_damaged",
             .label = opts.most_damaged == opts.most_repairable
                        ? _("Most damaged:")
                        : _("Most damaged (can't repair):"),
             .value = opts.most_damaged->name(),
             .tone = "bad"});
    }
    if (opts.most_repairable != nullptr && opts.most_repairable != opts.most_damaged) {
        result.push_back(
            {.key = "needs_repair",
             .label = _("Needs repair:"),
             .value = opts.most_repairable->name(),
             .tone = "bad"});
    }
    result.push_back(
        {.key = "air_drag",
         .label = _("Air drag"),
         .value = string_format("%.2f", veh.coeff_air_drag())});
    if (is_boat) {
        result.push_back(
            {.key = "water_drag",
             .label = _("Water drag"),
             .value = string_format("%.2f", veh.coeff_water_drag())});
    }
    if (is_ground) {
        result.push_back(
            {.key = "rolling_drag",
             .label = _("Rolling drag"),
             .value = string_format("%.2f", veh.coeff_rolling_drag())});
    }
    result.push_back(
        {.key = "static_drag",
         .label = _("Static drag"),
         .value = std::to_string(veh.static_drag(false))});
    result.push_back(
        {.key = "offroad",
         .label = _("Offroad"),
         .value = std::to_string(
             static_cast<int>(veh.k_traction(veh.wheel_area() * veh.average_or_rating()) * 100)),
         .unit = "%"});
    if (is_boat) {
        const auto clearance = veh.water_hull_height() - veh.water_draft();
        result.push_back(
            {.key = "draft",
             .label = _("Draft/clearance"),
             .value = string_format("%.2f/%.2f", veh.water_draft(), clearance),
             .unit = "m",
             .tone = clearance > 0 ? "" : "bad"});
    }
    for (const auto& fuel : veh.get_printable_fuel_types()) {
        result.push_back(
            {.key = "fuel:" + fuel.str(),
             .label = item::nname(fuel),
             .value = std::to_string(veh.fuel_left(fuel)),
             .max = std::to_string(veh.fuel_capacity(fuel))});
    }
    return result;
}

} // namespace

static inline auto status_color(bool status) -> std::string {
    return status ? "<color_green>" : "<color_red>";
}
static inline auto health_color(bool status) -> std::string {
    return status ? "<color_light_green>" : "<color_light_red>";
}

// cap JACK requirements to support arbitrarily large vehicles
static auto jack_quality(const vehicle& veh) -> double {
    const units::quantity<double, units::mass::unit_type> mass =
        std::min(veh.total_mass(), JACK_LIMIT);
    return std::ceil(mass / TOOL_LIFT_FACTOR);
}

/** Can part currently be reloaded with anything? */
static auto can_refill = [](const vehicle_part& pt) { return pt.can_reload(); };

void act_vehicle_siphon(vehicle* veh);
void act_vehicle_unload_fuel(vehicle* veh);

auto veh_interact::serialize_activity() -> std::unique_ptr<player_activity> {
    const auto& you = get_avatar();
    const auto* pt = sel_vehicle_part;
    const auto* vp = sel_vpart_info;

    if (sel_cmd == 'q' || sel_cmd == ' ' || !vp) { return std::make_unique<player_activity>(); }

    int time = 1000;
    switch (sel_cmd) {
        case 'i':
            time = vp->install_time(you);
            break;
        case 'r':
            if (pt != nullptr) {
                if (pt->is_broken()) {
                    time = vp->install_time(you);
                } else if (pt->base->max_damage() > 0) {
                    time = utils::scaled_by({
                        .total = vp->repair_time(you),
                        .cur = pt->base->damage(),
                        .max = pt->base->max_damage(),
                    });
                }
            }
            break;
        case 'o':
            time = vp->removal_time(you);
            break;
        default:
            break;
    }
    if (you.has_trait(trait_DEBUG_HT)) { time = 1; }
    time = std::max(1, time);
    std::unique_ptr<player_activity> res =
        std::make_unique<player_activity>(ACT_VEHICLE, time, static_cast<int>(sel_cmd));

    // if we're working on an existing part, use that part as the reference point
    // otherwise (e.g. installing a new frame), just use part 0
    const vehicle_part* vpt = pt ? pt : &veh->part(0);
    const auto q = bub_to_abs(veh->bub_part_location(*vpt));
    for (const tripoint_abs_ms& p : veh->get_points(true)) { res->coord_set.insert(p); }
    res->values.push_back(q.x());                   // values[0]
    res->values.push_back(q.y());                   // values[1]
    res->values.push_back(q.z());                   // values[2]
    res->values.push_back(vehicle_cursor.x());      // values[3]
    res->values.push_back(vehicle_cursor.y());      // values[4]
    res->values.push_back(vehicle_cursor.z());      // values[5]
    res->values.push_back(veh->index_of_part(vpt)); // values[6]
    res->str_values.push_back(vp->get_id().str());
    res->targets.emplace_back(target);
    // The index of a part changes when another one is removed; its item stays.
    if (pt && sel_cmd != 'i') { res->targets.emplace_back(pt->get_base()); }

    return res;
}

auto veh_interact::run(vehicle& veh, tripoint_mnt_veh p) -> std::unique_ptr<player_activity> {
    veh_interact vehint(veh, p);
    vehint.do_main_loop();
    return vehint.serialize_activity();
}

auto veh_interact::select_part(
    const vehicle& veh, const part_selector& sel, const std::string& title) -> vehicle_part& {
    static vehicle_part null_part;
    vehicle_part* res = &null_part;

    auto act = [&](const vehicle_part& pt) { res = const_cast<vehicle_part*>(&pt); };
    std::function<bool(const vpart_reference&)> sel_wrapper = [sel](const vpart_reference& vpr) {
        return sel(vpr.part());
    };

    const vehicle_part_range vpr = veh.get_all_parts();
    int opts = std::count_if(vpr.begin(), vpr.end(), sel_wrapper);

    if (opts == 1) {
        act(std::find_if(vpr.begin(), vpr.end(), sel_wrapper)->part());

    } else if (opts != 0) {
        veh_interact vehint(const_cast<vehicle&>(veh));
        vehint.title = title.empty() ? _("Select part") : title;
        vehint.overview(sel, act);
    }

    return *res;
}

struct veh_interact::install_info_t {
    int pos;
    size_t tab;
    std::vector<const vpart_info*> tab_vparts;
    std::array<std::string, 8> tab_list;
    std::array<std::string, 8> tab_list_short;
    /// The text the filter tab matches part names with.
    std::string filter;
};

/**
 * Creates a blank veh_interact window.
 */
veh_interact::veh_interact(vehicle& veh, tripoint_mnt_veh p)
    : vehicle_cursor(p),
      veh(&veh),
      main_context("VEH_INTERACT") {
    stored_view_offset = get_avatar().view_offset;
    get_avatar().view_offset = tripoint_rel_ms::zero();

    // Only build the shapes map and the wheel list once
    for (const auto& vp : vpart_info::get_all()) {
        vpart_shapes[vp.name() + vp.item.str()].push_back(&vp);
        if (vp.has_flag("WHEEL")) { wheel_types.push_back(&vp); }
    }

    main_context.register_directions();
    main_context.register_action("QUIT");
    main_context.register_action("INSTALL");
    main_context.register_action("REPAIR");
    main_context.register_action("MEND");
    main_context.register_action("REFILL");
    main_context.register_action("REMOVE");
    main_context.register_action("RENAME");
    main_context.register_action("SIPHON");
    main_context.register_action("UNLOAD");
    main_context.register_action("ASSIGN_CREW");
    main_context.register_action("CHANGE_SHAPE");
    main_context.register_action("RELABEL");
    main_context.register_action("PREV_TAB");
    main_context.register_action("NEXT_TAB");
    main_context.register_action("OVERVIEW_DOWN");
    main_context.register_action("OVERVIEW_UP");
    main_context.register_action("FUEL_LIST_DOWN");
    main_context.register_action("FUEL_LIST_UP");
    main_context.register_action("DESC_LIST_DOWN");
    main_context.register_action("DESC_LIST_UP");
    main_context.register_action("PARTS_LIST_DOWN");
    main_context.register_action("PARTS_LIST_UP");
    main_context.register_action("CONFIRM");
    main_context.register_action("HELP_KEYBINDINGS");
    main_context.register_action("FILTER");
    main_context.register_action("ZOOM_IN");
    main_context.register_action("ZOOM_OUT");
    main_context.register_action("ANY_INPUT");

    count_durability();
    cache_tool_availability();
    // Initialize info of selected parts
    move_cursor(tripoint_rel_veh::zero());
    client_screen = std::make_unique<ec::screen_scope>(
        main_context, "vehicle_interact",
        ec::screen_options{
            .role = "screen",
            .view = [this](const ec::boundary_state&) { return client_view(); },
        });
}

veh_interact::~veh_interact() { get_avatar().view_offset = stored_view_offset; }

void veh_interact::allocate_windows() {
    // grid window
    const point grid(point_south_east);
    const int grid_w = TERMX - 2; // exterior borders take 2
    const int grid_h = TERMY - 2; // exterior borders take 2

    const int mode_h = 1;
    const int name_h = 1;

    page_size = grid_h - (mode_h + stats_h + name_h) - 2;

    const int pane_y = grid.y + mode_h + 1;

    const int pane_w = (grid_w / 3) - 1;

    const int disp_w = grid_w - (pane_w * 2) - 2;
#if defined(TILES)
    // Larger display area when using graphical tiles mode
    const bool use_tiles_layout = get_option<bool>("VEHICLE_EDIT_TILES") && is_draw_tiles_mode();
    const int disp_h = page_size * (use_tiles_layout ? 0.65 : 0.45);
#else
    const int disp_h = page_size * 0.45;
#endif
    const int parts_h = page_size - disp_h;
    const int parts_y = pane_y + disp_h;

    const int name_y = pane_y + page_size + 1;
    const int stats_y = name_y + name_h;

    const int list_x = grid.x + disp_w + 1;
    const int msg_x = list_x + pane_w + 1;

    // covers right part of w_name and w_stats in vertical/hybrid
    const int details_y = name_y;
    const int details_x = list_x;

    const int details_h = 7;
    const int details_w = grid.x + grid_w - details_x;

    // make the windows
    w_border = catacurses::newwin(TERMY, TERMX, point_zero);
    w_mode = catacurses::newwin(mode_h, grid_w, grid);
    w_msg = catacurses::newwin(page_size, pane_w, point(msg_x, pane_y));
    w_disp = catacurses::newwin(disp_h, disp_w, point(grid.x, pane_y));
    w_parts = catacurses::newwin(parts_h, disp_w, point(grid.x, parts_y));
    w_list = catacurses::newwin(page_size, pane_w, point(list_x, pane_y));
    w_stats = catacurses::newwin(stats_h, grid_w, point(grid.x, stats_y));
    w_name = catacurses::newwin(name_h, grid_w, point(grid.x, name_y));
    w_details = catacurses::newwin(details_h, details_w, point(details_x, details_y));
}

auto veh_interact::format_reqs(
    std::string& msg, const requirement_data& reqs, const std::map<skill_id, int>& skills,
    int moves) const -> bool {
    auto& you = get_avatar();
    const inventory& inv = you.crafting_inventory();
    bool ok = reqs.can_make_with_inventory(inv, is_crafting_component);

    msg += _("<color_white>Time required:</color>\n");
    // TODO: better have a from_moves function
    msg += "> " + to_string_approx(time_duration::from_turns(moves / 100)) + "\n";

    msg += _("<color_white>Skills required:</color>\n");
    for (const auto& e : skills) {
        bool hasSkill = you.get_skill_level(e.first) >= e.second;
        if (!hasSkill) { ok = false; }
        //~ %1$s represents the internal color name which shouldn't be translated, %2$s is skill
        // name, and %3$i is skill level
        msg += string_format(
            _("> %1$s%2$s %3$i</color>\n"), status_color(hasSkill), e.first.obj().name(), e.second);
    }
    if (skills.empty()) {
        //~ %1$s represents the internal color name which shouldn't be translated, %2$s is the word
        //"NONE"
        msg += string_format("> %1$s%2$s</color>", status_color(true), _("NONE")) + "\n";
    }

    auto comps =
        reqs.get_folded_components_list(getmaxx(w_msg) - 2, c_white, inv, is_crafting_component);
    for (const std::string& line : comps) { msg += line + "\n"; }
    auto tools = reqs.get_folded_tools_list(getmaxx(w_msg) - 2, c_white, inv);
    for (const std::string& line : tools) { msg += line + "\n"; }

    return ok;
}

auto veh_interact::create_or_get_ui_adaptor() -> shared_ptr_fast<ui_adaptor> {
    shared_ptr_fast<ui_adaptor> current_ui = ui.lock();
    if (!current_ui) {
        ui = current_ui = make_shared_fast<ui_adaptor>();
        current_ui->on_screen_resize([this](ui_adaptor& current_ui) {
            if (ui_hidden) {
                current_ui.position(point_zero, point_zero);
                return;
            }
            allocate_windows();
            current_ui.position_from_window(catacurses::stdscr);
        });
        current_ui->mark_resize();
        current_ui->on_redraw([this](const ui_adaptor&) {
            if (ui_hidden) { return; }
            display_grid();
            display_name();
            display_stats();
            display_veh();

            werase(w_parts);
            veh->print_part_list(
                w_parts, 0, getmaxy(w_parts) - 1, getmaxx(w_parts), cpart, highlight_part, true,
                parts_list_offset);
            wnoutrefresh(w_parts);

            werase(w_msg);
            if (!msg.has_value()) {
                veh->print_vparts_descs(
                    w_msg, getmaxy(w_msg), getmaxx(w_msg), cpart, start_at, start_limit);
            } else {
                // NOLINTNEXTLINE(cata-use-named-point-constants)
                fold_and_print(w_msg, point(1, 0), getmaxx(w_msg) - 2, c_light_red, msg.value());
            }
            wnoutrefresh(w_msg);

            if (install_info) {
                display_list(install_info->pos, install_info->tab_vparts, 2);
                display_details(sel_vpart_info);
            } else {
                display_overview();
            }
            display_mode();
        });
    }
    return current_ui;
}

void veh_interact::hide_ui(const bool hide) {
    if (hide != ui_hidden) {
        ui_hidden = hide;
        create_or_get_ui_adaptor()->mark_resize();
    }
}

void veh_interact::do_main_loop() {
    avatar& you = get_avatar();
    bool finish = false;
    const bool owned_by_player = veh->handle_potential_theft(you, true);
    faction* owner_fac;
    if (veh->has_owner()) {
        owner_fac = g->faction_manager_ptr->get(veh->get_owner());
    } else {
        owner_fac = g->faction_manager_ptr->get(faction_id("no_faction"));
    }

    shared_ptr_fast<ui_adaptor> current_ui = create_or_get_ui_adaptor();

    while (!finish) {
        calc_overview();
        ui_manager::redraw();
        const std::string action = main_context.handle_input();
        msg.reset();
        // A client moves the cursor onto the square it picks, as the direction keys move it there.
        if (const auto call = ec::invoked(main_context.get_raw_input());
            call && call->affordance_id == cursor_action && call->args.row) {
            if (const auto at = mount_of(*call->args.row)) {
                move_cursor(tripoint_mnt_veh(at->x, at->y, vehicle_cursor.z()) - vehicle_cursor);
            }
        }
        if (const std::optional<tripoint_rel_ms> vec = main_context.get_direction(action)) {
            const point_rel_veh vehicle_delta = vec->xy().rotate(1).reinterpret_as<point_rel_veh>();
            move_cursor(tripoint_rel_veh(vehicle_delta, vec->z()));
        } else if (action == "QUIT") {
            finish = true;
        } else if (action == "INSTALL") {
            if (veh->handle_potential_theft(you)) { do_install(); }
        } else if (action == "REPAIR") {
            if (veh->handle_potential_theft(you)) { do_repair(); }
        } else if (action == "MEND") {
            if (veh->handle_potential_theft(you)) { do_mend(); }
        } else if (action == "REFILL") {
            if (veh->handle_potential_theft(you)) { do_refill(); }
        } else if (action == "REMOVE") {
            if (veh->handle_potential_theft(you)) { do_remove(); }
        } else if (action == "RENAME") {
            if (owned_by_player) {
                do_rename();
            } else {
                if (owner_fac) {
                    popup(_("You cannot rename this vehicle as it is owned by: %s."),
                          _(owner_fac->name));
                }
            }
        } else if (action == "SIPHON") {
            if (veh->handle_potential_theft(you)) {
                do_siphon();
                // Siphoning may have started a player activity. If so, we should close the
                // vehicle dialog and continue with the activity.
                finish = !you.activity->is_null();
                if (!finish) {
                    // it's possible we just invalidated our crafting inventory
                    cache_tool_availability();
                }
            }
        } else if (action == "UNLOAD") {
            if (veh->handle_potential_theft(you)) { finish = do_unload(); }
        } else if (action == "CHANGE_SHAPE") {
            // purely cosmetic
            do_change_shape();
        } else if (action == "ASSIGN_CREW") {
            if (owned_by_player) {
                do_assign_crew();
            } else {
                if (owner_fac) {
                    popup(_("You cannot assign crew on this vehicle as it is owned by: %s."),
                          _(owner_fac->name));
                }
            }
        } else if (action == "RELABEL") {
            if (owned_by_player) {
                do_relabel();
            } else {
                if (owner_fac) {
                    popup(_("You cannot relabel this vehicle as it is owned by: %s."),
                          _(owner_fac->name));
                }
            }
        } else if (action == "FUEL_LIST_DOWN") {
            move_fuel_cursor(1);
        } else if (action == "FUEL_LIST_UP") {
            move_fuel_cursor(-1);
        } else if (action == "OVERVIEW_DOWN") {
            move_overview_line(1);
        } else if (action == "OVERVIEW_UP") {
            move_overview_line(-1);
        } else if (action == "DESC_LIST_DOWN") {
            move_cursor(tripoint_rel_veh::zero(), 1);
        } else if (action == "DESC_LIST_UP") {
            move_cursor(tripoint_rel_veh::zero(), -1);
        } else if (action == "PARTS_LIST_DOWN") {
            if (cpart >= 0 && parts_list_offset < static_cast<int>(parts_here.size()) - 1) {
                parts_list_offset++;
            }
        } else if (action == "PARTS_LIST_UP") {
            if (parts_list_offset > 0) { parts_list_offset--; }
#if defined(TILES)
        } else if (action == "ZOOM_IN") {
            if (tile_preview) { tile_preview->zoom_in(); }
        } else if (action == "ZOOM_OUT") {
            if (tile_preview) { tile_preview->zoom_out(); }
#endif
        }
        if (sel_cmd != ' ') { finish = true; }
    }
}

void veh_interact::cache_tool_availability() {
    auto& you = get_avatar();
    crafting_inv = you.crafting_inventory();

    cache_tool_availability_update_lifting(you.bub_pos());
    int mech_jack = 0;
    if (you.is_mounted()) { mech_jack = you.mounted_creature->mech_str_addition() + 10; }
    max_jack = std::max(
        {you.max_quality(qual_JACK), mech_jack,
         map_selector(you.bub_pos(), PICKUP_RANGE, false).max_quality(qual_JACK),
         vehicle_selector(you.bub_pos(), PICKUP_RANGE, false, *veh).max_quality(qual_JACK)});
}

void veh_interact::cache_tool_availability_update_lifting(const tripoint_bub_ms& world_cursor_pos) {
    max_lift = get_avatar().best_nearby_lifting_assist(world_cursor_pos);
}

/**
 * Checks if the player is able to perform some command, and returns a nonzero
 * error code if they are unable to perform it. The return from this function
 * should be passed into the various do_whatever functions further down.
 * @param mode The command the player is trying to perform (i.e. 'r' for repair).
 * @return CAN_DO if the player has everything they need,
 *         INVALID_TARGET if the command can't target that square,
 *         LACK_TOOLS if the player lacks tools,
 *         NOT_FREE if something else obstructs the action,
 *         LACK_SKILL if the player's skill isn't high enough,
 *         LOW_MORALE if the player's morale is too low while trying to perform
 *             an action requiring a minimum morale,
 *         UNKNOWN_TASK if the requested operation is unrecognized.
 */
auto veh_interact::cant_do(char mode) -> task_reason {
    const avatar& you = get_avatar();
    bool enough_morale = true;
    bool valid_target = false;
    bool has_tools = false;
    bool part_free = true;
    bool has_skill = true;
    bool enough_light = true;
    const vehicle_part_range vpr = veh->get_all_parts();
    if (cpart != -1 || cpart > veh->part_count()) {
        const vehicle_part* pt = &veh->part(cpart);
        if (pt) {
            const auto q = veh->mount_to_abs(pt->mount);
            const vehicle* cacheveh = &g->m.veh_at(q)->vehicle();
            if (veh != cacheveh) { return DOUBLE_STACK; }
        }
    }
    switch (mode) {
        case 'i':
            // install mode
            enough_morale = you.has_morale_to_craft();
            valid_target = !can_mount.empty() && !veh->tags.contains("convertible");
            // tool checks processed later
            enough_light = character_funcs::can_see_fine_details(you);
            has_tools = true;
            break;

        case 'r':
            // repair mode
            enough_morale = you.has_morale_to_craft();
            valid_target = !need_repair.empty() && cpart >= 0;
            // checked later
            has_tools = true;
            enough_light = character_funcs::can_see_fine_details(you);
            break;

        case 'm': {
            // mend mode
            enough_morale = you.has_morale_to_craft();
            const bool toggling = you.has_trait(trait_DEBUG_HS);
            valid_target =
                std::any_of(vpr.begin(), vpr.end(), [toggling](const vpart_reference& pt) {
                    if (toggling) {
                        return pt.part().is_available() && !pt.part().faults_potential().empty();
                    } else {
                        return pt.part().is_available() && !pt.part().faults().empty();
                    }
                });
            enough_light = character_funcs::can_see_fine_details(you);
            // checked later
            has_tools = true;
        } break;

        case 'f':
            valid_target = std::any_of(vpr.begin(), vpr.end(), [](const vpart_reference& pt) {
                return can_refill(pt.part());
            });
            has_tools = true;
            break;

        case 'o':
            // remove mode
            enough_morale = you.has_morale_to_craft();
            valid_target = cpart >= 0 && !veh->tags.contains("convertible");
            part_free = parts_here.size() > 1 || (cpart >= 0 && veh->can_unmount(cpart));
            // tool and skill checks processed later
            has_tools = true;
            has_skill = true;
            enough_light = character_funcs::can_see_fine_details(you);
            break;

        case 's':
            // siphon mode
            valid_target = false;
            for (const vpart_reference& vp : veh->get_any_parts(VPFLAG_FLUIDTANK)) {
                if (vp.part().base->contents_made_of(LIQUID)) {
                    valid_target = true;
                    break;
                }
            }
            has_tools = you.has_quality(qual_HOSE);
            break;

        case 'd':
            // unload mode
            valid_target = false;
            has_tools = true;
            for (auto& e : veh->fuels_left()) {
                if (e.first != fuel_type_battery && e.first->phase == SOLID) {
                    valid_target = true;
                    break;
                }
            }
            break;

        case 'w':
            // assign crew
            if (g->allies().empty()) { return INVALID_TARGET; }
            return std::any_of(vpr.begin(), vpr.end(),
                               [](const vpart_reference& e) { return e.part().is_seat(); })
                     ? CAN_DO
                     : INVALID_TARGET;

        case 'p': {
            // Change part shape
            has_tools = true;

            if (cpart >= 0) {
                const int displayed_part = veh->part_displayed_at(veh->part(cpart).mount);
                const vpart_info& displayed_vpart = veh->part(displayed_part).info();
                // Does the displayed part have different shapes?
                valid_target =
                    vpart_shapes[displayed_vpart.name() + displayed_vpart.item.str()].size() > 1;
            }
            break;
        }
        case 'a':
            // relabel
            valid_target = cpart >= 0;
            has_tools = true;
            break;
        default:
            return UNKNOWN_TASK;
    }

    if (std::abs(veh->velocity) > 100 || you.controlling_vehicle) { return MOVING_VEHICLE; }
    if (!valid_target) { return INVALID_TARGET; }
    if (!enough_morale) { return LOW_MORALE; }
    if (!enough_light) { return LOW_LIGHT; }
    if (!has_tools) { return LACK_TOOLS; }
    if (!part_free) { return NOT_FREE; }
    // TODO: that is always false!
    if (!has_skill) { return LACK_SKILL; }
    return CAN_DO;
}

auto veh_interact::is_drive_conflict() -> bool {
    std::string conflict_type;
    bool has_conflict = veh->has_engine_conflict(sel_vpart_info, conflict_type);

    if (has_conflict) {
        //~ %1$s is fuel_type
        msg = string_format(_("Only one %1$s powered engine can be installed."), conflict_type);
    }
    return has_conflict;
}

auto veh_interact::can_self_jack() -> bool {
    int lvl = jack_quality(*veh);

    for (const vpart_reference& vp : veh->get_avail_parts("SELF_JACK")) {
        if (vp.part().base->has_quality(qual_SELF_JACK, lvl)) { return true; }
    }
    return false;
}

auto veh_interact::update_part_requirements() -> bool {
    if (sel_vpart_info == nullptr) { return false; }

    if (is_drive_conflict()) { return false; }
    if (sel_vpart_info->has_flag("FUNNEL")) {
        if (std::none_of(parts_here.begin(), parts_here.end(), [&](const int e) {
                return veh->part(e).is_tank();
            })) {
            msg = _("Funnels need to be installed over a tank.");
            return false;
        }
    }

    if (sel_vpart_info->has_flag("TURRET")) {
        if (std::any_of(parts_here.begin(), parts_here.end(), [&](const int e) {
                return veh->part(e).is_turret();
            })) {
            msg = _("Can't install turret on another turret.");
            return false;
        }
    }

    const auto get_rq_mechanics = [](const vpart_info& vpi) {
        for (const std::pair<const skill_id, int>& it : vpi.install_skills) {
            if (it.first == skill_mechanics) { return it.second; }
        }
        return 0;
    };

    // Difficulty of installing additional engines depends on most complex
    // installed engine and # of installed engines,
    // but can never be less than 6 or more than 10.
    // Engines without E_HIGHER_SKILL flag are excluded from the check.
    bool is_engine = sel_vpart_info->has_flag("ENGINE");
    int dif_eng = 0;
    if (is_engine && sel_vpart_info->has_flag("E_HIGHER_SKILL")) {
        int engines = 0;
        int dif_max = get_rq_mechanics(*sel_vpart_info);
        for (const vpart_reference& vp : veh->get_avail_parts("ENGINE")) {
            if (vp.has_feature("E_HIGHER_SKILL")) {
                engines++;
                dif_max = std::max(dif_max, get_rq_mechanics(vp.info()));
            }
        }
        if (engines > 0) {
            int lvl = std::max(6, dif_max + 3);
            dif_eng = std::min(10, lvl + (engines - 1) * 2);
        }
    }

    int dif_steering = 0;
    if (sel_vpart_info->has_flag("STEERABLE")) {
        std::set<int> axles;
        for (auto& p : veh->steering) {
            if (!veh->part_flag(p, "TRACKED")) {
                // tracked parts don't contribute to axle complexity
                axles.insert(veh->part(p).mount.x());
            }
        }

        if (!axles.empty() && !axles.contains(vehicle_cursor.x())) {
            // Installing more than one steerable axle is hard
            // (but adding a wheel to an existing axle isn't)
            // As with engines, cap at the actual maximum skill.
            dif_steering = axles.size() + 5;
            dif_steering = std::min(10, dif_steering);
        }
    }

    const auto reqs = sel_vpart_info->install_requirements();

    Character& you = get_player_character();
    std::string nmsg;
    bool ok = format_reqs(
        nmsg, reqs, sel_vpart_info->install_skills, sel_vpart_info->install_time(*you.as_player()));

    std::string additional_requirements;
    bool lifting_or_jacking_required = false;

    if (dif_eng > 0) {
        if (you.get_skill_level(skill_mechanics) < dif_eng) { ok = false; }
        additional_requirements +=
            string_format(
                //~ %1$s represents the internal color name which shouldn't be translated,
                //~ %2$s is skill name, and %3$i is skill level
                _("> %1$s%2$s %3$i</color> to install alongside other engines."),
                status_color(you.get_skill_level(skill_mechanics) >= dif_eng),
                skill_mechanics.obj().name(), dif_eng)
            + "\n";
    }

    if (dif_steering > 0) {
        if (you.get_skill_level(skill_mechanics) < dif_steering) { ok = false; }
        //~ %1$s represents the internal color name which shouldn't be translated, %2$s is skill
        // name, and %3$i is skill level
        additional_requirements +=
            string_format(
                _("> %1$s%2$s %3$i</color> for extra steering axles."),
                status_color(you.get_skill_level(skill_mechanics) >= dif_steering),
                skill_mechanics.obj().name(), dif_steering)
            + "\n";
    }

    int lvl = 0;
    int str = 0;
    quality_id qual;
    bool use_aid = false;
    bool use_str = false;
    // TODO!: push this up?
    item& base = *item::spawn_temporary(sel_vpart_info->item);
    if (sel_vpart_info->has_flag("NEEDS_JACKING")) {
        lifting_or_jacking_required = true;
        qual = qual_JACK;
        lvl = jack_quality(*veh);
        str = veh->lift_strength();
        use_aid = (max_jack >= lvl) || can_self_jack();
        use_str = character_funcs::can_lift_with_helpers(you, str);
    } else if (get_option<bool>("DISABLE_LIFTING") || sel_vpart_info->has_flag("NO_LIFT_REQ")) {
        use_aid = true;
        use_str = true;
    } else {
        lifting_or_jacking_required = true;
        qual = qual_LIFT;
        lvl = std::ceil(
            units::quantity<double, units::mass::unit_type>(base.weight()) / TOOL_LIFT_FACTOR);
        str = base.lift_strength();
        use_aid = max_lift >= lvl;
        use_str = character_funcs::can_lift_with_helpers(you, base.lift_strength());
    }

    if (!(use_aid || use_str)) { ok = false; }

    nc_color aid_color = use_aid ? c_green : (use_str ? c_dark_gray : c_red);
    nc_color str_color = use_str ? c_green : (use_aid ? c_dark_gray : c_red);

    const auto helpers = character_funcs::get_crafting_helpers(you);
    std::string str_string;
    if (lifting_or_jacking_required) {
        if (!helpers.empty()) {
            str_string = string_format(_("strength ( assisted ) %d"), str);
        } else {
            str_string = string_format(_("strength %d"), str);
        }

        //~ %1$s is quality name, %2$d is quality level
        std::string aid_string = string_format(_("1 tool with %1$s %2$d"), qual.obj().name, lvl);
        additional_requirements +=
            string_format(_("> %1$s <color_white>OR</color> %2$s"), colorize(aid_string, aid_color),
                          colorize(str_string, str_color))
            + "\n";
    }
    if (!additional_requirements.empty()) {
        nmsg += _("<color_white>Additional requirements:</color>\n");
        nmsg += additional_requirements;
    }

    sel_vpart_info->format_description(nmsg, c_light_gray, getmaxx(w_msg) - 4);

    msg = colorize(nmsg, c_light_gray);
    return ok || you.has_trait(trait_DEBUG_HS);
}

/**
 * Moves list of fuels up or down.
 * @param delta -1 if moving up,
 *              1 if moving down
 */
void veh_interact::move_fuel_cursor(int delta) {
    int max_fuel_indicators = static_cast<int>(veh->get_printable_fuel_types().size());
    int height = 5;
    fuel_index += delta;

    if (fuel_index < 0) {
        fuel_index = 0;
    } else if (fuel_index > max_fuel_indicators - height) {
        fuel_index = std::max(max_fuel_indicators - height, 0);
    }
}

static void sort_uilist_entries_by_line_drawing(std::vector<uilist_entry>& shape_ui_entries) {
    // An ordering of the line drawing symbols that does not result in
    // connecting when placed adjacent to each other vertically.
    const static std::map<int, int> symbol_order =
        {{LINE_XOXO, 0}, {LINE_OXOX, 1}, {LINE_XOOX, 2}, {LINE_XXOO, 3},
         {LINE_XXXX, 4}, {LINE_OXXO, 5}, {LINE_OOXX, 6}};

    std::sort(shape_ui_entries.begin(), shape_ui_entries.end(),
              [](const uilist_entry& a, const uilist_entry& b) {
                  auto a_iter = symbol_order.find(a.extratxt.sym);
                  auto b_iter = symbol_order.find(b.extratxt.sym);
                  if (a_iter != symbol_order.end()) {
                      if (b_iter != symbol_order.end()) {
                          return a_iter->second < b_iter->second;
                      } else {
                          return true;
                      }
                  } else if (b_iter != symbol_order.end()) {
                      return false;
                  } else {
                      return a.extratxt.sym < b.extratxt.sym;
                  }
              });
}

void veh_interact::do_install() {
    task_reason reason = cant_do('i');

    if (const auto refused = refusal_of('i', reason)) {
        msg = *refused;
        return;
    }

    restore_on_out_of_scope<std::optional<std::string>> prev_title(title);
    title = _("Choose new part to install here:");

    restore_on_out_of_scope<std::unique_ptr<install_info_t>> prev_install_info(
        std::move(install_info));
    install_info = std::make_unique<install_info_t>();

    std::array<std::string, 8>& tab_list = install_info->tab_list = {
        {pgettext("Vehicle Parts|", "All"), pgettext("Vehicle Parts|", "Cargo"),
         pgettext("Vehicle Parts|", "Light"), pgettext("Vehicle Parts|", "Util"),
         pgettext("Vehicle Parts|", "Hull"), pgettext("Vehicle Parts|", "Internal"),
         pgettext("Vehicle Parts|", "Other"), pgettext("Vehicle Parts|", "Filter")}};

    install_info->tab_list_short = {
        {pgettext("Vehicle Parts|", "A"), pgettext("Vehicle Parts|", "C"),
         pgettext("Vehicle Parts|", "L"), pgettext("Vehicle Parts|", "U"),
         pgettext("Vehicle Parts|", "H"), pgettext("Vehicle Parts|", "I"),
         pgettext("Vehicle Parts|", "O"), pgettext("Vehicle Parts|", "F")}};

    std::array<std::function<bool(const vpart_info*)>, 8> tab_filters; // filter for each tab, last
                                                                       // one
    tab_filters[0] = [&](const vpart_info*) { return true; };          // All
    tab_filters[1] = [&](const vpart_info* p) {
        auto& part = *p;
        return part.has_flag(VPFLAG_CARGO) && // Cargo
               !part.has_flag("TURRET");
    };
    tab_filters[2] = [&](const vpart_info* p) {
        auto& part = *p;
        return part.has_flag(VPFLAG_LIGHT) || // Light
               part.has_flag(VPFLAG_CONE_LIGHT) || part.has_flag(VPFLAG_WIDE_CONE_LIGHT)
            || part.has_flag(VPFLAG_CIRCLE_LIGHT) || part.has_flag(VPFLAG_DOME_LIGHT)
            || part.has_flag(VPFLAG_AISLE_LIGHT) || part.has_flag(VPFLAG_ATOMIC_LIGHT);
    };
    tab_filters[3] = [&](const vpart_info* p) {
        auto& part = *p;
        return part.has_flag("TRACK") || // Util
               part.has_flag(VPFLAG_FRIDGE) || part.has_flag(VPFLAG_FREEZER)
            || part.has_flag("CRAFTER") || part.has_flag("HOTPLATE") || part.has_flag("WELDRIG")
            || part.has_flag("HORN") || part.has_flag("BEEPER") || part.has_flag("AUTOPILOT")
            || part.has_flag("WATCH") || part.has_flag("ALARMCLOCK")
            || part.has_flag(VPFLAG_RECHARGE) || part.has_flag("VISION")
            || part.has_flag("POWER_TRANSFER") || part.has_flag("FAUCET") || part.has_flag("STEREO")
            || part.has_flag("CHIMES") || part.has_flag("MUFFLER")
            || part.has_flag("REMOTE_CONTROLS") || part.has_flag("CURTAIN")
            || part.has_flag("SEATBELT") || part.has_flag("SECURITY") || part.has_flag("SEAT")
            || part.has_flag("BED") || part.has_flag("SPACE_HEATER") || part.has_flag("COOLER")
            || part.has_flag("DOOR_MOTOR") || part.has_flag("WATER_PURIFIER")
            || part.has_flag("WORKBENCH");
    };
    tab_filters[4] = [&](const vpart_info* p) {
        auto& part = *p;
        return (part.has_flag(VPFLAG_OBSTACLE) || // Hull
                part.has_flag("ROOF") || part.has_flag(VPFLAG_ARMOR))
            && !part.has_flag("WHEEL") && !tab_filters[3](p);
    };
    tab_filters[5] = [&](const vpart_info* p) {
        auto& part = *p;
        return part.has_flag(VPFLAG_ENGINE) || // Internals
               part.has_flag(VPFLAG_ALTERNATOR) || part.has_flag(VPFLAG_CONTROLS)
            || part.location == "fuel_source" || part.location == "on_battery_mount"
            || (part.location.empty() && part.has_flag("FUEL_TANK"));
    };

    // Other: everything that's not in the other filters
    tab_filters[tab_filters.size() - 2] = [&](const vpart_info* part) {
        for (size_t i = 1; i < tab_filters.size() - 2; i++) {
            if (tab_filters[i](part)) { return false; }
        }
        return true;
    };

    auto& filter = install_info->filter; // The user specified filter
    tab_filters[7] = [&](const vpart_info* p) { return lcmatch(p->name(), filter); };

    // full list of mountable parts, to be filtered according to tab
    std::vector<const vpart_info*>& tab_vparts = install_info->tab_vparts = can_mount;

    shared_ptr_fast<ui_adaptor> current_ui = create_or_get_ui_adaptor();

    int& pos = install_info->pos = 0;
    size_t& tab = install_info->tab = 0;
    // A client installs the part it picks once the requirements of that part are known.
    auto confirm_next = false;

    while (true) {
        sel_vpart_info = tab_vparts.empty() ? nullptr : tab_vparts[pos]; // filtered list can be
                                                                         // empty

        bool can_install = update_part_requirements();

        ui_manager::redraw();

        const auto confirming = std::exchange(confirm_next, false);
        auto action =
            confirming ? std::string{"CONFIRM"} : std::string{main_context.handle_input()};
        msg.reset();
        auto refiltered = false;
        // A client shows a tab, sets the filter as the filter prompt does, or moves the cursor to
        // a part, which it may install as CONFIRM there does.
        if (const auto call =
                confirming ? std::nullopt : ec::invoked(main_context.get_raw_input())) {
            action.clear();
            if (call->affordance_id == install_filter && call->args.text) {
                filter = *call->args.text;
                tab = 7;
                refiltered = true;
            } else if (call->affordance_id == install_tab && call->args.row) {
                const auto found = std::ranges::find(install_tab_ids, *call->args.row);
                if (found != install_tab_ids.end()) {
                    tab = static_cast<size_t>(std::distance(install_tab_ids.begin(), found));
                    refiltered = true;
                }
            } else if (call->affordance_id == install_select && call->args.row) {
                const auto found = std::ranges::find(tab_vparts, *call->args.row, vpart_row_id);
                if (found != tab_vparts.end()) {
                    pos = static_cast<int>(std::distance(tab_vparts.begin(), found));
                    confirm_next = call->activates;
                }
            }
        }
        if (action == "FILTER") {
            string_input_popup()
                .title(_("Search for part"))
                .width(50)
                .description(_("Filter"))
                .max_length(100)
                .edit(filter);
            tab = 7; // Move to the user filter tab.
        }
        if (action == "REPAIR") {
            filter.clear();
            tab = 0;
        }
        if (action == "INSTALL" || action == "CONFIRM") {
            if (can_install) {
                switch (reason) {
                    case DOUBLE_STACK:
                        msg = _(
                            "It's too hard to reach the vehicle with the other vehicle in the way");
                        return;
                    case LOW_MORALE:
                        msg = _("Your morale is too low to construct…");
                        return;
                    case LOW_LIGHT:
                        msg = _("It's too dark to see what you are doing…");
                        return;
                    case MOVING_VEHICLE:
                        msg = _("You can't install parts while driving.");
                        return;
                    default:
                        break;
                }
                if (veh->is_foldable() && !sel_vpart_info->has_flag("FOLDABLE")
                    && !query_yn(
                        _("Installing this part will make the vehicle unfoldable.  Continue?"))) {
                    return;
                }
                const auto& shapes =
                    vpart_shapes[sel_vpart_info->name() + sel_vpart_info->item.str()];
                int selected_shape = -1;
                if (shapes.size() > 1) { // more than one shape available, display selection
                    std::vector<uilist_entry> shape_ui_entries;
                    for (size_t i = 0; i < shapes.size(); i++) {
                        uilist_entry entry(i, true, 0, shapes[i]->name());
                        entry.extratxt.left = 1;
                        entry.extratxt.sym = special_symbol(shapes[i]->sym);
                        entry.extratxt.color = shapes[i]->color;
                        shape_ui_entries.push_back(entry);
                    }
                    sort_uilist_entries_by_line_drawing(shape_ui_entries);
                    uilist smenu;
                    smenu.settext(_("Choose shape:"));
                    smenu.entries = shape_ui_entries;
                    smenu.w_width_setup = [this]() { return getmaxx(w_list); };
                    smenu.w_x_setup = [this](const int) { return getbegx(w_list); };
                    smenu.w_y_setup = [this](const int) { return getbegy(w_list); };
                    smenu.query();
                    selected_shape = smenu.ret;
                } else { // only one shape available, default to first one
                    selected_shape = 0;
                }
                if (selected_shape >= 0 && static_cast<size_t>(selected_shape) < shapes.size()) {
                    sel_vpart_info = shapes[selected_shape];
                    sel_cmd = 'i';
                    return;
                }
            }
        } else if (action == "QUIT") {
            sel_vpart_info = nullptr;
            break;
        } else if (action == "PREV_TAB" || action == "NEXT_TAB" || action == "FILTER"
                   || action == "REPAIR" || refiltered) {
            tab_vparts.clear();
            pos = 0;

            if (action == "PREV_TAB") {
                tab = (tab < 1) ? tab_list.size() - 1 : tab - 1;
            } else if (action == "NEXT_TAB") {
                tab = (tab < tab_list.size() - 1) ? tab + 1 : 0;
            }

            copy_if(can_mount.begin(), can_mount.end(), back_inserter(tab_vparts),
                    tab_filters[tab]);
        } else {
            move_in_list(pos, action, tab_vparts.size(), 2);
        }
    }
}

auto veh_interact::move_in_list(
    int& pos, const std::string& action, const int size, const int header) const -> bool {
    int lines_per_page = page_size - header;
    if (action == "PREV_TAB" || action == "LEFT") {
        pos -= lines_per_page;
    } else if (action == "NEXT_TAB" || action == "RIGHT") {
        pos += lines_per_page;
    } else if (action == "UP") {
        pos--;
    } else if (action == "DOWN") {
        pos++;
    } else {
        // Anything else -> no movement
        return false;
    }
    if (pos < 0) {
        pos = size - 1;
    } else if (pos >= size) {
        pos = 0;
    }
    return true;
}

void veh_interact::do_repair() {
    task_reason reason = cant_do('r');

    if (reason == INVALID_TARGET) {
        vehicle_part* most_repairable = get_most_repariable_part();
        if (most_repairable && most_repairable->damage_percent()) {
            move_cursor((most_repairable->mount - vehicle_cursor));
            return;
        }
    }

    auto can_repair = [this, &reason]() {
        const auto refused = refusal_of('r', reason);
        if (refused) { msg = *refused; }
        return !refused;
    };

    if (!can_repair()) { return; }

    restore_on_out_of_scope<std::optional<std::string>> prev_title(title);
    title = _("Choose a part here to repair:");

    shared_ptr_fast<ui_adaptor> current_ui = create_or_get_ui_adaptor();

    int pos = 0;

    restore_on_out_of_scope<int> prev_hilight_part(highlight_part);
    const auto prev_picking_cmd = restore_on_out_of_scope<char>(picking_cmd);
    picking_cmd = 'r';
    // A client repairs the part it picks once the requirements of that part are known.
    auto confirm_next = false;

    player& you = *get_player_character().as_player();
    while (true) {
        vehicle_part& pt = veh->part(parts_here[need_repair[pos]]);
        const vpart_info& vp = pt.info();

        std::string nmsg;

        bool ok;
        if (pt.is_broken()) {
            ok = format_reqs(
                nmsg, vp.install_requirements(), vp.install_skills, vp.install_time(you));
        } else {
            if (!vp.repair_requirements().is_empty() && pt.base->max_damage() > 0) {
                ok = format_reqs(
                    nmsg, vp.repair_requirements() * pt.base->damage_level(4), vp.repair_skills,
                    utils::scaled_by({
                        .total = vp.repair_time(you),
                        .cur = pt.base->damage(),
                        .max = pt.base->max_damage(),
                    }));
            } else {
                nmsg += colorize(_("This part cannot be repaired"), c_light_red);
                ok = false;
            }
        }

        const nc_color desc_color = pt.is_broken() ? c_dark_gray : c_light_gray;
        vp.format_description(nmsg, desc_color, getmaxx(w_msg) - 4);

        msg = colorize(nmsg, c_light_gray);

        highlight_part = need_repair[pos];

        ui_manager::redraw();

        const auto confirming = std::exchange(confirm_next, false);
        auto action =
            confirming ? std::string{"CONFIRM"} : std::string{main_context.handle_input()};
        msg.reset();
        // A client moves the cursor to a damaged part, which it may repair as CONFIRM there does.
        if (const auto call = confirming ? std::nullopt : ec::invoked(main_context.get_raw_input());
            call && call->affordance_id == parts_select && call->args.row) {
            action.clear();
            const auto found = std::ranges::find(need_repair, *call->args.row, [&](const int i) {
                return part_row_id(parts_here[i]);
            });
            if (found != need_repair.end()) {
                pos = static_cast<int>(std::distance(need_repair.begin(), found));
                confirm_next = call->activates;
            }
        }
        if ((action == "REPAIR" || action == "CONFIRM") && ok) {
            reason = cant_do('r');
            if (!can_repair()) { return; }
            sel_vehicle_part = &pt;
            sel_vpart_info = &vp;
            const std::vector<npc*> helpers = character_funcs::get_crafting_helpers(you, 3);
            for (const npc* np : helpers) {
                add_msg(m_info, _("%s helps with this task…"), np->name);
            }
            sel_cmd = 'r';
            break;

        } else if (action == "QUIT") {
            break;

        } else {
            move_in_list(pos, action, need_repair.size());
        }
    }
}

void veh_interact::do_mend() {
    if (const auto refused = refusal_of('m', cant_do('m'))) {
        msg = *refused;
        return;
    }

    restore_on_out_of_scope<std::optional<std::string>> prev_title(title);
    title = _("Choose a part here to mend:");

    avatar& you = get_avatar();
    const bool toggling = you.has_trait(trait_DEBUG_HS);
    auto sel = [toggling](const vehicle_part& pt) {
        if (toggling) {
            return !pt.faults_potential().empty();
        } else {
            return !pt.faults().empty();
        }
    };

    auto act = [&](const vehicle_part& pt) {
        avatar_funcs::mend_item(you, veh->part_base(veh->index_of_part(&pt)));
        sel_cmd = 'q';
    };

    overview(sel, act);
}

void veh_interact::do_refill() {
    if (const auto refused = refusal_of('f', cant_do('f'))) {
        msg = *refused;
        return;
    }

    restore_on_out_of_scope<std::optional<std::string>> prev_title(title);
    title = _("Select part to refill:");

    auto act = [&](const vehicle_part& pt) {
        auto validate = [&](const item& obj) {
            if (pt.is_tank()) {
                if (obj.is_container() && !obj.contents.empty()) {
                    return pt.can_reload(&obj.contents.front());
                }
            } else if (pt.is_fuel_store()) {
                bool can_reload = pt.can_reload(&obj);
                if (obj.typeId() == fuel_type_battery && can_reload) {
                    msg = _("You cannot recharge a vehicle battery with handheld batteries");
                    return false;
                } else {
                    if (obj.is_container() && !obj.contents.empty()) {
                        return pt.can_reload(&obj.contents.front());
                    }
                }
                return can_reload;
            }
            return false;
        };

        target = g->inv_map_splice(validate, string_format(_("Refill %s"), pt.name()), 1);
        if (target) {
            sel_vehicle_part = &pt;
            sel_vpart_info = &pt.info();
            sel_cmd = 'f';
        }
    };

    overview(can_refill, act);
}

void veh_interact::calc_overview() {
    const auto next_hotkey = [&](const vehicle_part& pt, char& hotkey) {
        if (overview_action && overview_enable && overview_enable(pt)) {
            const char ret = hotkey;
            // Calculate next hotkey
            ++hotkey;
            bool finish = false;
            while (!finish) {
                switch (hotkey) {
                    default:
                        finish = true;
                        break;
                    case '{':
                        hotkey = 'A';
                        break;
                    case 'c':
                    case 'g':
                    case 'j':
                    case 'k':
                    case 'l':
                    case 'p':
                    case 'q':
                    case 't':
                    case 'v':
                    case 'x':
                    case 'z':
                        ++hotkey;
                        break;
                }
            }
            return ret;
        } else {
            return '\0';
        }
    };

    overview_opts.clear();
    overview_headers.clear();

    int epower_w = veh->net_battery_charge_rate_w();
    overview_headers["ENGINE"] = [this](const catacurses::window& w, int y) {
        trim_and_print(
            w, point(1, y), getmaxx(w) - 2, c_light_gray,
            string_format(
                _("Engines: %sSafe %4d kW</color> %sMax %4d kW</color>"), health_color(true),
                veh->total_power_w(true, true) / 1000, health_color(false),
                veh->total_power_w() / 1000));
        right_print(w, y, 1, c_light_gray, _("Fuel     Use"));
    };
    overview_headers["TANK"] = [](const catacurses::window& w, int y) {
        trim_and_print(w, point(1, y), getmaxx(w) - 2, c_light_gray, _("Tanks"));
        right_print(w, y, 1, c_light_gray, _("Contents     Qty"));
    };
    overview_headers["BATTERY"] = [epower_w](const catacurses::window& w, int y) {
        std::string batt;
        if (std::abs(epower_w) < 10000) {
            batt = string_format(
                _("Batteries: %s%+4d W</color>"), health_color(epower_w >= 0), epower_w);
        } else {
            batt = string_format(
                _("Batteries: %s%+4.1f kW</color>"), health_color(epower_w >= 0),
                epower_w / 1000.0);
        }
        trim_and_print(w, point(1, y), getmaxx(w) - 2, c_light_gray, batt);
        right_print(w, y, 1, c_light_gray, _("Capacity  Status"));
    };
    overview_headers["POWER_GENERATOR"] = [this](const catacurses::window& w, int y) {
        auto generator_epower_w = 0;
        for (const auto& vpr : veh->get_all_parts()) {
            if (vpr.part().is_available() && vpr.part().is_perpetual_power_source()
                && !vpr.part().is_reactor()) {
                generator_epower_w += static_cast<int>(
                    vpr.part().info().epower * vpr.part().health_percent());
            }
        }
        std::string generator;
        if (generator_epower_w == 0) {
            generator = _("Power generators");
        } else if (generator_epower_w < 10000) {
            generator = string_format(
                _("Power generators: %s%+4d W</color>"), health_color(generator_epower_w),
                generator_epower_w);
        } else {
            generator = string_format(
                _("Power generators: %s%+4.1f kW</color>"), health_color(generator_epower_w),
                generator_epower_w / 1000.0);
        }
        trim_and_print(w, point(1, y), getmaxx(w) - 2, c_light_gray, generator);
        right_print(w, y, 1, c_light_gray, _("Output  Status"));
    };
    overview_headers["REACTOR"] = [this, epower_w](const catacurses::window& w, int y) {
        auto reactor_epower_w = 0;
        for (const auto& vpr : veh->get_all_parts()) {
            if (vpr.part().is_available() && vpr.part().is_reactor()
                && veh->is_part_on(vpr.part_index())) {
                reactor_epower_w += static_cast<int>(
                    vpr.part().info().epower * vpr.part().health_percent());
            }
        }
        if (reactor_epower_w > 0 && epower_w < 0) { reactor_epower_w += epower_w; }
        std::string reactor;
        if (reactor_epower_w == 0) {
            reactor = _("Reactors");
        } else if (reactor_epower_w < 10000) {
            reactor = string_format(
                _("Reactors: Up to %s%+4d W</color>"), health_color(reactor_epower_w),
                reactor_epower_w);
        } else {
            reactor = string_format(
                _("Reactors: Up to %s%+4.1f kW</color>"), health_color(reactor_epower_w),
                reactor_epower_w / 1000.0);
        }
        trim_and_print(w, point(1, y), getmaxx(w) - 2, c_light_gray, reactor);
        right_print(w, y, 1, c_light_gray, _("Contents     Qty"));
    };
    overview_headers["TURRET"] = [](const catacurses::window& w, int y) {
        trim_and_print(w, point(1, y), getmaxx(w) - 2, c_light_gray, _("Turrets"));
        right_print(w, y, 1, c_light_gray, _("Ammo     Qty"));
    };
    overview_headers["SEAT"] = [](const catacurses::window& w, int y) {
        trim_and_print(w, point(1, y), getmaxx(w) - 2, c_light_gray, _("Seats"));
        right_print(w, y, 1, c_light_gray, _("Who"));
    };

    char hotkey = 'a';

    for (const vpart_reference& vpr : veh->get_all_parts()) {
        if (vpr.part().is_engine() && vpr.part().is_available()) {
            // if tank contains something then display the contents in milliliters
            auto details = [](const vehicle_part& pt, const catacurses::window& w, int y) {
                right_print(
                    w, y, 1, pt.ammo_current()->color,
                    string_format(
                        "%s     <color_light_gray>%s</color>",
                        !pt.fuel_current().is_null() ? item::nname(pt.fuel_current()) : "",
                        //~ translation should not exceed 3 console cells
                        right_justify(pt.enabled ? pgettext("vehicle part enabled value", "Yes")
                                                 : pgettext("vehicle part enabled value", "No"),
                                      3)));
            };

            // display engine faults (if any)
            auto msg_cb = [&](const vehicle_part& pt) {
                msg = std::string();
                for (const auto& e : pt.faults()) {
                    msg = msg.value()
                        + string_format("%s\n  %s\n\n", colorize(e->name(), c_red),
                                        colorize(e->description(), c_light_gray));
                }
            };
            overview_opts.emplace_back(
                "ENGINE", &vpr.part(), next_hotkey(vpr.part(), hotkey), details, msg_cb);
        }
    }

    for (const vpart_reference& vpr : veh->get_all_parts()) {
        if (vpr.part().is_tank() && vpr.part().is_available()) {
            auto details = [](const vehicle_part& pt, const catacurses::window& w, int y) {
                if (!pt.ammo_current().is_null()) {
                    std::string specials;
                    const item& it = pt.base->contents.front();
                    // a space isn't actually needed in front of the tags here,
                    // but item::display_name tags use a space so this prevents
                    // needing *second* translation for the same thing with a
                    // space in front of it
                    if (it.rotten()) { specials += _(" (rotten)"); }
                    units::volume vol = pt.base->contents.front().volume();
                    const itype* pt_ammo_cur = &*pt.ammo_current();
                    int offset = 1;
                    std::string fmtstring = "%s %s  %5.1fL";
                    if (pt.is_leaking()) {
                        fmtstring = "%s %s " + leak_marker + "%5.1fL" + leak_marker;
                        offset = 0;
                    }
                    right_print(
                        w, y, offset, pt_ammo_cur->color,
                        string_format(fmtstring, specials, pt_ammo_cur->nname(1),
                                      round_up(to_liter(vol), 1)));
                } else {
                    if (pt.is_leaking()) {
                        std::string outputstr = leak_marker + "      " + leak_marker;
                        right_print(w, y, 0, c_light_gray, outputstr);
                    }
                }
            };
            overview_opts
                .emplace_back("TANK", &vpr.part(), next_hotkey(vpr.part(), hotkey), details);
        } else if (
            vpr.part().is_fuel_store() && !(vpr.part().is_battery() || vpr.part().is_reactor())
            && !vpr.part().is_broken()) {
            auto details = [](const vehicle_part& pt, const catacurses::window& w, int y) {
                if (!pt.ammo_current().is_null()) {
                    const itype* pt_ammo_cur = &*pt.ammo_current();
                    auto stack = units::legacy_volume_factor / pt_ammo_cur->stack_size;
                    int offset = 1;
                    std::string fmtstring = "%s  %5.1fL";
                    if (pt.is_leaking()) {
                        fmtstring = "%s  " + leak_marker + "%5.1fL" + leak_marker;
                        offset = 0;
                    }
                    right_print(
                        w, y, offset, pt_ammo_cur->color,
                        string_format(fmtstring, item::nname(pt.ammo_current()),
                                      round_up(to_liter(pt.ammo_remaining() * stack), 1)));
                }
            };
            overview_opts
                .emplace_back("TANK", &vpr.part(), next_hotkey(vpr.part(), hotkey), details);
        }
    }

    for (const vpart_reference& vpr : veh->get_all_parts()) {
        if (vpr.part().is_battery() && vpr.part().is_available()) {
            // always display total battery capacity and percentage charge
            auto details = [](const vehicle_part& pt, const catacurses::window& w, int y) {
                int pct = (static_cast<double>(pt.ammo_remaining()) / pt.ammo_capacity()) * 100;
                int offset = 1;
                std::string fmtstring = "%i    %3i%%";
                if (pt.is_leaking()) {
                    fmtstring = "%i   " + leak_marker + "%3i%%" + leak_marker;
                    offset = 0;
                }
                right_print(w, y, offset, pt.ammo_current()->color,
                            string_format(fmtstring, pt.ammo_capacity(), pct));
            };
            overview_opts
                .emplace_back("BATTERY", &vpr.part(), next_hotkey(vpr.part(), hotkey), details);
        }
    }

    auto details_power_generator = [](const vehicle_part& pt, const catacurses::window& w, int y) {
        right_print(
            w, y, 1, c_light_gray,
            string_format(
                _("%+d W     %s"), static_cast<int>(pt.info().epower * pt.health_percent()),
                pgettext("vehicle part enabled value", "Yes")));
    };

    for (const vpart_reference& vpr : veh->get_all_parts()) {
        if (vpr.part().is_perpetual_power_source() && !vpr.part().is_reactor()
            && vpr.part().is_available()) {
            overview_opts.emplace_back(
                "POWER_GENERATOR", &vpr.part(), next_hotkey(vpr.part(), hotkey),
                details_power_generator);
        }
    }

    auto details_ammo = [](const vehicle_part& pt, const catacurses::window& w, int y) {
        if (pt.ammo_remaining()) {
            int offset = 1;
            std::string fmtstring = "%s   %5i";
            if (pt.is_leaking()) {
                fmtstring = "%s  " + leak_marker + "%5i" + leak_marker;
                offset = 0;
            }
            right_print(
                w, y, offset, pt.ammo_current()->color,
                string_format(fmtstring, item::nname(pt.ammo_current()), pt.ammo_remaining()));
        }
    };

    for (const vpart_reference& vpr : veh->get_all_parts()) {
        if (vpr.part().is_reactor() && vpr.part().is_available()) {
            overview_opts.emplace_back(
                "REACTOR", &vpr.part(), next_hotkey(vpr.part(), hotkey), details_ammo);
        }
    }

    for (const vpart_reference& vpr : veh->get_all_parts()) {
        if (vpr.part().is_turret() && vpr.part().is_available()) {
            overview_opts
                .emplace_back("TURRET", &vpr.part(), next_hotkey(vpr.part(), hotkey), details_ammo);
        }
    }

    for (const vpart_reference& vpr : veh->get_all_parts()) {
        auto details = [](const vehicle_part& pt, const catacurses::window& w, int y) {
            const npc* who = pt.crew();
            if (who) {
                right_print(w, y, 1, pt.passenger_id == who->getID() ? c_green : c_light_gray,
                            who->name);
            }
        };
        if (vpr.part().is_seat() && vpr.part().is_available()) {
            overview_opts
                .emplace_back("SEAT", &vpr.part(), next_hotkey(vpr.part(), hotkey), details);
        }
    }
}

void veh_interact::display_overview() {
    werase(w_list);
    std::string last;
    int y = 0;
    if (overview_offset) {
        trim_and_print(w_list, point(1, y), getmaxx(w_list) - 1, c_yellow, _("'{' to scroll up"));
        y++;
    }
    for (int idx = overview_offset; idx != static_cast<int>(overview_opts.size()); ++idx) {
        const auto& pt = *overview_opts[idx].part;

        // if this is a new section print a header row
        if (last != overview_opts[idx].key) {
            y += last.empty() ? 0 : 1;
            overview_headers[overview_opts[idx].key](w_list, y);
            y += 2;
            last = overview_opts[idx].key;
        }

        bool highlighted = false;
        // No action means no selecting, just highlight relevant ones
        if (overview_pos < 0 && overview_enable && !overview_action) {
            highlighted = overview_enable(pt);
        } else if (overview_pos == idx) {
            highlighted = true;
        }

        // print part name
        nc_color col = overview_opts[idx].hotkey ? c_white : c_dark_gray;
        trim_and_print(
            w_list, point(1, y), getmaxx(w_list) - 1, highlighted ? hilite(col) : col,
            "<color_dark_gray>%c </color>%s",
            overview_opts[idx].hotkey ? overview_opts[idx].hotkey : ' ', pt.name());

        // print extra columns (if any)
        overview_opts[idx].details(pt, w_list, y);
        y++;
        if (y < (getmaxy(w_list) - 1)) {
            overview_limit = overview_offset;
        } else {
            overview_limit = idx;
            trim_and_print(
                w_list, point(1, y), getmaxx(w_list) - 1, c_yellow, _("'}' to scroll down"));
            break;
        }
    }

    wnoutrefresh(w_list);
}

void veh_interact::overview(const overview_enable_t& enable, const overview_action_t& action) {
    restore_on_out_of_scope<overview_enable_t> prev_overview_enable(overview_enable);
    restore_on_out_of_scope<overview_action_t> prev_overview_action(overview_action);
    overview_enable = enable;
    overview_action = action;

    restore_on_out_of_scope<int> prev_overview_pos(overview_pos);

    shared_ptr_fast<ui_adaptor> current_ui = create_or_get_ui_adaptor();

    while (true) {
        calc_overview();

        if (overview_pos < 0 || static_cast<size_t>(overview_pos) >= overview_opts.size()) {
            overview_pos = -1;
            do {
                if (++overview_pos >= static_cast<int>(overview_opts.size())) {
                    overview_pos = -1;
                    break; // nothing could be selected
                }
            } while (!overview_opts[overview_pos].hotkey);
        }

        const bool has_any_hotkey =
            std::any_of(overview_opts.begin(), overview_opts.end(), [](const part_option& e) {
                return e.hotkey;
            });
        if (!has_any_hotkey) {
            return; // nothing is selectable
        }

        if (overview_pos >= 0 && static_cast<size_t>(overview_pos) < overview_opts.size()) {
            move_cursor((overview_opts[overview_pos].part->mount - vehicle_cursor));
        }

        if (overview_pos >= 0 && static_cast<size_t>(overview_pos) < overview_opts.size()
            && overview_opts[overview_pos].message) {
            overview_opts[overview_pos].message(*overview_opts[overview_pos].part);
        } else {
            msg.reset();
        }

        ui_manager::redraw();

        const std::string input = main_context.handle_input();
        msg.reset();
        // A client moves the cursor to a part it may pick, and may pick it as its hotkey does.
        if (const auto call = ec::invoked(main_context.get_raw_input())) {
            const auto picks =
                call->affordance_id == overview_select && call->args.row
                && static_cast<bool>(overview_action);
            const auto found =
                !picks ? overview_opts.end()
                       : std::ranges::find_if(overview_opts, [&](const auto& e) {
                             return e.hotkey
                                 && overview_row_id(e.key, veh->index_of_part(e.part))
                                        == *call->args.row;
                         });
            if (found != overview_opts.end()) {
                if (call->activates) {
                    overview_action(*found->part);
                    break;
                }
                overview_pos = static_cast<int>(std::distance(overview_opts.begin(), found));
            }
            continue;
        }
        if (input == "CONFIRM" && overview_opts[overview_pos].hotkey && overview_action) {
            overview_action(*overview_opts[overview_pos].part);
            break;

        } else if (input == "QUIT") {
            break;

        } else if (input == "UP") {
            do {
                move_overview_line(-1);
                if (--overview_pos < 0) { overview_pos = overview_opts.size() - 1; }
            } while (!overview_opts[overview_pos].hotkey);
        } else if (input == "DOWN") {
            do {
                move_overview_line(1);
                if (++overview_pos >= static_cast<int>(overview_opts.size())) { overview_pos = 0; }
            } while (!overview_opts[overview_pos].hotkey);
        } else {
            // did we try and activate a hotkey option?
            char hotkey = main_context.get_raw_input().get_first_input();
            if (hotkey && overview_action) {
                auto iter = std::find_if(
                    overview_opts.begin(), overview_opts.end(),
                    [&hotkey](const part_option& e) { return e.hotkey == hotkey; });
                if (iter != overview_opts.end()) {
                    overview_action(*iter->part);
                    break;
                }
            }
        }
    }
}

void veh_interact::move_overview_line(int amount) {
    overview_offset += amount;
    overview_offset = std::max(0, overview_offset);
    overview_offset = std::min(overview_limit, overview_offset);
}

auto veh_interact::get_most_damaged_part() const -> vehicle_part* {
    auto part_damage_comparison = [](const vpart_reference& a, const vpart_reference& b) {
        return !b.part().removed && b.part().base->damage() > a.part().base->damage();
    };
    const vehicle_part_range vpr = veh->get_all_parts();
    auto high_damage_iterator = std::max_element(vpr.begin(), vpr.end(), part_damage_comparison);
    if (high_damage_iterator == vpr.end() || high_damage_iterator->part().removed) {
        return nullptr;
    }

    return &(*high_damage_iterator).part();
}

auto veh_interact::get_most_repariable_part() const -> vehicle_part* {
    auto& part = veh_utils::most_repairable_part(*veh, get_avatar());
    return part ? &part : nullptr;
}

auto veh_interact::can_remove_part(int idx, const Character& who) -> bool {
    sel_vehicle_part = &veh->part(idx);
    sel_vpart_info = &sel_vehicle_part->info();
    std::string nmsg;

    if (sel_vehicle_part->is_broken()) {
        nmsg += string_format(
            _("<color_white>Removing the broken %1$s may yield some fragments.</color>\n"),
            sel_vehicle_part->name());
    } else {
        // TODO!: push up
        detached_ptr<item> result_of_removal = sel_vehicle_part->properties_to_item();
        nmsg += string_format(
            _("<color_white>Removing the %1$s will yield:</color>\n> %2$s\n"),
            sel_vehicle_part->name(), result_of_removal->display_name());
    }

    const auto reqs = sel_vpart_info->removal_requirements();
    bool ok =
        format_reqs(nmsg, reqs, sel_vpart_info->removal_skills, sel_vpart_info->removal_time(who));
    std::string additional_requirements;
    bool lifting_or_jacking_required = false;

    int lvl = 0;
    int str = 0;
    quality_id qual;
    bool use_aid = false;
    bool use_str = false;
    if (sel_vpart_info->has_flag("NEEDS_JACKING")) {
        lifting_or_jacking_required = true;
        qual = qual_JACK;
        lvl = jack_quality(*veh);
        str = veh->lift_strength();
        use_aid = (max_jack >= lvl) || can_self_jack();
        use_str = character_funcs::can_lift_with_helpers(who, str);
    } else if (get_option<bool>("DISABLE_LIFTING") || sel_vpart_info->has_flag("NO_LIFT_REQ")) {
        use_aid = true;
        use_str = true;
    } else {
        lifting_or_jacking_required = true;
        qual = qual_LIFT;

        // TODO!: push up
        item& base = *item::spawn_temporary(sel_vpart_info->item);
        lvl = std::ceil(
            units::quantity<double, units::mass::unit_type>(base.weight()) / TOOL_LIFT_FACTOR);
        str = base.lift_strength();
        use_aid = max_lift >= lvl;
        use_str = character_funcs::can_lift_with_helpers(who, base.lift_strength());
    }

    if (!(use_aid || use_str)) { ok = false; }
    if (lifting_or_jacking_required) {
        nc_color aid_color = use_aid ? c_green : (use_str ? c_dark_gray : c_red);
        nc_color str_color = use_str ? c_green : (use_aid ? c_dark_gray : c_red);
        const auto helpers = character_funcs::get_crafting_helpers(who);
        //~ %1$s is quality name, %2$d is quality level
        std::string aid_string = string_format(_("1 tool with %1$s %2$d"), qual.obj().name, lvl);

        std::string str_string;
        if (!helpers.empty()) {
            str_string = string_format(_("strength ( assisted ) %d"), str);
        } else {
            str_string = string_format(_("strength %d"), str);
        }

        additional_requirements +=
            string_format(_("> %1$s <color_white>OR</color> %2$s"), colorize(aid_string, aid_color),
                          colorize(str_string, str_color))
            + "\n";
    }
    std::string reason;


    bool inside_vehicle = false;
    if (who.in_vehicle) {
        if (const optional_vpart_position vp = g->m.veh_at(who.bub_pos())) {
            if (vp->is_inside()) { inside_vehicle = true; }
        }
    }

    if (!inside_vehicle && sel_vpart_info->has_flag("NOREMOVE_OUTSIDE")) {
        additional_requirements +=
            string_format(_("> %1$s%2$s</color>"), status_color(false),
                          "You must be inside the vehicle to remove this.")
            + "\n";
        ok = false;
    }
    if (inside_vehicle && sel_vpart_info->has_flag("NOREMOVE_INSIDE")) {
        additional_requirements +=
            string_format(_("> %1$s%2$s</color>"), status_color(false),
                          "You must be outside the vehicle to remove this.")
            + "\n";
        ok = false;
    }
    if (!veh->can_unmount(idx, reason)) {
        //~ %1$s represents the internal color name which shouldn't be translated, %2$s is
        // pre-translated reason
        additional_requirements +=
            string_format(_("> %1$s%2$s</color>"), status_color(false), reason) + "\n";
        ok = false;
    }
    if (!additional_requirements.empty()) {
        nmsg += _("<color_white>Additional requirements:</color>\n");
        nmsg += additional_requirements;
    }
    const nc_color desc_color = sel_vehicle_part->is_broken() ? c_dark_gray : c_light_gray;
    sel_vehicle_part->info().format_description(nmsg, desc_color, getmaxx(w_msg) - 4);

    msg = colorize(nmsg, c_light_gray);
    return ok || get_avatar().has_trait(trait_DEBUG_HS);
}

void veh_interact::do_remove() {
    task_reason reason = cant_do('o');

    if (const auto refused = refusal_of('o', reason)) {
        msg = *refused;
        return;
    }

    restore_on_out_of_scope<std::optional<std::string>> prev_title(title);
    title = _("Choose a part here to remove:");

    player& you = *get_player_character().as_player();
    int pos = 0;
    for (size_t i = 0; i < parts_here.size(); i++) {
        if (can_remove_part(parts_here[i], you)) {
            pos = i;
            break;
        }
    }
    msg.reset();

    shared_ptr_fast<ui_adaptor> current_ui = create_or_get_ui_adaptor();

    restore_on_out_of_scope<overview_enable_t> prev_overview_enable(overview_enable);

    restore_on_out_of_scope<int> prev_hilight_part(highlight_part);
    const auto prev_picking_cmd = restore_on_out_of_scope<char>(picking_cmd);
    picking_cmd = 'o';
    // A client removes the part it picks once the requirements of that part are known.
    auto confirm_next = false;

    while (true) {
        int part = parts_here[pos];

        bool can_remove = can_remove_part(part, you);

        overview_enable = [this, part](const vehicle_part& pt) { return &pt == &veh->part(part); };

        highlight_part = pos;

        calc_overview();
        ui_manager::redraw();

        // read input
        const auto confirming = std::exchange(confirm_next, false);
        auto action =
            confirming ? std::string{"CONFIRM"} : std::string{main_context.handle_input()};
        msg.reset();
        // A client moves the cursor to a part, which it may remove as CONFIRM there does.
        if (const auto call = confirming ? std::nullopt : ec::invoked(main_context.get_raw_input());
            call && call->affordance_id == parts_select && call->args.row) {
            action.clear();
            const auto found = std::ranges::find(parts_here, *call->args.row, part_row_id);
            if (found != parts_here.end()) {
                pos = static_cast<int>(std::distance(parts_here.begin(), found));
                confirm_next = call->activates;
            }
        }
        if (can_remove && (action == "REMOVE" || action == "CONFIRM")) {
            switch (reason) {
                case DOUBLE_STACK:
                    msg = _("It's too hard to reach the vehicle with the other vehicle in the way");
                    return;
                case LOW_MORALE:
                    msg = _("Your morale is too low to construct…");
                    return;
                case LOW_LIGHT:
                    msg = _("It's too dark to see what you are doing…");
                    return;
                case NOT_FREE:
                    msg = _("You cannot remove that part while something is attached to it.");
                    return;
                case MOVING_VEHICLE:
                    msg = _("Better not remove something while driving.");
                    return;
                default:
                    break;
            }
            const std::vector<npc*> helpers = character_funcs::get_crafting_helpers(you, 3);
            for (const npc* np : helpers) {
                add_msg(m_info, _("%s helps with this task…"), np->name);
            }
            sel_cmd = 'o';
            break;
        } else if (action == "QUIT") {
            break;
        } else {
            move_in_list(pos, action, parts_here.size());
        }
    }
}

void veh_interact::do_siphon() {
    if (const auto refused = refusal_of('s', cant_do('s'))) {
        msg = *refused;
        return;
    }

    restore_on_out_of_scope<std::optional<std::string>> prev_title(title);
    title = _("Select part to siphon:");

    auto sel = [&](const vehicle_part& pt) {
        return (pt.is_tank() && pt.base->contents_made_of(LIQUID));
    };

    auto act = [&](const vehicle_part& pt) {
        on_out_of_scope restore_ui([&]() { hide_ui(false); });
        hide_ui(true);
        const item& base = pt.get_base();
        const int idx = veh->find_part(base); // TODO!: Wtf is this way of finding the part number?
        liquid_handler::handle_liquid(veh, idx, 1);
    };

    overview(sel, act);
}

auto veh_interact::do_unload() -> bool {
    if (const auto refused = refusal_of('d', cant_do('d'))) {
        msg = *refused;
        return false;
    }

    act_vehicle_unload_fuel(veh);
    return true;
}

void veh_interact::do_change_shape() {
    if (const auto refused = refusal_of('p', cant_do('p'))) {
        msg = *refused;
        return;
    }

    vehicle_part& part = veh->part(veh->part_displayed_at(veh->part(cpart).mount));
    const vpart_info& part_info = part.info();

    using v_shapes = std::vector<const vpart_info*, std::allocator<const vpart_info*>>;
    const v_shapes& shapes = vpart_shapes[part_info.name() + part_info.item.str()];

    uilist smenu;
    smenu.text = _("Choose shape:");
    smenu.w_width_setup = [this]() { return getmaxx(w_list); };
    smenu.w_x_setup = [this](const int) { return getbegx(w_list); };
    smenu.w_y_setup = [this](const int) { return getbegy(w_list); };

    int ret_code = 0;
    for (const vpart_info* const shape : shapes) {
        uilist_entry entry(shape->name());
        entry.retval = ret_code++;
        entry.extratxt.left = 1;
        entry.extratxt.sym = special_symbol(shape->sym);
        entry.extratxt.color = shape->color;
        smenu.entries.emplace_back(entry);
    }

    sort_uilist_entries_by_line_drawing(smenu.entries);

    smenu.query();
    if (smenu.ret >= 0) {
        const vpart_info* selected_shape = shapes[smenu.ret];
        part.proxy_part_id = selected_shape->get_id();
        part.proxy_sym = selected_shape->sym;
    }
}

void veh_interact::do_assign_crew() {
    if (const auto refused = refusal_of('w', cant_do('w'))) {
        msg = *refused;
        return;
    }

    restore_on_out_of_scope<std::optional<std::string>> prev_title(title);
    title = _("Assign crew positions:");

    auto sel = [](const vehicle_part& pt) { return pt.is_seat(); };

    auto act = [&](vehicle_part& pt) {
        uilist menu;
        menu.text = _("Select crew member");

        if (pt.crew()) { menu.addentry(0, true, 'c', _("Clear assignment")); }

        for (const npc* e : g->allies()) {
            menu.addentry(e->getID().get_value(), true, -1, e->name);
        }

        menu.query();
        if (menu.ret == 0) {
            pt.unset_crew();
        } else if (menu.ret > 0) {
            const auto& who = *g->critter_by_id<npc>(character_id(menu.ret));
            veh->assign_seat(pt, who);
        }
    };

    overview(sel, act);
}

void veh_interact::do_rename() {
    std::string name =
        string_input_popup().title(_("Enter new vehicle name:")).width(20).query_string();
    if (!name.empty()) {
        veh->name = name;
        if (veh->tracking_on) {
            get_overmapbuffer(veh->get_dimension()).remove_vehicle(veh);
            // Add the vehicle again, this time with the new name
            get_overmapbuffer(veh->get_dimension()).add_vehicle(veh);
        }
    }
}

void veh_interact::do_relabel() {
    if (const auto refused = refusal_of('a', cant_do('a'))) {
        msg = *refused;
        return;
    }

    const vpart_position vp(*veh, cpart);
    std::string text =
        string_input_popup()
            .title(_("New label:"))
            .width(20)
            .text(vp.get_label().value_or(""))
            .query_string();
    // empty input removes the label
    vp.set_label(text);
}

/**
 * Returns the first part on the vehicle at the given position.
 * @param d The coordinates, relative to the viewport's 0-point (?)
 * @return The first vehicle part at the specified coordinates.
 */
auto veh_interact::part_at(tripoint_bub_ms d) -> int {
    return veh->part_displayed_at(veh->bubble_to_mount(d));
}

/**
 * Checks to see if you can potentially install this part at current position.
 * Affects coloring in display_list() and is also used to
 * sort can_mount so potentially installable parts come first.
 */
auto veh_interact::can_potentially_install(const vpart_info& vpart) -> bool {
    return get_avatar().has_trait(trait_DEBUG_HS)
        || vpart.install_requirements().can_make_with_inventory(crafting_inv, is_crafting_component);
}

/**
 * Moves the cursor on the vehicle editing window.
 * @param d How far to move the cursor.
 * @param dstart_at How far to change the start position for vehicle part descriptions
 */
void veh_interact::move_cursor(tripoint_rel_veh d, int dstart_at) {
    const auto& here = get_map();

    vehicle_cursor += d;
    if (d != tripoint_rel_veh::zero()) {
        start_limit = 0;
        parts_list_offset = 0;
    } else {
        start_at += dstart_at;
    }

    // Update the current active component index to the new position.
    cpart = veh->part_displayed_at(vehicle_cursor);
    const auto vehp = veh->mount_to_bubble(vehicle_cursor);
    const bool has_critter = g->critter_at(vehp);
    bool obstruct = here.impassable_ter_furn(vehp);
    const optional_vpart_position ovp = here.veh_at(vehp);
    if (ovp && &ovp->vehicle() != veh) { obstruct = true; }
    // Set obstruction if object is mountable to stop vehicles being built in windows, on tables
    // etc.
    if (here.has_flag(flag_MOUNTABLE, vehp)) {
        obstruct = true;
        // Sanity check that vehicle part is not over a passable but mountable piece of terrain
        if (ovp && &ovp->vehicle() == veh) { obstruct = false; }
    }

    can_mount.clear();
    if (!obstruct) {
        int divider_index = 0;
        for (const auto& vp : vpart_info::get_all()) {
            if (has_critter && vp.has_flag(VPFLAG_OBSTACLE)) { continue; }
            if (veh->can_mount(vehicle_cursor, vp.get_id())) {
                if (vp.get_id() != vpart_shapes[vp.name() + vp.item.str()][0]->get_id()) {
                    // only add first shape to install list
                    continue;
                }
                if (can_potentially_install(vp)) {
                    can_mount.insert(can_mount.begin() + divider_index++, &vp);
                } else {
                    can_mount.push_back(&vp);
                }
            }
        }
    }

    need_repair.clear();
    parts_here.clear();
    wheel = nullptr;
    if (cpart >= 0) {
        parts_here = veh->parts_at_relative(veh->part(cpart).mount, true);
        for (size_t i = 0; i < parts_here.size(); i++) {
            auto& pt = veh->part(parts_here[i]);

            if (pt.base->damage() > 0 && pt.info().is_repairable()) { need_repair.push_back(i); }
            if (pt.info().has_flag("WHEEL")) { wheel = &pt; }
        }
    }

    /* Update the lifting quality to be the that is available for this newly selected tile */
    cache_tool_availability_update_lifting(vehp);
}

void veh_interact::display_grid() {
    // border window
    draw_border(w_border);

    // match grid lines
    const int y_mode = getmaxy(w_mode) + 1;
    // |-
    mvwputch(w_border, point(0, y_mode), BORDER_COLOR, LINE_XXXO);
    // -|
    mvwputch(w_border, point(TERMX - 1, y_mode), BORDER_COLOR, LINE_XOXX);
    const int y_list = getbegy(w_list) + getmaxy(w_list);
    // |-
    mvwputch(w_border, point(0, y_list), BORDER_COLOR, LINE_XXXO);
    // -|
    mvwputch(w_border, point(TERMX - 1, y_list), BORDER_COLOR, LINE_XOXX);

    const int grid_w = getmaxx(w_border) - 2;

    // Two lines dividing the three middle sections.
    for (int i = 1 + getmaxy(w_mode); i < (1 + getmaxy(w_mode) + page_size); ++i) {
        // |
        mvwputch(w_border, point(getmaxx(w_disp) + 1, i + 1), BORDER_COLOR, LINE_XOXO);
        // |
        mvwputch(w_border, point(getmaxx(w_disp) + 2 + getmaxx(w_list), i + 1), BORDER_COLOR,
                 LINE_XOXO);
    }
    // Two lines dividing the vertical menu sections.
    for (int i = 0; i < grid_w; ++i) {
        // -
        mvwputch(w_border, point(i + 1, getmaxy(w_mode) + 1), BORDER_COLOR, LINE_OXOX);
        // -
        mvwputch(w_border, point(i + 1, getmaxy(w_mode) + 2 + page_size), BORDER_COLOR, LINE_OXOX);
    }
    // Fix up the line intersections.
    mvwputch(w_border, point(getmaxx(w_disp) + 1, getmaxy(w_mode) + 1), BORDER_COLOR, LINE_OXXX);
    // _|_
    mvwputch(w_border, point(getmaxx(w_disp) + 1, getmaxy(w_mode) + 2 + page_size), BORDER_COLOR,
             LINE_XXOX);
    mvwputch(w_border, point(getmaxx(w_disp) + 2 + getmaxx(w_list), getmaxy(w_mode) + 1),
             BORDER_COLOR, LINE_OXXX);
    // _|_
    mvwputch(w_border,
             point(getmaxx(w_disp) + 2 + getmaxx(w_list), getmaxy(w_mode) + 2 + page_size),
             BORDER_COLOR, LINE_XXOX);

    wnoutrefresh(w_border);
}

/**
 * Draws the viewport with the vehicle.
 */
void veh_interact::display_veh() {
#if defined(TILES)
    if (get_option<bool>("VEHICLE_EDIT_TILES") && is_draw_tiles_mode()) {
        display_veh_tiles();
        return;
    }
#endif

    werase(w_disp);
    const point h_size = point(getmaxx(w_disp), getmaxy(w_disp)) / 2;

    if (debug_mode) {
        // show CoM, pivot in debug mode

        auto pivot = veh->pivot_point();
        auto com = veh->local_center_of_mass();

        mvwprintz(w_disp, point_zero, c_green, "CoM   %d,%d", com.x(), com.y());
        // NOLINTNEXTLINE(cata-use-named-point-constants)
        mvwprintz(w_disp, point(0, 1), c_red, "Pivot %d,%d", pivot.x(), pivot.y());
        mvwprintz(w_disp, point(0, 2), c_dark_gray, "Cur   %d,%d", vehicle_cursor.x(),
                  vehicle_cursor.y());

        const auto com_s = (com - vehicle_cursor).xy().rotate(3) + h_size;
        const auto pivot_s = (pivot - vehicle_cursor).xy().rotate(3) + h_size;

        for (int x = 0; x < getmaxx(w_disp); ++x) {
            if (x <= com_s.x()) { mvwputch(w_disp, point(x, com_s.y()), c_green, LINE_OXOX); }

            if (x >= pivot_s.x()) { mvwputch(w_disp, point(x, pivot_s.y()), c_red, LINE_OXOX); }
        }

        for (int y = 0; y < getmaxy(w_disp); ++y) {
            if (y <= com_s.y()) { mvwputch(w_disp, point(com_s.x(), y), c_green, LINE_XOXO); }

            if (y >= pivot_s.y()) { mvwputch(w_disp, point(pivot_s.x(), y), c_red, LINE_XOXO); }
        }
    }

    // Draw guidelines to make current selection point more visible.
    for (int y = 0; y < getmaxy(w_disp); ++y) {
        mvwputch(w_disp, point(h_size.x, y), c_dark_gray, LINE_XOXO);
    }

    for (int x = 0; x < getmaxx(w_disp); ++x) {
        mvwputch(w_disp, point(x, h_size.y), c_dark_gray, LINE_OXOX);
    }

    // Iterate over structural parts so we only hit each square once
    std::vector<int> structural_parts = veh->all_standalone_parts();
    for (auto& structural_part : structural_parts) {
        const int p = structural_part;
        nc_color col = veh->part_color(p);

        const auto q = (veh->part(p).mount - vehicle_cursor).xy().rotate(3);

        if (q == point_rel_veh::zero()) {
            col = hilite(col);
            cpart = p;
        }
        mvwputch(w_disp, h_size + q.raw(), col, part_glyph(*veh, p));
    }

    const int hw = getmaxx(w_disp) / 2;
    const int hh = getmaxy(w_disp) / 2;
    const auto vehp = veh->mount_to_bubble(vehicle_cursor);

    const auto& here = get_map();
    bool obstruct = here.impassable_ter_furn(vehp);
    const optional_vpart_position ovp = here.veh_at(vehp);
    if (ovp && &ovp->vehicle() != veh) { obstruct = true; }
    // Set obstruction if object is mountable to stop vehicles being built in windows, on tables
    // etc.
    if (here.has_flag(flag_MOUNTABLE, vehp)) {
        obstruct = true;
        // Sanity check that vehicle part is not over a passable but mountable piece of terrain
        if (ovp && &ovp->vehicle() == veh) { obstruct = false; }
    }
    nc_color col = cpart >= 0 ? veh->part_color(cpart) : c_black;
    const auto glyph = cpart >= 0 ? part_glyph(*veh, cpart) : special_symbol(' ');
    mvwputch(w_disp, point(hw, hh), obstruct ? red_background(col) : hilite(col), glyph);
    wnoutrefresh(w_disp);
}

#if defined(TILES)
/**
 * Draws the viewport with the vehicle using graphical tiles.
 */
void veh_interact::display_veh_tiles() {
    // Initialize tile preview if needed
    if (!tile_preview) { tile_preview = std::make_unique<vehicle_preview_window>(); }

    // Prepare the preview window with current display window bounds
    tile_preview->prepare(w_disp);

    // Clear the window first (for the border/background)
    werase(w_disp);
    wnoutrefresh(w_disp);

    tile_preview->display(*veh, vehicle_cursor, cpart);
}
#endif // TILES

static auto wheel_state_description(const vehicle& veh) -> std::string {
    const auto state = wheel_state_of(veh);
    if (state.boat && state.land) {
        return string_format(_("Wheels/boat: %s/%s"), state.wheels, state.hull);
    }

    if (state.boat) { return string_format(_("Boat: %s"), state.hull); }

    return string_format(_("Wheels: %s"), state.wheels);
}

/**
 * Displays the vehicle's stats at the bottom of the window.
 */
void veh_interact::display_stats() const {
    werase(w_stats);

    // see exec()
    const int extraw = ((TERMX - FULL_SCREEN_WIDTH) / 4) * 2;
    // 3 * stats_h
    const int slots = 24;
    int x[slots], y[slots], w[slots];

    units::volume total_cargo = 0_ml;
    units::volume free_cargo = 0_ml;
    for (const vpart_reference& vp : veh->get_any_parts("CARGO")) {
        const size_t p = vp.part_index();
        total_cargo += veh->max_volume(p);
        free_cargo += veh->free_volume(p);
    }

    const int second_column = 33 + (extraw / 4);
    const int third_column = 65 + (extraw / 2);
    for (int i = 0; i < slots; i++) {
        if (i < stats_h) {
            // First column
            x[i] = 1;
            y[i] = i;
            w[i] = second_column - 2;
        } else if (i < (2 * stats_h)) {
            // Second column
            x[i] = second_column;
            y[i] = i - stats_h;
            w[i] = third_column - second_column - 1;
        } else {
            // Third column
            x[i] = third_column;
            y[i] = i - 2 * stats_h;
            w[i] = extraw - third_column - 2;
        }
    }

    bool is_boat = !veh->floating.empty();
    bool is_ground = !veh->wheelcache.empty() || !is_boat;
    bool is_aircraft = veh->is_aircraft() && veh->is_flying_in_air();

    const auto vel_to_int = [](const double vel) {
        return static_cast<int>(convert_velocity(vel, VU_VEHICLE));
    };

    int i = 0;

    // these lambdas simplifies printing stat for vehicle line-by-line
    const auto print_stat_color = [&](auto color, auto... args) {
        fold_and_print(w_stats, point(x[i], y[i]), w[i], color, args...);
        i++;
    };
    const auto print_stat = [&](auto... args) { print_stat_color(c_light_gray, args...); };
    // print empty line if condition not matches
    const auto print_stat_if = [&](bool condition, auto... args) {
        if (condition) {
            print_stat(args...);
        } else {
            i++;
        }
    };

    if (is_aircraft) {
        print_stat(
            _("Air Safe/Top Speed: <color_light_green>%3d</color>/<color_light_red>%3d</color> %s"),
            vel_to_int(veh->safe_aircraft_velocity(false, !veh->engine_on)),
            vel_to_int(veh->max_air_velocity(false, !veh->engine_on)), velocity_units(VU_VEHICLE));
        print_stat(_("Air Acceleration: <color_light_blue>%3d</color> %s/s"),
                   vel_to_int(veh->aircraft_acceleration(false, !veh->engine_on)),
                   velocity_units(VU_VEHICLE));
    } else {
        if (is_ground) {
            print_stat(
                _("Safe/Top Speed: <color_light_green>%3d</color>/<color_light_red>%3d</color> %s"),
                vel_to_int(veh->safe_ground_velocity(false, !veh->engine_on)),
                vel_to_int(veh->max_ground_velocity(false, !veh->engine_on)),
                velocity_units(VU_VEHICLE));
            // TODO: extract accelerations units to its own function
            print_stat(
                //~ /t means per turn
                _("Acceleration: <color_light_blue>%3d</color> %s/s"),
                vel_to_int(veh->ground_acceleration(false, !veh->engine_on)),
                velocity_units(VU_VEHICLE));
        } else {
            i += 2;
        }
        if (is_boat) {
            print_stat(
                _("Water Safe/Top Speed: <color_light_green>%3d</color>/<color_light_red>%3d</color> %s"),
                vel_to_int(veh->safe_water_velocity(false, !veh->engine_on)),
                vel_to_int(veh->max_water_velocity(false, !veh->engine_on)),
                velocity_units(VU_VEHICLE));
            // TODO: extract accelerations units to its own function
            print_stat(
                //~ /t means per turn
                _("Water Acceleration: <color_light_blue>%3d</color> %s/s"),
                vel_to_int(veh->water_acceleration(false, !veh->engine_on)),
                velocity_units(VU_VEHICLE));
        } else {
            i += 2;
        }
    }
    print_stat(_("Mass: <color_light_blue>%5.0f</color> %s"), convert_weight(veh->total_mass()),
               weight_units());
    if (veh->has_lift()) {
        // convert newton to kg.
        units::mass active_lift_as_mass = units::from_newton(
            veh->total_lift(true, false, !veh->engine_on, false));
        units::mass passive_lift_as_mass = units::from_newton(
            veh->total_lift(true, false, !veh->engine_on, true));
        print_stat(
            _("Maximum Lift (act/idle): (<color_light_blue>%5.0f</color>, <color_light_blue>%5.0f</color>) %s"),
            convert_weight(active_lift_as_mass), convert_weight(passive_lift_as_mass),
            weight_units());
        if (veh->has_part("WING")) {
            print_stat(_("Liftoff Speed: <color_light_blue>%3d</color> %s"),
                       veh->get_takeoff_speed(), velocity_units(VU_VEHICLE));
        }
    }
    if (is_boat) {
        // convert newton to kg.
        units::mass buoyancy_as_mass = units::from_newton(
            veh->max_buoyancy() + veh->total_balloon_lift());
        print_stat(_("Maximum Buoyancy: <color_light_blue>%5.0f</color> %s"),
                   convert_weight(buoyancy_as_mass), weight_units());
    }
    print_stat(
        _("Cargo Volume: <color_light_blue>%s</color> / <color_light_blue>%s</color> %s"),
        format_volume(total_cargo - free_cargo), format_volume(total_cargo), volume_units_abbr());
    // Write the overall damage
    mvwprintz(w_stats, point(x[i], y[i]), c_light_gray, _("Status:"));
    x[i] += utf8_width(_("Status:")) + 1;
    print_stat_color(total_durability_color, total_durability_text);

    print_stat(wheel_state_description(*veh));

    // This lambda handles printing parts in the "Most damaged" and "Needs repair" cases
    // for the veh_interact ui
    const auto print_part = [&](const std::string& str, int slot, vehicle_part* pt) {
        mvwprintz(w_stats, point(x[slot], y[slot]), c_light_gray, str);
        int iw = utf8_width(str) + 1;
        return fold_and_print(
            w_stats, point(x[slot] + iw, y[slot]), w[slot], c_light_gray, pt->name());
    };

    vehicle_part* mostDamagedPart = get_most_damaged_part();
    vehicle_part* most_repairable = get_most_repariable_part();

    // Write the most damaged part
    if (mostDamagedPart && mostDamagedPart->damage_percent()) {
        const std::string damaged_header =
            mostDamagedPart == most_repairable
                ? _("Most damaged:")
                : _("Most damaged (can't repair):");
        i += print_part(damaged_header, i, mostDamagedPart);
    } else {
        i += 1;
    }

    // Write the part that needs repair the most.
    if (most_repairable && most_repairable != mostDamagedPart) {
        const std::string needsRepair = _("Needs repair:");
        i += print_part(needsRepair, i, most_repairable);
    } else {
        i += 1;
    }

    print_stat(_("Air drag:       <color_light_blue>%5.2f</color>"), veh->coeff_air_drag());

    print_stat_if(
        is_boat, _("Water drag:     <color_light_blue>%5.2f</color>"), veh->coeff_water_drag());

    print_stat_if(
        is_ground, _("Rolling drag:   <color_light_blue>%5.2f</color>"), veh->coeff_rolling_drag());

    print_stat(_("Static drag:    <color_light_blue>%5d</color>"), veh->static_drag(false));

    print_stat(
        _("Offroad:        <color_light_blue>%4d</color>%%"),
        static_cast<int>(veh->k_traction(veh->wheel_area() * veh->average_or_rating()) * 100));

    if (is_boat) {

        const double water_clearance = veh->water_hull_height() - veh->water_draft();
        std::string draft_string =
            water_clearance > 0
                ? _("Draft/Clearance:<color_light_blue>%4.2f</color>m/<color_light_blue>%4.2f</color>m")
                : _("Draft/Clearance:<color_light_blue>%4.2f</color>m/<color_light_red>%4.2f</color>m");

        print_stat(draft_string.c_str(), veh->water_draft(), water_clearance);
    }

    i = std::max(i, 2 * stats_h);

    int fuel_gauge_start_y = y[i];
    if (display_object_ids) {
        // Print vehicle type id over above gauges
        mvwprintz(w_stats, point(x[i], fuel_gauge_start_y), c_light_blue,
                  string_format("[%s]", veh->type));
        fuel_gauge_start_y++;
    }

    // Print fuel percentage & type name only if it fits in the window, 10 is width of "E...F 100%"
    veh->print_fuel_indicators(
        w_stats, point(x[i], fuel_gauge_start_y), fuel_index, true, (x[i] + 10 < getmaxx(w_stats)),
        (x[i] + 10 < getmaxx(w_stats)));

    if (install_info) {
        const int details_w = getmaxx(w_details);
        // clear rightmost blocks of w_stats to avoid overlap
        int stats_col_2 = 33;
        int stats_col_3 = 65 + ((TERMX - FULL_SCREEN_WIDTH) / 4);
        int clear_x = getmaxx(w_stats) - details_w + 1 >= stats_col_3 ? stats_col_3 : stats_col_2;
        for (int i = 0; i < getmaxy(w_stats); i++) {
            mvwhline(w_stats, point(clear_x, i), ' ', getmaxx(w_stats) - clear_x);
        }
    }

    wnoutrefresh(w_stats);
}

void veh_interact::display_name() {
    werase(w_name);
    // NOLINTNEXTLINE(cata-use-named-point-constants)
    mvwprintz(w_name, point(1, 0), c_light_gray, _("Name: "));

    mvwprintz(w_name, point(1 + utf8_width(_("Name: ")), 0),
              !veh->is_owned_by(get_avatar(), true) ? c_light_red : c_light_green,
              string_format(_("%s (%s)"), veh->name, veh->get_owner_name()));
    wnoutrefresh(w_name);
}

static auto veh_act_desc(
    const input_context& ctxt, const std::string& id, const std::string& desc,
    const task_reason reason) -> std::string {
    static const translation inline_fmt_enabled = to_translation(
        "keybinding", "<color_light_gray>%1$s<color_light_green>%2$s</color>%3$s</color>");
    static const translation inline_fmt_disabled =
        to_translation("keybinding", "<color_dark_gray>%1$s<color_green>%2$s</color>%3$s</color>");
    static const translation separate_fmt_enabled = to_translation(
        "keybinding", "<color_light_gray><color_light_green>%1$s</color>-%2$s</color>");
    static const translation separate_fmt_disabled =
        to_translation("keybinding", "<color_dark_gray><color_green>%1$s</color>-%2$s</color>");
    if (reason == task_reason::CAN_DO) {
        return ctxt.get_desc(
            id, desc, input_context::allow_all_keys, inline_fmt_enabled, separate_fmt_enabled);
    } else {
        return ctxt.get_desc(
            id, desc, input_context::allow_all_keys, inline_fmt_disabled, separate_fmt_disabled);
    }
}

/**
 * Prints the list of usable commands, and highlights the hotkeys used to activate them.
 */
void veh_interact::display_mode() {
    werase(w_mode);

    if (title.has_value()) {
        nc_color title_col = c_light_gray;
        // NOLINTNEXTLINE(cata-use-named-point-constants)
        print_colored_text(w_mode, point(1, 0), title_col, title_col, title.value());
    } else {
        constexpr size_t action_cnt = 12;
        const std::array<std::string, action_cnt> actions = {{
            veh_act_desc(main_context, "INSTALL", pgettext("veh_interact", "install"), cant_do('i')),
            veh_act_desc(main_context, "REPAIR", pgettext("veh_interact", "repair"), cant_do('r')),
            veh_act_desc(main_context, "MEND", pgettext("veh_interact", "mend"), cant_do('m')),
            veh_act_desc(main_context, "REFILL", pgettext("veh_interact", "refill"), cant_do('f')),
            veh_act_desc(main_context, "REMOVE", pgettext("veh_interact", "remove"), cant_do('o')),
            veh_act_desc(main_context, "SIPHON", pgettext("veh_interact", "siphon"), cant_do('s')),
            veh_act_desc(main_context, "UNLOAD", pgettext("veh_interact", "unload"), cant_do('d')),
            veh_act_desc(main_context, "ASSIGN_CREW", pgettext("veh_interact", "crew"),
                         cant_do('w')),
            veh_act_desc(main_context, "RENAME", pgettext("veh_interact", "rename"),
                         task_reason::CAN_DO),
            veh_act_desc(main_context, "RELABEL", pgettext("veh_interact", "label"), cant_do('a')),
            veh_act_desc(main_context, "CHANGE_SHAPE", pgettext("veh_interact", "shape"),
                         cant_do('p')),
            veh_act_desc(main_context, "QUIT", pgettext("veh_interact", "back"),
                         task_reason::CAN_DO),
        }};

        std::array<int, action_cnt + 1> pos;
        pos[0] = 0;
        for (size_t i = 0; i < action_cnt; i++) {
            pos[i + 1] = pos[i] + utf8_width(actions[i], true);
        }
        const int space = std::max<int>(getmaxx(w_mode) - pos.back(), action_cnt + 1);
        for (size_t i = 0; i < action_cnt; i++) {
            nc_color dummy = c_white;
            print_colored_text(
                w_mode, point(pos[i] + space * (i + 1) / (action_cnt + 1), 0), dummy, c_white,
                actions[i]);
        }
    }
    wnoutrefresh(w_mode);
}

/**
 * Draws the list of parts that can be mounted in the selected square. Used
 * when installing new parts.
 * @param pos The current cursor position in the list.
 * @param list The list to display parts from.
 * @param header Number of lines occupied by the list header
 */
void veh_interact::display_list(
    size_t pos, const std::vector<const vpart_info*>& list, const int header) {
    werase(w_list);
    int lines_per_page = page_size - header;
    size_t page = pos / lines_per_page;
    for (size_t i = page * lines_per_page; i < (page + 1) * lines_per_page && i < list.size();
         i++) {
        const vpart_info& info = *list[i];
        int y = i - page * lines_per_page + header;
        mvwputch(w_list, point(1, y), info.color, special_symbol(info.sym));
        nc_color col = can_potentially_install(info) ? c_white : c_dark_gray;
        trim_and_print(
            w_list, point(3, y), getmaxx(w_list) - 3, pos == i ? hilite(col) : col, info.name());
    }

    if (install_info) {
        auto& tab_list = install_info->tab_list;
        auto& tab_list_short = install_info->tab_list_short;
        auto& tab = install_info->tab;
        // draw tab menu
        int tab_x = 0;
        for (size_t i = 0; i < tab_list.size(); i++) {
            std::string tab_name = (tab == i) ? tab_list[i] : tab_list_short[i]; // full name for
                                                                                 // selected tab
            tab_x += (tab == i); // add a space before selected tab
            draw_subtab(w_list, tab_x, tab_name, tab == i, false);
            tab_x += (1 + utf8_width(tab_name) + (tab == i)); // one space padding and add a space
                                                              // after selected tab
        }
    }
    wnoutrefresh(w_list);
}

/**
 * Used when installing parts.
 * Opens up w_details containing info for part currently selected in w_list.
 */
void veh_interact::display_details(const vpart_info* part) {
    const int details_w = getmaxx(w_details);

    werase(w_details);

    wborder(w_details, LINE_XOXO, LINE_XOXO, LINE_OXOX, LINE_OXOX, LINE_OXXO, LINE_OOXX, LINE_XXOO,
            LINE_XOOX);

    if (part == nullptr) {
        wnoutrefresh(w_details);
        return;
    }
    // displays data in two columns
    int column_width = details_w / 2;
    int col_1 = 2;
    int col_2 = col_1 + column_width;
    int line = 0;
    bool small_mode = column_width < 20;

    // line 0: part name
    fold_and_print(w_details, point(col_1, line), details_w, c_light_green, part->name());

    // line 1: (column 1) durability   (column 2) damage mod
    fold_and_print(
        w_details, point(col_1, line + 1), column_width, c_white,
        "%s: <color_light_gray>%d</color>", small_mode ? _("Dur") : _("Durability"),
        part->durability);
    fold_and_print(
        w_details, point(col_2, line + 1), column_width, c_white,
        "%s: <color_light_gray>%d%%</color>", small_mode ? _("Dmg") : _("Damage"), part->dmg_mod);

    // line 2: (column 1) weight   (column 2) folded volume (if applicable)
    fold_and_print(
        w_details, point(col_1, line + 2), column_width, c_white,
        "%s: <color_light_gray>%.1f%s</color>", small_mode ? _("Wgt") : _("Weight"),
        convert_weight(part->item->weight), weight_units());
    if (part->folded_volume != 0_ml) {
        fold_and_print(
            w_details, point(col_2, line + 2), column_width, c_white,
            "%s: <color_light_gray>%s %s</color>", small_mode ? _("FoldVol") : _("Folded Volume"),
            format_volume(part->folded_volume), volume_units_abbr());
    }

    // line 3: (column 1) size, bonus, wheel diameter (if applicable)    (column 2) epower, wheel
    // width (if applicable)
    if (part->size > 0_ml && part->has_flag(VPFLAG_CARGO)) {
        fold_and_print(
            w_details, point(col_1, line + 3), column_width, c_white,
            "%s: <color_light_gray>%s %s</color>", small_mode ? _("Cap") : _("Capacity"),
            format_volume(part->size), volume_units_abbr());
    }

    if (part->bonus > 0) {
        if (const auto label = bonus_label_of(*part, small_mode); !label.empty()) {
            fold_and_print(w_details, point(col_1, line + 3), column_width, c_white,
                           "%s: <color_light_gray>%d</color>", label, part->bonus);
        }
    }

    if (part->has_flag(VPFLAG_WHEEL)) {
        // Note: there is no guarantee that whl is non-empty!
        const cata::value_ptr<islot_wheel>& whl = part->item->wheel;
        fold_and_print(
            w_details, point(col_1, line + 3), column_width, c_white,
            "%s: <color_light_gray>%s</color>", small_mode ? _("Dia") : _("Wheel Diameter"),
            wheel_dimensions::format_for_display(whl ? whl->diameter : 0).c_str());
        fold_and_print(
            w_details, point(col_2, line + 3), column_width, c_white,
            "%s: <color_light_gray>%s</color>", small_mode ? _("Wdt") : _("Wheel Width"),
            wheel_dimensions::format_for_display(whl ? whl->width : 0).c_str());
    }

    if (part->epower != 0) {
        fold_and_print(
            w_details, point(col_2, line + 3), column_width, c_white,
            "%s: <color_light_gray>%+4d</color>", small_mode ? _("Epwr") : _("Electric Power"),
            part->epower);
    }

    // line 4 [horizontal]: fuel_type (if applicable)
    // line 4 [vertical/hybrid]: (column 1) fuel_type (if applicable)    (column 2) power (if
    // applicable) line 5 [horizontal]: power (if applicable)
    if (!part->fuel_type.is_null()) {
        fold_and_print(w_details, point(col_1, line + 4), column_width, c_white,
                       _("Charge: <color_light_gray>%s</color>"), item::nname(part->fuel_type));
    }
    int part_consumption = part->energy_consumption;
    if (part_consumption != 0) {
        fold_and_print(w_details, point(col_2, line + 4), column_width, c_white,
                       _("Drain: <color_light_gray>%+8d</color>"), -part_consumption);
    }

    // line 5 [vertical/hybrid] flags
    // 6 [horizontal]: (column 1) flags    (column 2) battery capacity (if applicable)
    fold_and_print(w_details, point(col_1, line + 5), details_w, c_yellow, flag_labels_of(*part));

    if (shows_battery_capacity(*part)) {
        const cata::value_ptr<islot_magazine>& battery = part->item->magazine;
        fold_and_print(
            w_details, point(col_2, line + 5), column_width, c_white,
            "%s: <color_light_gray>%8d</color>", small_mode ? _("BatCap") : _("Battery Capacity"),
            battery->capacity);
    } else {
        const auto part_power = part_power_of(*part);
        if (part_power != 0) {
            fold_and_print(w_details, point(col_2, line + 5), column_width, c_white,
                           _("Power: <color_light_gray>%+8d</color>"), part_power);
        }
    }

    wnoutrefresh(w_details);
}

void veh_interact::count_durability() {
    auto info = veh->vehicle_damage_summary();
    total_durability_text = info.first;
    total_durability_color = info.second;
}

auto veh_interact::client_view() -> ec::screen_view {
    using namespace std::views;
    namespace ranges = std::ranges;
    const auto installing = install_info != nullptr;
    const auto choosing = static_cast<bool>(overview_action);
    const auto picking = picking_cmd != ' ';
    // The vehicle and the cursor, before a task picks what it acts on.
    const auto exploring = !installing && !choosing && !picking;
    auto parts = std::vector<ec::component>{};
    auto affordances = std::vector<ec::affordance>{};
    auto focus_component = std::string{blueprint_id};
    auto focus_row = mount_id(vehicle_cursor.xy().raw());

    parts.push_back(blueprint({.veh = *veh, .cursor = vehicle_cursor, .pickable = exploring}));
    if (exploring) {
        affordances.push_back(ec::invoke_affordance({
            .id = cursor_action,
            .label = _("Move cursor"),
            .args = {.row = ec::row_shape{.component_id = blueprint_id}},
        }));
    }

    // The parts under the cursor, from which repair and remove pick.
    auto part_rows = std::vector<ec::row>{};
    for (const auto index : parts_here) {
        const auto label = part_list_label_of(*veh, index, true);
        const auto at = static_cast<int>(part_rows.size());
        const auto pickable =
            picking_cmd == 'o' || (picking_cmd == 'r' && ranges::contains(need_repair, at));
        auto place = std::string{};
        if (at == 0) {
            place = vpart_position(*veh, index).is_inside() ? _("Interior") : _("Exterior");
        }
        part_rows.push_back({
            .id = part_row_id(index),
            .label = label.open + label.name + label.close,
            .description = place,
            .selectable = pickable,
            .selected = picking && at == highlight_part,
        });
    }
    parts.push_back(ec::list({
        .id = parts_id,
        .rows = std::move(part_rows),
        .selection = picking ? "single" : "none",
        .activate = picking ? parts_select : "",
        .empty = _("No parts here."),
    }));
    if (picking) {
        affordances.push_back(ec::invoke_affordance({
            .id = parts_select,
            .label = _("Select"),
            .args = {.row = ec::row_shape{.component_id = parts_id}},
            .role = "select",
        }));
        focus_component = parts_id;
        focus_row =
            highlight_part >= 0 && highlight_part < static_cast<int>(parts_here.size())
                ? part_row_id(parts_here[highlight_part])
                : std::string{};
    }
    if (cpart >= 0) {
        if (const auto label = vpart_position(*veh, cpart).get_label()) {
            parts.push_back(
                {.id = "veh:label",
                 .body = ec::text_body{.markup = string_format(_("Label: %s"), *label)}});
        }
    }
    // What the task asks for, or what the parts under the cursor are.
    parts.push_back(
        {.id = "veh:message",
         .body = ec::text_body{.markup = msg.value_or(descriptions_of(*veh, parts_here))}});

    if (installing) {
        const auto& info = *install_info;
        auto tab_entries = std::vector<ec::tab_entry>{};
        for (const auto& name : info.tab_list) {
            tab_entries.push_back({
                .id = std::string{install_tab_ids[tab_entries.size()]},
                .label = name,
                .selected = info.tab == tab_entries.size(),
            });
        }
        auto rows = std::vector<ec::row>{};
        for (const auto& part : info.tab_vparts) {
            rows.push_back({
                .id = vpart_row_id(part),
                .label = part->name(),
                .selected = std::ssize(rows) == info.pos,
                .color = string_from_color(can_potentially_install(*part) ? c_white : c_dark_gray),
            });
        }
        parts.push_back(ec::tabs({
            .id = install_tabs_id,
            .tabs = std::move(tab_entries),
            .select = install_tab,
            .child = ec::list({
                .id = install_list_id,
                .rows = std::move(rows),
                .selection = "single",
                .activate = install_select,
                .filterable = true,
                .filter = info.filter,
                .search = install_filter,
            }),
        }));
        if (sel_vpart_info != nullptr) {
            parts.push_back(ec::panel({
                .id = "veh:install:details",
                .title = sel_vpart_info->name(),
                .stats = part_details(*sel_vpart_info),
            }));
        }
        affordances.push_back(ec::invoke_affordance({
            .id = install_tab,
            .label = _("Show"),
            .args = {.row = ec::row_shape{.component_id = install_tabs_id}},
        }));
        affordances.push_back(ec::invoke_affordance({
            .id = install_select,
            .label = _("Select"),
            .args = {.row = ec::row_shape{.component_id = install_list_id}},
            .role = "select",
        }));
        affordances.push_back(ec::invoke_affordance({
            .id = install_filter,
            .label = main_context.get_action_name("FILTER"),
            .args = {.text = ec::text_shape{.initial = info.filter}},
        }));
        focus_component = install_list_id;
        focus_row =
            info.pos >= 0 && info.pos < static_cast<int>(info.tab_vparts.size())
                ? vpart_row_id(info.tab_vparts[info.pos])
                : std::string{};
    } else {
        // The engines, tanks, batteries, generators, reactors, turrets and seats of the vehicle,
        // from which refill, mend, siphon and crew pick.
        auto rows = std::vector<ec::row>{};
        auto last = std::string{};
        for (const auto i : iota(0, static_cast<int>(overview_opts.size()))) {
            const auto& option = overview_opts[i];
            const auto& part = *option.part;
            if (option.key != last) {
                rows.push_back({
                    .id = "section:" + option.key,
                    .label = section_label(option.key),
                    .selectable = false,
                    .header = true,
                });
                last = option.key;
            }
            const auto index = veh->index_of_part(&part);
            auto columns = std::vector<game_client::interaction_column>{};
            if (const auto* const crew = part.crew()) {
                columns.push_back(
                    {.key = "crew", .label = _("Who"), .value = crew->name, .color = {}});
            }
            const auto pickable = choosing && option.hotkey != '\0';
            rows.push_back({
                .id = overview_row_id(option.key, index),
                .label = part_list_label_of(*veh, index, true).name,
                .hotkey = pickable ? std::string(1, option.hotkey) : std::string{},
                .enabled = !choosing || pickable,
                .selectable = pickable,
                .selected = choosing ? i == overview_pos : overview_enable && overview_enable(part),
                .columns = std::move(columns),
            });
        }
        parts.push_back(ec::list({
            .id = overview_id,
            .rows = std::move(rows),
            .selection = choosing ? "single" : "none",
            .activate = choosing ? overview_select : "",
        }));
        if (choosing) {
            affordances.push_back(ec::invoke_affordance({
                .id = overview_select,
                .label = _("Select"),
                .args = {.row = ec::row_shape{.component_id = overview_id}},
                .role = "select",
            }));
            focus_component = overview_id;
            focus_row =
                overview_pos >= 0 && overview_pos < static_cast<int>(overview_opts.size())
                    ? overview_row_id(overview_opts[overview_pos].key,
                                      veh->index_of_part(overview_opts[overview_pos].part))
                    : std::string{};
        }
    }

    // The tasks of the mode bar that would only say why they cannot start.
    const auto* const most_repairable = get_most_repariable_part();
    auto denials = std::vector<ec::denial>{};
    if (exploring) {
        for (const auto& task : task_actions) {
            const auto reason = cant_do(task.mode);
            auto refused = refusal_of(task.mode, reason);
            // With nothing to repair here, repair moves the cursor to the part that needs it most.
            if (task.mode == 'r' && reason == INVALID_TARGET && most_repairable != nullptr
                && most_repairable->damage_percent()) {
                refused.reset();
            }
            if (refused) {
                denials.push_back(
                    {.id = std::string{task.action}, .reason = remove_color_tags(*refused)});
            }
        }
    }

    return {
        .title = veh->name,
        .root = ec::panel({
            .id = "veh",
            .title = string_format(_("%s (%s)"), veh->name, veh->get_owner_name()),
            .subtitle = title.value_or(std::string{}),
            .stats = vehicle_stats({
                .veh = *veh,
                .durability = total_durability_text,
                .most_damaged = get_most_damaged_part(),
                .most_repairable = most_repairable,
            }),
            .child = ec::split({
                .id = "veh:body",
                .active = focus_component,
                .children = std::move(parts),
            }),
        }),
        .affordances = std::move(affordances),
        .denials = std::move(denials),
        .focus_component = focus_component,
        .focus_row = focus_row,
    };
}

void act_vehicle_siphon(vehicle* veh) {
    std::vector<itype_id> fuels;
    bool has_liquid = false;
    for (const vpart_reference& vp : veh->get_any_parts(VPFLAG_FLUIDTANK)) {
        if (vp.part().get_base().contents_made_of(LIQUID)) {
            has_liquid = true;
            break;
        }
    }
    if (!has_liquid) {
        add_msg(m_info, _("The vehicle has no liquid fuel left to siphon."));
        return;
    }

    std::string title = _("Select tank to siphon:");
    auto sel = [](const vehicle_part& pt) {
        return pt.is_tank() && pt.get_base().contents_made_of(LIQUID);
    };
    vehicle_part& tank = veh_interact::select_part(*veh, sel, title);
    if (tank) {
        const item& base = tank.get_base();
        const int idx = veh->find_part(base);
        liquid_handler::handle_liquid(veh, idx, 1);
    }
}

void act_vehicle_unload_fuel(vehicle* veh) {
    auto& you = get_avatar();
    std::vector<itype_id> fuels;
    for (auto& e : veh->fuels_left()) {
        if (e.first == fuel_type_battery || e.first->phase != SOLID) {
            // This skips battery and plutonium cells
            continue;
        }
        fuels.push_back(e.first);
    }
    if (fuels.empty()) {
        add_msg(m_info, _("The vehicle has no solid fuel left to remove."));
        return;
    }
    itype_id fuel;
    if (fuels.size() > 1) {
        uilist smenu;
        smenu.text = _("Remove what?");
        for (size_t i = 0; i < fuels.size(); i++) {
            const itype_id& fuel = fuels[i];
            if (fuel == itype_plut_cell && veh->fuel_left(fuel) < PLUTONIUM_CHARGES) { continue; }
            smenu.entries.emplace_back(
                uilist_entry(item::nname(fuel)).with_retval(static_cast<int>(i)));
        }
        smenu.query();
        if (smenu.ret < 0 || static_cast<size_t>(smenu.ret) >= fuels.size()) {
            add_msg(m_info, _("Never mind."));
            return;
        }
        fuel = fuels[smenu.ret];
    } else {
        fuel = fuels.front();
    }

    int qty = veh->fuel_left(fuel);
    if (fuel == itype_plut_cell) {
        if (qty / PLUTONIUM_CHARGES == 0) {
            add_msg(m_info, _("The vehicle has no fully charged plutonium cells."));
            return;
        }
        detached_ptr<item> plutonium = item::spawn(fuel, calendar::turn, qty / PLUTONIUM_CHARGES);
        add_msg(m_info, _("You unload %s from the vehicle."), plutonium->display_name());
        veh->drain(fuel, qty - (qty % PLUTONIUM_CHARGES));
        you.i_add_or_drop(std::move(plutonium));
    } else {
        detached_ptr<item> solid_fuel = item::spawn(fuel, calendar::turn, qty);
        add_msg(m_info, _("You unload %s from the vehicle."), solid_fuel->display_name());
        veh->drain(fuel, qty);
        you.i_add_or_drop(std::move(solid_fuel));
    }
}

/**
 * Called when the activity timer for installing parts, repairing, etc times
 * out and the action is complete.
 */
void veh_interact::complete_vehicle(Character& who) {
    if (who.activity->values.size() < 6) {
        debugmsg("Invalid activity ACT_VEHICLE values:%d", who.activity->values.size());
        return;
    }
    const bool legacy = who.activity->values.size() == 8;

    map& here = get_map();
    tripoint_abs_ms abs_part_loc;
    if (legacy) {
        abs_part_loc = tripoint_abs_ms(
            who.activity->values[0], who.activity->values[1], who.activity->values[7]);
    } else {
        abs_part_loc = tripoint_abs_ms(
            who.activity->values[0], who.activity->values[1], who.activity->values[2]);
    }
    optional_vpart_position vp = here.veh_at(abs_part_loc);
    if (!vp) {
        // so the vehicle could have lost some of its parts from other NPCS works during this
        // player/NPCs activity. check the vehicle points that were stored at beginning of activity.
        if (!who.activity->coord_set.empty()) {
            for (const auto pt : who.activity->coord_set) {
                vp = here.veh_at(abs_to_bub(pt));
                if (vp) { break; }
            }
        }
        // check again, to see if it really is a case of vehicle gone missing.
        if (!vp) {
            debugmsg("Activity ACT_VEHICLE: vehicle not found");
            return;
        }
    }
    vehicle* const veh = &vp->vehicle();

    const vpart_id part_id(who.activity->str_values[0]);
    int vehicle_part = who.activity->values[6];
    tripoint_mnt_veh cursor_pos;
    if (legacy) {
        cursor_pos = tripoint_mnt_veh(-who.activity->values[4], -who.activity->values[5], 0);
    } else {
        cursor_pos = tripoint_mnt_veh(
            who.activity->values[3], who.activity->values[4], who.activity->values[5]);
    }

    const vpart_info& vpinfo = part_id.obj();

    if (const auto& targets = who.activity->targets; targets.size() > 1) {
        const auto parts = veh->get_all_parts();
        const auto chosen = std::ranges::find_if(parts, [&](const vpart_reference& it) {
            return targets[1] == it.part().get_base();
        });
        vehicle_part = chosen == parts.end() ? veh->part_count() : (*chosen).part_index();
    }
    if (who.activity->index != 'i' && vehicle_part >= veh->part_count()) {
        who.add_msg_if_player(
            m_info, _("The %s has already been removed by someone else."), vpinfo.name());
        return;
    }

    // cmd = Install Repair reFill remOve Siphon Unload reName relAbel
    switch (static_cast<char>(who.activity->index)) {
        case 'i': {
            const inventory& inv = who.crafting_inventory();

            const auto reqs = vpinfo.install_requirements();
            const auto using_debug_hammerspace = who.has_trait(trait_DEBUG_HS);
            if (!using_debug_hammerspace
                && !reqs.can_make_with_inventory(inv, is_crafting_component)) {
                add_msg(m_info, _("You don't meet the requirements to install the %s."),
                        vpinfo.name());
                break;
            }
            // The vehicle may have changed since the work began.
            if (!veh->can_mount(cursor_pos, part_id)) {
                debugmsg("complete_vehicle install part fails dx=%d dy=%d dz=%d id=%s",
                         cursor_pos.x(), cursor_pos.y(), cursor_pos.z(), part_id.c_str());
                break;
            }
            detached_ptr<item> base;
            if (using_debug_hammerspace) {
                base = spawn_debug_install_base(vpinfo);
            } else {
                // Consume items, extracting the specific base item for the installed part.
                for (auto& obj : crafting::consume_requirements(who, reqs)) {
                    if (obj->typeId() == vpinfo.item) { base = std::move(obj); }
                }
            }
            if (!base) {
                if (!using_debug_hammerspace) {
                    add_msg(m_info, _("Could not find base part in requirements for %s."),
                            vpinfo.name());
                    break;
                } else {
                    base = spawn_debug_install_base(vpinfo);
                }
            }

            who.invalidate_crafting_inventory();

            const auto partnum = veh->install_part(cursor_pos, part_id, std::move(base));

            // Need map-relative coordinates to compare to output of look_around.
            // Need to call coord_translate() directly since it's a new part.
            const auto vehp = veh->mount_to_bubble(cursor_pos);

            if (vpinfo.has_flag(VPFLAG_CONE_LIGHT) || vpinfo.has_flag(VPFLAG_WIDE_CONE_LIGHT)
                || vpinfo.has_flag(VPFLAG_HALF_CIRCLE_LIGHT)) {


                // Stash offset and set it to the location of the part so look_around will start
                // there.
                tripoint_rel_ms old_view_offset;

                auto* u = who.as_avatar();
                if (u) {
                    old_view_offset = u->view_offset;
                    u->view_offset = vehp - who.bub_pos();
                }


                tripoint_rel_ms delta;
                do {
                    popup(
                        _("Press space, choose a facing direction for the new %s and confirm with enter."),
                        vpinfo.name());
                    const std::optional<tripoint_bub_ms> chosen = g->look_around();
                    if (!chosen) { continue; }
                    delta = *chosen - vehp;
                    // atan2 only gives reasonable values when delta is not all zero
                } while (delta == tripoint_rel_ms::zero());

                // Restore previous view offsets.
                if (u) { u->view_offset = old_view_offset; }

                units::angle dir = normalize(atan2(delta.raw().xy()) - veh->face.dir());

                veh->part(partnum).direction = dir;
            }

            // TODO: allow boarding for non-players as well.
            player* const pl = g->critter_at<player>(vehp);
            if (vpinfo.has_flag(VPFLAG_BOARDABLE) && pl && !pl->in_vehicle) {
                here.board_vehicle(vehp, pl);
            }

            who.add_msg_if_player(
                m_good, _("You install a %1$s into the %2$s."), veh->part(partnum).name(),
                veh->name);

            for (const auto& sk : vpinfo.install_skills) {
                who.practice(sk.first, veh_utils::calc_xp_gain(vpinfo, sk.first, who));
            }
            here.add_vehicle_to_cache(veh);
            break;
        }

        case 'r': {
            veh_utils::repair_part(*veh, veh->part(vehicle_part), who);
            break;
        }

        case 'f': {
            if (who.activity->targets.empty() || !who.activity->targets.front()) {
                debugmsg("Activity ACT_VEHICLE: missing refill source");
                break;
            }

            item* src = &*who.activity->targets.front();
            struct vehicle_part& pt = veh->part(vehicle_part);
            if (pt.is_tank() && src->is_container() && !src->contents.empty()) {
                src->contents.front().attempt_detach([&pt](detached_ptr<item>&& it) {
                    return pt.base->fill_with(std::move(it));
                });
                src->on_contents_changed();

                if (pt.ammo_remaining() != pt.ammo_capacity()) {
                    //~ 1$s vehicle name, 2$s tank name
                    who.add_msg_if_player(
                        m_good, _("You refill the %1$s's %2$s."), veh->name, pt.name());
                } else {
                    //~ 1$s vehicle name, 2$s tank name
                    who.add_msg_if_player(
                        m_good, _("You completely refill the %1$s's %2$s."), veh->name, pt.name());
                }

                if (!src->contents.empty()) {
                    who.add_msg_if_player(m_good, _("There's some left over!"));
                }

            } else if (pt.is_fuel_store()) {
                auto qty = !src->contents.empty() ? src->contents.front().charges : src->charges;
                pt.base->reload(who, *src, qty);

                //~ 1$s vehicle name, 2$s reactor name
                who.add_msg_if_player(
                    m_good, _("You refuel the %1$s's %2$s."), veh->name, pt.name());

            } else {
                debugmsg("vehicle part is not reloadable");
                break;
            }

            veh->invalidate_mass();
            break;
        }

        case 'o': {
            const inventory& inv = who.crafting_inventory();
            const auto reqs = vpinfo.removal_requirements();
            if (!reqs.can_make_with_inventory(inv, is_crafting_component)) {
                add_msg(m_info, _("You don't meet the requirements to remove the %s."),
                        vpinfo.name());
                break;
            }
            crafting::consume_requirements(who, reqs);

            who.invalidate_crafting_inventory();

            // This will be a list of all the items which arise from this removal.
            std::vector<detached_ptr<item>> resulting_items;

            // First we get all the contents of the part
            vehicle_stack contents = veh->get_items(vehicle_part);
            for (detached_ptr<item>& it : contents.clear()) {
                resulting_items.push_back(std::move(it));
            }

            // Power cables must remove parts from the target vehicle, too.
            if (veh->part_flag(vehicle_part, "POWER_TRANSFER")) {
                veh->remove_remote_part(vehicle_part);
            }
            if (veh->is_towing() || veh->is_towed()) {
                std::cout << "vehicle is towing/towed" << '\n';
                vehicle* other_veh =
                    veh->is_towing() ? veh->tow_data.get_towed() : veh->tow_data.get_towed_by();
                if (other_veh) {
                    std::cout << "other veh exists" << '\n';
                    other_veh->remove_part(
                        other_veh->part_with_feature(other_veh->get_tow_part(), "TOW_CABLE", true));
                    other_veh->tow_data.clear_towing();
                }
                veh->tow_data.clear_towing();
            }
            bool broken = veh->part(vehicle_part).is_broken();

            if (broken) {
                who.add_msg_if_player(
                    _("You remove the broken %1$s from the %2$s."), veh->part(vehicle_part).name(),
                    veh->name);
            } else {
                who.add_msg_if_player(
                    _("You remove the %1$s from the %2$s."), veh->part(vehicle_part).name(),
                    veh->name);
            }

            if (!broken) {
                resulting_items.push_back(veh->part(vehicle_part).properties_to_item());
                for (const auto& sk : vpinfo.install_skills) {
                    // removal is half as educational as installation
                    who.practice(sk.first, veh_utils::calc_xp_gain(vpinfo, sk.first, who) / 2);
                }

            } else {
                auto pieces = veh->part(vehicle_part).pieces_for_broken_part();
                resulting_items
                    .insert(resulting_items.end(), std::make_move_iterator(pieces.begin()),
                            std::make_move_iterator(pieces.end()));
            }

            if (veh->part_count() < 2) {
                who.add_msg_if_player(_("You completely dismantle the %s."), veh->name);
                who.activity->set_to_null();
                here.destroy_vehicle(veh);
                here.reset_vehicle_cache();
            } else {
                auto mount = veh->part(vehicle_part).mount;
                const auto& part_pos = veh->bub_part_location(vehicle_part);
                veh->remove_part(vehicle_part);
                // part_removal_cleanup calls refresh, so parts_at_relative is valid
                veh->part_removal_cleanup();
                if (veh->parts_at_relative(mount, true).empty()) {
                    get_map().clear_vehicle_point_from_cache(veh, part_pos);
                }
            }
            // This will be part of an NPC "job" where they need to clean up the acitivty items
            // afterwards
            if (who.is_npc()) {
                for (detached_ptr<item>& it : resulting_items) {
                    it->set_var("activity_var", who.name);
                }
            }
            // Finally, put all the results somewhere (we wanted to wait until this
            // point because we don't want to put them back into the vehicle part
            // that just got removed).
            put_into_vehicle_or_drop(who, item_drop_reason::deliberate, resulting_items);
            break;
        }
    }
    who.invalidate_crafting_inventory();
}
