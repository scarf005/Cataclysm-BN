#include "string_to_double.h"

#include <charconv>
#include <system_error>
#if !defined(__cpp_lib_to_chars)
#    include <locale>
#    include <sstream>
#endif

namespace string_utils {

auto string_to_double(const std::string& value) -> std::optional<double> {
    auto parsed = 0.0;
#if defined(__cpp_lib_to_chars)
    const auto* last = value.data() + value.size();
    const auto result = std::from_chars(value.data(), last, parsed);
    if (result.ec != std::errc() || result.ptr != last) { return std::nullopt; }
#else
    // Android's library has std::from_chars only for whole numbers. The stream would also take
    // spaces, a leading plus sign and hexadecimal numbers.
    if (value.empty() || value.front() == '+'
        || value.find_first_not_of("0123456789.eE+-") != std::string::npos) {
        return std::nullopt;
    }
    auto stream = std::istringstream(value);
    stream.imbue(std::locale::classic());
    if (!(stream >> parsed) || stream.peek() != std::istringstream::traits_type::eof()) {
        return std::nullopt;
    }
#endif
    return parsed;
}

} // namespace string_utils
