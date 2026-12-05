#include "json_index.h"

#include "json.h"
#include "memory_stream.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <simdjson/simdjson.h>
#include <span>
#include <stdexcept>
#include <string>
#include <yyjson/yyjson.h>

auto json_file_index::find(const int start) const -> const json_indexed_object* {
    const auto iter = std::ranges::lower_bound(objects, start, {}, &json_indexed_object::start);
    return iter != objects.end() && iter->start == start && iter->indexed ? &*iter : nullptr;
}

namespace {

/// An object being read: its slot in json_file_index::objects and where its members start in
/// index_builder::pending.
struct open_object {
    size_t slot;
    size_t mark;
};

/// Collects objects in document order. Members of the objects being read wait on a stack,
/// so that each object's table lands in one run of the file's array without a vector of its own.
struct index_builder {
    json_file_index out;
    std::vector<json_member_position> pending;

    /// Starts the object whose '{' is at `start`.
    auto open(const size_t start) -> open_object {
        out.objects.push_back({.start = static_cast<int>(start)});
        return {.slot = out.objects.size() - 1, .mark = pending.size()};
    }
    /// Ends `opened`, whose '}' is at `close`.
    auto close(const open_object opened, const size_t close, const bool indexable) -> void {
        const auto mark = opened.mark;
        auto members = std::span(pending).subspan(mark);
        std::ranges::sort(members, {}, &json_member_position::name);
        auto& object = out.objects[opened.slot];
        object.close = static_cast<int>(close);
        object.indexed =
            indexable
            && std::ranges::adjacent_find(members, {}, &json_member_position::name) == members.end();
        if (object.indexed) {
            object.first = static_cast<uint32_t>(out.members.size());
            object.count = static_cast<uint32_t>(members.size());
            std::ranges::move(members, std::back_inserter(out.members));
        }
        pending.erase(pending.begin() + static_cast<std::ptrdiff_t>(mark), pending.end());
    }
};

auto is_space(const char ch) -> bool { return ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r'; }

auto skip_space(const std::string_view text, size_t pos) -> size_t {
    while (pos < text.size() && is_space(text[pos])) { ++pos; }
    return pos;
}

auto expect(const std::string_view text, const size_t pos, const char ch) -> size_t {
    if (pos >= text.size() || text[pos] != ch) { throw std::runtime_error("unexpected text"); }
    return pos;
}

/// Offset of the closing quote of the string whose content starts at `content`.
auto string_close(const std::string_view text, const size_t content) -> size_t {
    for (auto pos = content; pos < text.size(); ++pos) {
        if (text[pos] == '\\') {
            ++pos;
        } else if (text[pos] == '"') {
            return pos;
        }
    }
    throw std::runtime_error("unterminated string");
}

// ---- BN's own scanner ----

auto scan_value(JsonIn& jsin, index_builder& b) -> void {
    jsin.eat_whitespace();
    const auto ch = jsin.peek();
    if (ch == '{') {
        const auto opened = b.open(static_cast<size_t>(jsin.tell()));
        jsin.start_object();
        while (true) {
            jsin.eat_whitespace();
            if (jsin.peek() == '}') {
                b.close(opened, static_cast<size_t>(jsin.tell()), true);
                jsin.end_object();
                return;
            }
            auto name = jsin.get_member_name();
            b.pending.push_back({.name = std::move(name), .offset = jsin.tell()});
            scan_value(jsin, b);
        }
    } else if (ch == '[') {
        jsin.start_array();
        while (!jsin.end_array()) { scan_value(jsin, b); }
    } else {
        jsin.skip_value();
    }
}

auto build_scan(const std::string_view text) -> json_file_index {
    auto stream = memory_istream(std::string(text));
    auto jsin = JsonIn(stream);
    auto b = index_builder{};
    scan_value(jsin, b);
    return std::move(b.out);
}

// ---- yyjson ----

/// yyjson keeps no value positions. Read in place with numbers as raw text, its strings and
/// numbers point into the buffer; this walks the original text along the DOM and finds the
/// brackets, colons and literals between them.
struct yy_walker {
    std::string_view text;
    const char* base;
    index_builder& b;

    auto value(yyjson_val* v, size_t pos) -> size_t {
        switch (yyjson_get_type(v)) {
            case YYJSON_TYPE_OBJ: {
                expect(text, pos, '{');
                const auto opened = b.open(pos);
                auto indexable = true;
                pos = skip_space(text, pos + 1);
                auto iter = yyjson_obj_iter_with(v);
                while (auto* key = yyjson_obj_iter_next(&iter)) {
                    const auto content = static_cast<size_t>(yyjson_get_str(key) - base);
                    const auto len = yyjson_get_len(key);
                    if (content != expect(text, pos, '"') + 1) {
                        throw std::runtime_error("key position");
                    }
                    const auto close = string_close(text, content);
                    // An escaped key would need BN's unescaping; leave that object to JsonObject.
                    indexable = indexable && close - content == len;
                    const auto colon = expect(text, skip_space(text, close + 1), ':');
                    b.pending.push_back(
                        {.name = std::string(yyjson_get_str(key), len),
                         .offset = static_cast<int>(colon + 1)});
                    pos = skip_space(
                        text, value(yyjson_obj_iter_get_val(key), skip_space(text, colon + 1)));
                    if (pos < text.size() && text[pos] == ',') { pos = skip_space(text, pos + 1); }
                }
                b.close(opened, expect(text, pos, '}'), indexable);
                return pos + 1;
            }
            case YYJSON_TYPE_ARR: {
                expect(text, pos, '[');
                pos = skip_space(text, pos + 1);
                auto iter = yyjson_arr_iter_with(v);
                while (auto* element = yyjson_arr_iter_next(&iter)) {
                    pos = skip_space(text, value(element, pos));
                    if (pos < text.size() && text[pos] == ',') { pos = skip_space(text, pos + 1); }
                }
                return expect(text, pos, ']') + 1;
            }
            case YYJSON_TYPE_STR: {
                const auto content = static_cast<size_t>(yyjson_get_str(v) - base);
                if (content != expect(text, pos, '"') + 1) {
                    throw std::runtime_error("string position");
                }
                return string_close(text, content) + 1;
            }
            case YYJSON_TYPE_RAW:
                if (static_cast<size_t>(yyjson_get_raw(v) - base) != pos) {
                    throw std::runtime_error("number position");
                }
                return pos + yyjson_get_len(v);
            case YYJSON_TYPE_BOOL:
                return pos + (yyjson_get_bool(v) ? 4 : 5);
            default:
                return pos + 4;
        }
    }
};

auto build_yyjson(const std::string_view text) -> json_file_index {
    auto insitu = std::string(text);
    insitu.append(YYJSON_PADDING_SIZE, '\0');
    auto* doc = yyjson_read_opts(
        insitu.data(), text.size(), YYJSON_READ_INSITU | YYJSON_READ_NUMBER_AS_RAW, nullptr,
        nullptr);
    if (doc == nullptr) { throw std::runtime_error("yyjson"); }
    auto b = index_builder{};
    try {
        auto walker = yy_walker{.text = text, .base = insitu.data(), .b = b};
        walker.value(yyjson_doc_get_root(doc), skip_space(text, 0));
    } catch (...) {
        yyjson_doc_free(doc);
        throw;
    }
    yyjson_doc_free(doc);
    return std::move(b.out);
}

// ---- simdjson On-Demand ----

/// On-Demand checks scalars only when they are read. Rejects what BN's skip_value would reject,
/// so a hit never hides an error that scanning would report.
auto check_scalar(const std::string_view token) -> void {
    auto end = token.size();
    while (end > 0 && is_space(token[end - 1])) { --end; }
    const auto raw = token.substr(0, end);
    const auto bn_number = [](const char c) {
        return c == '+' || c == '-' || (c >= '0' && c <= '9') || c == 'e' || c == 'E' || c == '.';
    };
    const auto ok = [&] {
        switch (raw.empty() ? '\0' : raw.front()) {
            case '"':
                return raw.size() >= 2 && raw.back() == '"'
                    && raw.substr(1, raw.size() - 2).find_first_of("\r\n") == std::string_view::npos;
            case 't':
                return raw == "true";
            case 'f':
                return raw == "false";
            case 'n':
                return raw == "null";
            default:
                return !raw.empty() && std::ranges::all_of(raw, bn_number);
        }
    }();
    if (!ok) { throw std::runtime_error("scalar"); }
}

struct sj_walker {
    std::string_view text;
    index_builder& b;

    /// Indexes `v` and returns the offset after its last token.
    auto value(simdjson::ondemand::value& v) -> size_t {
        using simdjson::ondemand::json_type;
        const auto token = v.raw_json_token();
        const auto pos = static_cast<size_t>(token.data() - text.data());
        switch (v.type().value()) {
            case json_type::object: {
                const auto opened = b.open(pos);
                auto indexable = true;
                auto end = pos + 1;
                for (auto result : v.get_object().value()) {
                    if (result.error()) { throw simdjson::simdjson_error(result.error()); }
                    auto field = std::move(result).value_unsafe();
                    const auto key = field.escaped_key();
                    indexable = indexable && key.find('\\') == std::string_view::npos;
                    const auto close = static_cast<size_t>(key.data() + key.size() - text.data());
                    const auto colon = expect(text, skip_space(text, close + 1), ':');
                    b.pending.push_back(
                        {.name = std::string(key), .offset = static_cast<int>(colon + 1)});
                    end = value(field.value());
                }
                const auto close = expect(text, skip_space(text, end), '}');
                b.close(opened, close, indexable);
                return close + 1;
            }
            case json_type::array: {
                auto end = pos + 1;
                for (auto result : v.get_array().value()) { end = value(result.value()); }
                return expect(text, skip_space(text, end), ']') + 1;
            }
            default:
                check_scalar(token);
                return pos + token.size();
        }
    }
};

auto build_simdjson(const std::string_view text) -> json_file_index {
    thread_local auto parser = simdjson::ondemand::parser{};
    const auto padded = simdjson::padded_string(text);
    auto doc = parser.iterate(padded).value();
    auto root = doc.get_value().value();
    auto b = index_builder{};
    auto walker = sj_walker{.text = {padded.data(), padded.size()}, .b = b};
    walker.value(root);
    return std::move(b.out);
}

} // namespace

auto json_index_mode_from_env() -> json_index_mode {
    static const auto mode = [] {
        const auto* env = std::getenv("CATA_JSON_INDEX");
        const auto name = std::string_view(env == nullptr ? "" : env);
        if (name == "scan") { return json_index_mode::scan; }
        if (name == "yyjson") { return json_index_mode::yyjson; }
        if (name == "simdjson") { return json_index_mode::simdjson; }
        return json_index_mode::off;
    }();
    return mode;
}

auto build_json_index(const std::string_view text, const json_index_mode mode)
    -> std::shared_ptr<const json_file_index> {
    try {
        switch (mode) {
            case json_index_mode::scan:
                return std::make_shared<const json_file_index>(build_scan(text));
            case json_index_mode::yyjson:
                return std::make_shared<const json_file_index>(build_yyjson(text));
            case json_index_mode::simdjson:
                return std::make_shared<const json_file_index>(build_simdjson(text));
            case json_index_mode::off:
                return nullptr;
        }
    } catch (const std::exception&) {}
    return nullptr;
}
