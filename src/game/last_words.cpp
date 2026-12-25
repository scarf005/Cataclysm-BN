#include "game/last_words.h"

#include "string_input_popup.h"
#include "translations.h"
#include "utils/string_formatter.h"

auto query_last_words(const life_end& life) -> std::string {
    const auto minutes = to_minutes<int>(life.survived) % 60;
    const auto hours = to_hours<int>(life.survived) % 24;
    const auto days = to_days<int>(life.survived);
    const auto survived =
        days > 0    ? string_format("%dd %dh %dm", days, hours, minutes)
        : hours > 0 ? string_format("%dh %dm", hours, minutes)
                    : string_format("%dm", minutes);
    return string_input_popup()
        .title(_("Last Words:"))
        .description(string_format(
            "%s %s\n%s %s\n%s %d", _("In memory of:"), life.name, _("Survived:"), survived,
            _("Kills:"), life.kills))
        .max_length(37)
        .query_string();
}
