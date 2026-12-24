#pragma once

#include "color.h"
#include "coordinates.h"
#include "input.h"
#include "inventory.h"
#include "player_activity_ptr.h"
#include "type_id.h"

#include <functional>
#include <map>
#include <string>
#include <vector>

class player;
class vpart_info;
struct requirement_data;

/** Represents possible return values from the cant_do function. */
enum task_reason {
    UNKNOWN_TASK = -1, // No such task
    CAN_DO,            // Task can be done
    INVALID_TARGET,    // No valid target i.e. can't "change tire" if no tire present
    LACK_TOOLS,        // Player doesn't have all the tools they need
    NOT_FREE,          // Part is attached to something else and can't be unmounted
    LACK_SKILL,        // Player doesn't have high enough mechanics skill
    MOVING_VEHICLE,    // vehicle is moving, no modifications allowed
    LOW_MORALE,        // Player has too low morale (for operations that require it)
    LOW_LIGHT,         // Player cannot see enough to work (for operations that require it)
    DOUBLE_STACK // Player cannot interact with a vehicle that is blocked off by another vehicle
};

class vehicle;
struct vehicle_part;
struct vehicle_preview_window;

namespace engine_client {
class screen_scope;
struct screen_view;
} // namespace engine_client

class veh_interact {
    using part_selector = std::function<bool(const vehicle_part& pt)>;

public:
    static auto run(vehicle& veh, tripoint_mnt_veh p) -> std::unique_ptr<player_activity>;

    /** Prompt for a part matching the selector function */
    static auto select_part(
        const vehicle& veh, const part_selector& sel, const std::string& title = std::string())
        -> vehicle_part&;

    static void complete_vehicle(Character& who);

private:
    veh_interact(vehicle& veh, tripoint_mnt_veh p = tripoint_mnt_veh::zero());
    ~veh_interact();

    item* target = nullptr;

    tripoint_mnt_veh vehicle_cursor = tripoint_mnt_veh::zero();
    tripoint_rel_ms stored_view_offset;
    const vpart_info* sel_vpart_info = nullptr;
    // Command currently being run by the player
    char sel_cmd = ' ';

    const vehicle_part* sel_vehicle_part = nullptr;

    int cpart = -1;
    std::unique_ptr<vehicle_preview_window> tile_preview;

    std::optional<std::string> title;
    std::optional<std::string> msg;

    int highlight_part = -1;

    struct install_info_t;
    std::unique_ptr<install_info_t> install_info;

    vehicle* veh;
    inventory crafting_inv;
    input_context main_context;

    /// The task whose part the player picks among the parts under the cursor: 'r' to repair, 'o'
    /// to remove; ' ' while none.
    char picking_cmd = ' ';
    /// Publishes the screen to clients for as long as it is open.
    std::unique_ptr<engine_client::screen_scope> client_screen;
    /// What a client reads of the screen: the vehicle, the parts under the cursor and what the
    /// open task picks from.
    auto client_view() -> engine_client::screen_view;

    /// The terrain or another vehicle keeps parts off the square under the cursor.
    bool cursor_obstructed = false;

    // maximum level of available lifting equipment (if any)
    int max_lift;
    // maximum level of available jacking equipment (if any)
    int max_jack;

    auto serialize_activity() -> std::unique_ptr<player_activity>;

    /** Format list of requirements returning true if all are met */
    auto format_reqs(
        std::string& msg, const requirement_data& reqs, const std::map<skill_id, int>& skills,
        int moves) const -> bool;

    auto part_at(tripoint_bub_ms d) -> int;
    void move_cursor(tripoint_rel_veh d);
    auto cant_do(char mode) -> task_reason;
    auto can_potentially_install(const vpart_info& vpart) -> bool;
    /** Move index (parameter pos) according to input action:
     * (up or down, single step or whole page).
     * @param pos index to change.
     * @param action input action (taken from input_context::handle_input)
     * @param size size of the list to scroll, used to wrap the cursor around.
     * @param header number of lines reserved for list header.
     * @return false if the action is not a move action, the index is not changed in this case.
     */
    auto move_in_list(int& pos, const std::string& action, int size, int header = 0) const -> bool;

    /**
     * @name Task handlers
     *
     * One function for each specific task
     * @warning presently functions may mutate local state
     * @param msg failure message to display (if any)
     */
    /*@{*/
    void do_install();
    void do_repair();
    void do_mend();
    void do_refill();
    void do_remove();
    void do_rename();
    void do_siphon();
    // Returns true if exiting the screen
    auto do_unload() -> bool;
    void do_change_shape();
    void do_assign_crew();
    void do_relabel();
    /*@}*/

    struct part_option {
        std::string key;
        vehicle_part* part = nullptr;
        /// Can the open task be run for this entry?
        char hotkey = '\0';
        /** Writes to message window when part is selected */
        std::function<void(const vehicle_part& pt)> message = {};
    };
    std::vector<part_option> overview_opts;
    using overview_enable_t = std::function<bool(const vehicle_part& pt)>;
    using overview_action_t = std::function<void(vehicle_part& pt)>;
    overview_enable_t overview_enable;
    overview_action_t overview_action;
    int overview_pos = -1;

    void calc_overview();
    /**
     * Display overview of parts, optionally with interactive selection of one part
     *
     * @param enable used to determine parts of interest. If \p action also present, these
                     parts are the ones that can be selected. Otherwise, these are the parts
                     that will be highlighted
     * @param action callback when part is selected.
     */
    void overview(const overview_enable_t& enable = {}, const overview_action_t& action = {});

    void count_durability();

    std::string total_durability_text;

    /** Returns the most damaged part's index, or -1 if they're all healthy. */
    auto get_most_damaged_part() const -> vehicle_part*;

    /** Returns the index of the part that needs repair the most.
     * This may not be mostDamagedPart since not all parts can be repaired
     * If there are no damaged parts this returns -1 */
    auto get_most_repariable_part() const -> vehicle_part*;

    // do_remove supporting operation, writes requirements to ui
    auto can_remove_part(int idx, const Character& who) -> bool;
    // do install support, writes requirements to ui
    auto update_part_requirements() -> bool;
    // true if trying to install foot crank with electric engines for example
    // writes failure to ui
    auto is_drive_conflict() -> bool;

    /* Vector of all vpart TYPES that can be mounted in the current square.
     * Can be converted to a vector<vpart_info>.
     * Updated whenever the cursor moves. */
    std::vector<const vpart_info*> can_mount;

    /* Maps part names to vparts representing different shapes of a part.
     * Used to slim down installable parts list. Only built once. */
    std::map<std::string, std::vector<const vpart_info*>> vpart_shapes;

    /* Vector of all wheel types. Used for changing wheels, so it only needs
     * to be built once. */
    std::vector<const vpart_info*> wheel_types;

    /* Vector of vparts in the current square that can be repaired. Strictly a
     * subset of parts_here.
     * Can probably be removed entirely, otherwise is a vector<vehicle_part>.
     * Updated whenever parts_here is updated.
     */
    std::vector<int> need_repair;

    /* Vector of all vparts that exist on the vehicle in the current square.
     * Can be converted to a vector<vehicle_part>.
     * Updated whenever the cursor moves. */
    std::vector<int> parts_here;

    /* Refers to the wheel (if any) in the currently selected square. */
    struct vehicle_part* wheel;

    /* called by exec() */
    void cache_tool_availability();
    void do_main_loop();

    void cache_tool_availability_update_lifting(const tripoint_bub_ms& world_cursor_pos);

    /** Returns true if the vehicle has a jack powerful enough to lift itself installed */
    auto can_self_jack() -> bool;
};
