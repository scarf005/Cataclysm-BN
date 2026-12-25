#include "utils/unread_files.h"

#include "engine_client/protocol_engine.h"
#include "filesystem.h"
#include "fstream_utils.h"
#include "json.h"
#include "output.h"
#include "translations.h"
#include "utils/file_access.h"
#include "utils/string_formatter.h"

#include <iostream>
#include <iterator>
#include <mutex>
#include <ranges>
#include <set>
#include <stdexcept>

namespace {

auto noted = std::set<std::string>{};
auto noted_lock = std::mutex{};

auto free_place_beside(const std::string& path) -> std::string {
    auto copy = path + ".unreadable";
    for (auto number = 2; file_exist(copy); ++number) {
        copy = path + ".unreadable." + std::to_string(number);
    }
    return copy;
}

} // namespace

auto note_unread_file(const std::string& path) -> void {
    const auto lock = std::lock_guard(noted_lock);
    noted.insert(path);
}

auto forget_unread_file(const std::string& path) -> void {
    const auto lock = std::lock_guard(noted_lock);
    noted.erase(path);
}

auto is_unread_file(const std::string& path) -> bool {
    const auto lock = std::lock_guard(noted_lock);
    return noted.contains(path);
}

auto keep_unread_file(const std::string& path) -> void {
    if (!is_unread_file(path)) { return; }
    // An empty file has nothing to keep.
    if (const auto text = file_exist(path) ? whole_file(path) : std::string{}; !text.empty()) {
        write_to_file(free_place_beside(path), [&](std::ostream& out) { out << text; });
    }
    forget_unread_file(path);
}

auto set_aside_damaged_file(const std::string& path) -> std::optional<std::string> {
    note_unread_file(path);
    const auto place = free_place_beside(path);
    try {
        // An empty file has nothing to keep.
        if (whole_file(path).empty() || !rename_file(path, place)) { return std::nullopt; }
    } catch (const std::exception&) { return std::nullopt; }
    forget_unread_file(path);
    return place;
}

auto check_read_to_end(std::istream& in, const std::string& path) -> void {
    const auto place = [&] {
        return in.rdbuf()->pubseekoff(0, std::ios_base::cur, std::ios_base::in);
    };
    // An object that ends the text leaves the stream failed, and then the place says nothing.
    const auto is_known = !in.fail();
    const auto stopped = place();
    in.clear();
    in.seekg(0);
    auto json = JsonIn(in, path);
    json.skip_value();
    const auto end = place();
    in.clear();
    if (!is_known || stopped >= end) { return; }
    in.seekg(stopped);
    auto rest = std::string(static_cast<size_t>(end - stopped), ' ');
    in.read(rest.data(), static_cast<std::streamsize>(rest.size()));
    // A reader can stop before the end of a list that it knows the length of.
    if (rest.find_first_not_of(" \t\r\n]}") == std::string::npos) { return; }
    in.clear();
    in.seekg(stopped);
    json.error("this is not what the game expects here");
}

auto tell_why_not_loaded(const std::string& reason, const std::vector<std::string>& files) -> void {
    if (protocol_engine()) { std::cerr << reason_for_server(reason, files) << std::endl; }
    popup("%s", reason);
}

auto reason_for_server(const std::string& reason, const std::vector<std::string>& files)
    -> std::string {
    if (files.empty()) { return reason; }
    constexpr auto shown = std::size_t{6};
    auto text = reason + "\n" + _("The game is not loaded because of:");
    for (const auto& file : files | std::views::take(shown)) { text += "\n" + file; }
    if (files.size() > shown) { text += string_format(_("\nand %d more"), files.size() - shown); }
    return text;
}

auto whole_file(const std::string& path) -> std::string {
    auto file = std::move(cata_ifstream().mode(cata_ios_mode::binary).open(long_path(path)));
    if (!file.is_open()) { throw std::runtime_error(_("the file that is there cannot be read")); }
    // An iterator throws at an error of the system, which copying the buffer takes for the end.
    return std::string(std::istreambuf_iterator<char>(*file), {});
}
