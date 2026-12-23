#include "event/records.h"

#include "avatar.h"
#include "bionics.h"
#include "calendar.h"
#include "character_martial_arts.h"
#include "debug.h"
#include "effect.h"
#include "engine_client/calculation.h"
#include "engine_client/engine_client_panels.h"
#include "engine_client/server_screen.h"
#include "event/event.h"
#include "event/event_bus.h"
#include "event/kill_tracker.h"
#include "event/record_texts.h"
#include "filesystem.h"
#include "game.h"
#include "game/bodypart.h"
#include "game/mission.h"
#include "get_version.h"
#include "inventory.h"
#include "item.h"
#include "item_contents.h"
#include "json.h"
#include "magic/magic.h"
#include "map/mapdata.h"
#include "martialarts.h"
#include "mcp/mcp_session.h"
#include "messages.h"
#include "monstergenerator.h"
#include "mtype.h"
#include "mutation.h"
#include "output.h"
#include "overmap/omdata.h"
#include "overmap/overmap_ui.h"
#include "overmap/overmapbuffer.h"
#include "popup.h"
#include "profession.h"
#include "skill.h"
#include "translations.h"
#include "type_id.h"
#include "units.h"
#include "utils/cata_variant.h"
#include "utils/enum_conversions.h"
#include "utils/path_info.h"
#include "world.h"
#include "worldfactory.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <nlohmann/json.hpp>
#include <ranges>
#include <set>
#include <sstream>
#include <utility>

namespace records {
using nlohmann::json;

namespace {

/// Sent at the latest with this many entries, whatever the turn. A long sleep must not make a
/// request that the channel refuses.
constexpr auto longest_batch = std::size_t{1000};

/// The traits that change how the memorial log tells of a kill.
const auto killer_traits =
    std::array{trait_id("CANNIBAL"), trait_id("PSYCHOPATH"), trait_id("SAPIOVORE")};

struct state {
    std::vector<json> definitions;
    /// exp-server has the definitions and named the skills that achievements ask for.
    bool is_defined = false;
    std::vector<skill_id> skills;

