#include "utils/file_name_limit.h"

#include "catacharset.h"
#include "output.h"
#include "translations.h"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <ranges>
#include <string_view>
#include <vector>

#if !defined(_WIN32)
#    include <unistd.h>
#endif

namespace file_name_limit {
namespace {

/// What write_to_file() writes first, with the longest process ID.
constexpr auto growing = std::string_view{".4294967295.temp"};
/// The longest ending of a file of a character. It is longer than ".sqlite3-journal", and than
/// what "_diary" and ".json" add to the name.
constexpr auto longest_ending = std::string_view{".zones.json"};
constexpr auto memorial_ending = std::string_view{"~-2000-01-01-00-00-00"};
/// The longest name of a new character in bytes: 32 letters of Korean, or 96 of English. It is the
/// same on every system, because players carry their saves to others. It fits where Windows has
/// the least room for it. The 259 units of a path are 44 for `C:/Users/<20
/// letters>/AppData/Local/`, 26 for `Cataclysm-exp/compat/save/` and 33 for the longest name of a
/// world that can be typed. Of the 156 that remain, the endings above take 27, the `#` takes 1 and
/// the name in base64 128.
constexpr auto longest_character = size_t{96};
/// The room that a folder of a world leaves for a character with that name.
constexpr auto inside_world = size_t{1} + 1 + 128 + longest_ending.size() + growing.size();

auto length(const std::string_view text, const bool utf16) -> size_t {
    if (!utf16) { return text.size(); }
    // One unit for each letter, and two for those of four bytes.
    return std::ranges::fold_left(text, size_t{0}, [](const size_t sum, const unsigned char byte) {
        return sum + ((byte & 0xC0) != 0x80) + (byte >= 0xF0);
    });
}

auto fits(const std::string& path, const place& at) -> bool {
    return length(path, at.utf16) <= at.path
        && std::ranges::all_of(path | std::views::split('/'), [&](const auto& part) {
               return length(std::string_view(part), at.utf16) <= at.name;
           });
}

auto fitting(std::string name, const std::function<auto(const std::string&)->bool>& all_fit)
    -> std::string {
    while (!name.empty() && !all_fit(name)) {
        const auto start =
            std::ranges::find_if(name | std::views::reverse, [](const unsigned char byte) {
                return (byte & 0xC0) != 0x80;
            });
        name.erase(start == name.rend() ? name.begin() : std::prev(start.base()), name.end());
    }
    return name;
}

auto character_file(const std::string& name) -> std::string {
    return base64_encode(name).append(longest_ending);
}

} // namespace

auto on_disk(const std::string& folder) -> place {
    const auto text = std::u8string(folder.begin(), folder.end());
    const auto whole = std::filesystem::absolute(std::filesystem::path(text)).generic_u8string();
    auto at = place{.folder = std::string(whole.begin(), whole.end()), .name = 255, .path = 4095};
    if (!at.folder.ends_with('/')) { at.folder += '/'; }
#if defined(_WIN32)
    at.path = 259;
    at.utf16 = true;
#else
    // An encrypted folder can take less, and others say that they take more than Linux does.
    if (const auto name = pathconf(at.folder.c_str(), _PC_NAME_MAX); name > 0) {
        at.name = std::min(at.name, static_cast<size_t>(name));
    }
#endif
    return at;
}

auto fitting_character(const std::string& name, const place& world) -> std::string {
    return fitting(name, [&](const std::string& start) {
        return start.size() <= longest_character
            && fits(world.folder + character_file(start) + std::string(growing), world);
    });
}

auto fitting_world(const std::string& name, const place& saves) -> std::string {
    auto with_files = saves;
    with_files.path -= inside_world;
    return fitting(name, [&](const std::string& start) {
        return fits(with_files.folder + start, with_files);
    });
}

auto fitting_template(const std::string& name, const place& templates) -> std::string {
    return fitting(name, [&](const std::string& start) {
        return fits(templates.folder + start + ".template" + std::string(growing), templates);
    });
}

auto fitting_memorial(const std::string& name, const memorial& at) -> std::string {
    // The files are only moved there, and their database is closed, so they do not grow.
    const auto grave_fits = [&](const std::string& start) {
        return fits(
            at.graveyard.folder + start + std::string(memorial_ending) + "/"
                + character_file(at.save_id),
            at.graveyard);
    };
    // The save of an older version can be too long for this. A shorter memorial would not help
    // then.
    const auto has_grave = grave_fits("");
    return fitting(name, [&](const std::string& start) {
        const auto file = start + std::string(memorial_ending) + ".txt" + std::string(growing);
        return fits(at.memorials.folder + file, at.memorials) && (!has_grave || grave_fits(start));
    });
}

auto accepted(const std::string& name, const std::string& fitting) -> bool {
    if (fitting == name) { return true; }
    popup(_("This name is too long for the name of a file:\n%1$s\n\nThis much of it fits:\n%2$s"),
          name, fitting);
    return false;
}

auto character_accepted(const std::string& name, const std::string& world) -> bool {
    // base64_encode() leaves such a name as it is, and the menu can decode it to another one.
    if (name.starts_with('#')) {
        popup(
            _("The name of a character cannot start with #, because the names of save files do:\n%s"),
            name);
        return false;
    }
    return accepted(name, fitting_character(name, on_disk(world)));
}

} // namespace file_name_limit