    /// What the next session starts from, and what the last save got.
    pieces saved;
    /// The file in the save folder that each piece came from.
    std::map<std::string, std::string> files = {};
    json kills = json::object();
    /// 0 while exp-server has nothing of this game.
    std::uint64_t session = 0;
    std::uint64_t step = 0;
    json entries = json::array();
    /// The character as the last entry left it.
    json who;
};

auto current() -> state& {
    static auto own = state{};
    return own;
}

/// A unit test may run without exp-server. Then nothing is remembered.
auto has_server() -> bool { return !test_mode || calculation::configured_server().port != 0; }

template <typename T> auto json_of(const T& value) -> json {
    auto out = std::ostringstream{};
    auto writer = JsonOut(out);
    writer.write(value);
    return json::parse(out.str());
}

/// BN's reader takes comments and line breaks in strings, which a strict one refuses.
auto read(JsonIn& in) -> json {
    if (in.test_object()) {
        auto result = json::object();
        in.start_object();
        while (!in.end_object()) {
            const auto name = in.get_member_name();
            result[name] = read(in);
        }
        return result;
    }
    if (in.test_array()) {
        auto result = json::array();
        in.start_array();
        while (!in.end_array()) { result.push_back(read(in)); }
        return result;
    }
    if (in.test_string()) { return in.get_string(); }
    if (in.test_bool()) { return in.get_bool(); }
    if (in.test_null()) {
        in.skip_null();
        return nullptr;
    }
    const auto number = in.get_float();
    const auto whole = static_cast<std::int64_t>(number);
    return static_cast<double>(whole) == number ? json(whole) : json(number);
}

template <typename Ids> auto ids_of(Ids&& ids) -> std::vector<std::string> {
    return ids | std::views::transform([](const auto& id) { return id.str(); })
         | std::ranges::to<std::vector>();
}

auto facts() -> json {
    auto events = json::object();
    for (auto at = 0; at < static_cast<int>(event_type::num_event_types); ++at) {
        const auto type = static_cast<event_type>(at);
        auto& fields = events[io::enum_to_string(type)] = json::object();
        for (const auto& [name, kind] : cata::event::get_fields(type)) {
            fields[name] = io::enum_to_string(kind);
        }
    }
    auto terrains = json::object();
    for (const auto& it : ter_t::get_all()) { terrains[it.id.str()] = it.get_flags(); }
    auto monsters = json::object();
    for (const auto& it : MonsterGenerator::generator().get_all_mtypes()) {
        monsters[it.id.str()] =
            {{"species", ids_of(it.species)},
             {"human", it.has_flag(MF_HUMAN)},
             {"difficulty", it.difficulty}};
    }
    auto effects = json::object();
    for (const auto& it : effect_type::get_all()) {
        const auto lines = std::pair{it.get_apply_memorial_log(), it.get_remove_memorial_log()};
        if (lines != std::pair{std::string{}, std::string{}}) { effects[it.id.str()] = lines; }
    }
    auto categories = json::object();
    for (const auto& [id, it] : mutation_category_trait::get_all()) {
        categories[id.str()] = it.memorial_message();
    }
    const auto skills = Skill::skills | std::views::transform(&Skill::ident);
    return {{"events", std::move(events)},         {"terrains", std::move(terrains)},
            {"monsters", std::move(monsters)},     {"effects", std::move(effects)},
            {"categories", std::move(categories)}, {"skills", ids_of(skills)}};
}

/// Returns what is wrong with the definitions.
auto define() -> std::vector<std::string> {
    auto& own = current();
    auto input = facts();
    input["opening"] = calculation::opening();
    input["records"] = own.definitions;
    auto warnings = std::vector<std::string>{};
    calculation::demand("records.define/1", input, [&](const json& answer) {
        warnings = answer.at("warnings");
        own.skills.clear();
        for (const auto& id : answer.at("skills")) {
            own.skills.emplace_back(id.get<std::string>());
        }
    });
    own.is_defined = true;
    own.session = 0;
    return warnings;
}

auto person() -> json {
    const auto& u = get_avatar();
    auto skills = json::object();
    for (const auto& id : current().skills) { skills[id.str()] = u.get_skill_level(id); }
    return {
        {"id", std::to_string(u.getID().get_value())},
        {"name", u.name},
        {"male", u.male},
        {"traits",
         ids_of(
             killer_traits | std::views::filter([&](const auto& id) { return u.has_trait(id); }))},
        {"skills", std::move(skills)}};
}

/// Where the character is. An event must not generate the overmap that it happens on.
auto place() -> std::string {
    const auto& u = get_avatar();
    return get_overmapbuffer(u.get_dimension()).ter_existing(u.abs_omt_pos())->get_name();
}

/// The character may be another one than before, for example after taking over a follower.
auto note_person() -> void {
    auto& own = current();
    if (!own.is_defined) { define(); }
    if (auto now = person(); now != own.who) {
        own.entries.push_back({{"avatar", now}});
        own.who = std::move(now);
    }
}

auto is_utf8(const std::string& text) -> bool {
    const auto marked = json(text).dump(-1, ' ', false, json::error_handler_t::replace);
    return marked == json(text).dump(-1, ' ', false, json::error_handler_t::ignore);
}

/// The next save writes over a piece that could not be read whole, so the world keeps the original.
auto report_damaged(const std::set<std::string>& damaged) -> void {
    if (damaged.empty()) { return; }
    auto files = std::set<std::string>{};
    for (const auto& piece : damaged) {
        const auto found = current().files.find(piece);
        if (found != current().files.end()) { files.insert(found->second); }
    }
    auto names = std::string{};
    for (const auto& file : files) {
        g->get_active_world()->keep_unreadable(file);
        names += "\n" + file;
    }
    debugmsg(
        "Part of this character's statistics, memorial log or diary could not be read.  The next save "
        "keeps the original of each file, with the ending .unreadable:%s",
        names);
}

auto open() -> void {
    auto& own = current();
    if (own.session != 0) { return; }
    const auto input = json{
        {"opening", calculation::opening()},
        {"stats", own.saved.stats},
        {"achievements", own.saved.achievements},
        {"log", own.saved.log},
        {"lines", own.saved.lines},
        {"diary", own.saved.diary},
        {"kills", own.kills},
        {"cataclysm", to_turn<int>(calendar::start_of_cataclysm)},
        {"start", to_turn<int>(calendar::start_of_game)},
        {"avatar", own.who}};
    // The request marks bytes that are not UTF-8.
    auto damaged = std::set<std::string>{};
    for (const auto piece : {"stats", "achievements", "log", "lines", "diary"}) {
        if (!is_utf8(input.at(piece).get<std::string>())) { damaged.insert(piece); }
    }
    calculation::demand("records.open/1", input, [&](const json& answer) {
        own.session = answer.at("session");
        own.step = 0;
        damaged.merge(answer.at("damaged").get<std::set<std::string>>());
    });
    report_damaged(damaged);
}

auto note(json entry) -> void {
    if (!has_server()) { return; }
    auto& own = current();
    note_person();
    own.entries.push_back(std::move(entry));
    if (own.entries.size() >= longest_batch) { flush(); }
}

/// One numbered request. exp-server applies it once, also if the connection breaks.
auto ask(const std::string& name, json input, const std::function<auto(const json&)->void>& decode)
    -> void {
    auto& own = current();
    input["session"] = own.session;
    input["step"] = ++own.step;
    calculation::demand(name, input, decode);
}

class collector: public event_subscriber {
public:
    void notify(const cata::event& e) override {
        auto data = json::object();
        for (const auto& [field, value] : e.data()) {
            data[field] = {io::enum_to_string(value.type()), value.get_string()};
        }
        note({{"event", io::enum_to_string(e.type())},
              {"turn", to_turn<int>(e.time())},
              {"place", place()},
              {"data", std::move(data)}});
    }
};

/// Show a screen of exp-server. Returns its result; nothing without one.
auto show(const std::string& family, const json& input) -> json {
    auto result = server_screen::run(family, input);
    if (!result) {
        popup(_("This screen cannot be shown: %s"), result.error());
        return json::object();
    }
    return *result;
}

/// Every mission that still exists; a page may name others.
auto missions() -> std::vector<int> { return mission::to_uid_vector(mission::get_all_active()); }

/// What a page of the diary says of the character, without the kills.
auto page() -> json {
    const auto& u = get_avatar();
    auto spells = json::object();
    for (const auto* spell : u.magic->get_spells()) {
        spells[spell->id().str()] = spell->get_level();
    }
    auto skills = json::object();
    for (const auto& skill : Skill::skills) {
        skills[skill.ident().str()] = u.get_skill_level_object(skill.ident()).level();
    }
    return {
        {"turn", to_turn<int>(calendar::turn)},
        {"overmap_position_str", overmap_ui::fmt_omt_coords(u.abs_omt_pos())},
        {"completed", mission::to_uid_vector(u.get_completed_missions())},
        {"active", mission::to_uid_vector(u.get_active_missions())},
        {"failed", mission::to_uid_vector(u.get_failed_missions())},
        {"male", u.male},
        {"str", u.get_str_base()},
        {"dex", u.get_dex_base()},
        {"int", u.get_int_base()},
        {"per", u.get_per_base()},
        {"traits", ids_of(u.get_mutations(false))},
        {"bionics", ids_of(u.get_bionics())},
        {"spells", std::move(spells)},
        {"skill_levels", std::move(skills)},
        {"martial_arts", ids_of(u.martial_arts_data->get_known_styles())},
        {"max_power_level", json_of(u.get_max_power_level())}};
}

auto export_diary(const std::string& folder) -> void {
    calculation::demand("diary.export/1", {{"missions", missions()}}, [&](const json& answer) {
        const auto path = folder + "/" + answer.at("owner").get<std::string>() + "s_diary.md";
        const auto text = text_of(answer.at("text"));
        write_to_file(path, [&](std::ostream& file) { file << text; }, _("diary data"));
    });
}

auto item_facts(const item& it, const std::size_t count) -> json {
    auto charges = it.charges;
    if (charges <= 0 && it.contents.num_item_stacks() == 1) {
        charges = it.contents.front().charges;
    }
    return {{"key", std::string(1, it.invlet)},
            {"name", it.tname(static_cast<unsigned>(count), false)},
            {"count", count},
            {"charges", charges}};
}

/// The kills by symbol and name. Monsters that look and read the same count as one.
auto kill_facts() -> json {
    auto counts = std::map<std::pair<std::string, std::string>, int>{};
    for (const auto& type : MonsterGenerator::generator().get_all_mtypes()) {
        if (const auto count = g->get_kill_tracker().kill_count(type.id); count > 0) {
            counts[{type.nname(), type.sym}] += count;
        }
    }
    auto result = json::array();
    for (const auto& [monster, count] : counts) {
        result.push_back({monster.second, count, monster.first});
    }
    return result;
}

auto life(const std::string& epitaph) -> json {
    auto& u = get_avatar();
    auto hp = json::array();
    for (const auto* const part : {"head", "torso", "arm_l", "arm_r", "leg_l", "leg_r"}) {
        const auto id = bodypart_id(part);
        hp.push_back({u.get_part_hp_cur(id), u.get_part_hp_max(id)});
    }
    auto skills = json::array();
    for (const auto& [id, level] : u.get_all_skills()) {
        skills.push_back({id.str(), level.level(), level.exercise()});
    }
    auto worn = json::array();
    for (const auto* const it : u.worn) { worn.push_back(item_facts(*it, 1)); }
    u.inv_restack();
    auto carried = json::array();
    for (const auto* const stack : u.inv_const_slice()) {
        carried.push_back(item_facts(*stack->front(), stack->size()));
    }
    const auto has_profession = u.prof != profession::generic();
    return {
        {"version", getVersionString()},
        {"name", u.name},
        {"male", u.male},
        {"turn", to_turn<int>(calendar::turn)},
        {"epitaph", epitaph},
        {"profession",
         has_profession ? json(u.prof->gender_appropriate_name(u.male)) : json(nullptr)},
        {"place",
         get_overmapbuffer(u.get_dimension()).get_description_at(tripoint_abs_sm(u.abs_sm_pos()))},
        {"cash", format_money(u.cash)},
        {"hp", std::move(hp)},
        {"stats", {u.str_cur, u.dex_cur, u.int_cur, u.per_cur}},
        {"base_stats", {u.str_max, u.dex_max, u.int_max, u.per_max}},
        {"messages", Messages::recent_messages(20)},
        {"kills", kill_facts()},
        {"skills", std::move(skills)},
        {"traits", ids_of(u.get_mutations())},
        {"pain", u.get_perceived_pain()},
        {"bionics", ids_of(u.get_bionics())},
        {"power",
         {units::to_kilojoule(u.get_power_level()), units::to_kilojoule(u.get_max_power_level())}},
        {"weapon", item_facts(u.primary_weapon(), 1)},
        {"worn", std::move(worn)},
        {"inventory", std::move(carried)}};
}

} // namespace

auto subscriber() -> event_subscriber& {
    static auto own = collector{};
    return own;
}

auto load_definition(const JsonObject& definition) -> void {
    auto text = std::istringstream(definition.str());
    auto reader = JsonIn(text);
    current().definitions.push_back(read(reader));
    current().is_defined = false;
}

auto reset_definitions() -> void {
    current().definitions.clear();
    current().is_defined = false;
}

auto check_definitions() -> void {
    if (!has_server()) { return; }
    for (const auto& warning : define()) { debugmsg("%s", warning); }
}

auto clear() -> void {
    g->events().take_held();
    auto& own = current();
    own.saved = {};
    own.files.clear();
    own.kills = json::object();
    own.who = nullptr;
    own.session = 0;
    own.entries = json::array();
}

auto load(const JsonObject& save) -> void {
    clear();
    auto& own = current();
    const auto text_of_member = [&](const std::string& name) {
        auto text = save.get_object(name).str();
        // It ends with the comma if another member follows.
        text.erase(text.rfind('}') + 1);
        return text;
    };
    if (save.has_object("stats_tracker")) { own.saved.stats = text_of_member("stats_tracker"); }
    // Without this member the achievements would wait for the start of a game that began long ago.
    own.saved.achievements =
        save.has_object("achievements_tracker") ? text_of_member("achievements_tracker") : "{}";
    own.kills = json_of(g->get_kill_tracker());
}

auto load_files(const pieces& files, std::map<std::string, std::string> names) -> void {
    auto& saved = current().saved;
    current().files = std::move(names);
    saved.log = files.log;
    saved.lines = files.lines;
    saved.diary = files.diary;
}

auto save() -> const pieces& {
    auto& own = current();
    if (!has_server()) { return own.saved; }
    flush();
    ask("records.save/1", json::object(), [&](const json& answer) {
        own.saved =
            {.stats = answer.at("stats"),
             .achievements = answer.at("achievements"),
             .log = text_of(answer.at("log")),
             .lines = answer.at("lines"),
             .diary = answer.at("diary")};
    });
    return own.saved;
}

auto saved() -> const pieces& { return current().saved; }

auto write(JsonOut& save) -> void {
    const auto& own = records::save();
    for (const auto& [member, text] :
         {std::pair{"stats_tracker", &own.stats},
          std::pair{"achievements_tracker", &own.achievements}}) {
        if (text->empty()) { continue; }
        save.member(member);
        *save.get_stream() << *text;
        save.set_need_separator();
    }
}

auto remember(const std::string& sentence, const std::vector<std::string>& args) -> void {
    note({{"turn", to_turn<int>(calendar::turn)},
          {"place", place()},
          {"what", {{"say", sentence}, {"args", args}}}});
}

auto remember_text(const std::string& male, const std::string& female) -> void {
    note({{"turn", to_turn<int>(calendar::turn)},
          {"place", place()},
          {"what", get_avatar().male ? male : female}});
}

auto flush() -> void {
    for (const auto& event : g->events().take_held()) { g->events().send(event); }
    if (!has_server()) { return; }
    auto& own = current();
    note_person();
    open();
    if (own.entries.empty()) { return; }
    const auto entries = std::exchange(own.entries, json::array());
    ask("records.events/1", {{"entries", entries}}, [](const json& answer) {
        for (const auto& name : answer.at("reached")) {
            get_avatar().add_msg_if_player(
                m_good, _("You completed the achievement \"%s\"."), text_of(name));
        }
    });
}

auto scores_input() -> json {
    flush();
    return {{"turn", to_turn<int>(calendar::turn)},
            {"kills", g->get_kill_tracker().get_kills_text()}};
}

auto show_scores() -> void { show("scores", scores_input()); }

auto show_kills(const kill_tracker& kills) -> void {
    namespace ec = engine_client;
    bn::mcp::open_panel(ec::serialize_screen_view(
        {.screen_id = "panel:kills",
         .kind = "kills",
         .role = "screen",
         .title = _("Kills"),
         .root = ec::component{
             .id = "kills:text", .body = ec::text_body{.markup = kills.get_kills_text()}}}));
}

auto diary_input() -> json {
    flush();
    return {{"page", page()}, {"missions", missions()}};
}

auto export_current_diary() -> void {
    const auto* const world = g->get_active_world();
    export_diary(world ? world->info->folder_path() : PATH_INFO::savedir());
}

auto show_diary() -> void {
    auto input = diary_input();
    while (true) {
        const auto result = show("diary", input);
        if (!result.value("export", false)) { return; }
        export_current_diary();
        input["selected"] = result.at("selected");
    }
}

auto close_diary() -> void {
    if (!has_server()) { return; }
    flush();
    if (query_yn(_("Open your diary for the last time?"))) { show_diary(); }
    // The memorial file, which makes the folder, comes later.
    assure_dir_exist(PATH_INFO::memorialdir());
    export_diary(PATH_INFO::memorialdir());
}

auto memorial(const std::string& epitaph) -> std::string {
    if (!has_server()) { return {}; }
    flush();
    auto text = std::string{};
    calculation::demand("records.memorial/1", life(epitaph), [&](const json& answer) {
        text = text_of(answer.at("text"));
    });
    return text;
}

} // namespace records
