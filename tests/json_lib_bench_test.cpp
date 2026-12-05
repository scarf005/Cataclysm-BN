// Prototype benchmark: BN's JSON parser against yyjson and simdjson on the game's own data files.
#include "catch/catch.hpp"
#include "filesystem.h"
#include "json.h"
#include "utils/json_index.h"
#include "utils/memory_stream.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <simdjson/simdjson.h>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <yyjson/yyjson.h>

namespace {

/// The data the reference world loads: core data and its mods. Missing directories are skipped.
constexpr auto data_roots = std::array{
    "data/json",
    "data/core",
    "data/mods/no_npc_food",
    "data/mods/novitamins",
    "data/mods/No_Rail_Stations",
    "data/mods/no_reviving_zombies",
    "data/mods/limit_fungal_growth",
    "data/mods/udp_redux",
    "data/mods/pride_flags",
    "data/mods/tablet_ebook",
    "data/mods/change_hairstyle",
    "data/mods/cbm_slots",
};
constexpr auto expected_files = size_t{2009};
constexpr auto expected_bytes = size_t{27584569};
constexpr auto repetitions = 5;

struct data_file {
    std::string path;
    std::string text;
};

auto load_data_files() -> std::vector<data_file> {
    auto files = std::vector<data_file>{};
    for (const auto* root : data_roots) {
        if (!dir_exist(root)) { continue; }
        for (const auto& path : get_files_from_path(".json", root, true, true)) {
            files.push_back({.path = path, .text = read_entire_file(path)});
        }
    }
    return files;
}

auto total_bytes(const std::vector<data_file>& files) -> size_t {
    auto bytes = size_t{0};
    for (const auto& f : files) { bytes += f.text.size(); }
    return bytes;
}

/// What a full visit saw. Libraries must agree on all of it.
struct walk_counts {
    size_t objects = 0;
    size_t arrays = 0;
    size_t keys = 0;
    size_t key_bytes = 0;
    size_t strings = 0;
    size_t string_bytes = 0;
    /// Sum of the first byte of every key and string, so each visit reads string contents.
    size_t first_bytes = 0;
    size_t numbers = 0;
    size_t bools = 0;
    size_t nulls = 0;

    auto operator<=>(const walk_counts&) const = default;
    auto operator+=(const walk_counts& o) -> walk_counts& {
        objects += o.objects;
        arrays += o.arrays;
        keys += o.keys;
        key_bytes += o.key_bytes;
        strings += o.strings;
        string_bytes += o.string_bytes;
        first_bytes += o.first_bytes;
        numbers += o.numbers;
        bools += o.bools;
        nulls += o.nulls;
        return *this;
    }
};

/// Keeps parsed numbers observable, so the compiler cannot drop number parsing.
auto number_sink = 0.0;
/// Keeps index results observable.
auto index_sink = size_t{0};

auto first_byte(const std::string_view s) -> size_t {
    return s.empty() ? 0 : static_cast<unsigned char>(s.front());
}
auto count_key(walk_counts& c, const std::string_view s) -> void {
    ++c.keys;
    c.key_bytes += s.size();
    c.first_bytes += first_byte(s);
}
auto count_string(walk_counts& c, const std::string_view s) -> void {
    ++c.strings;
    c.string_bytes += s.size();
    c.first_bytes += first_byte(s);
}

auto print_counts(const char* name, const walk_counts& c) -> void {
    std::printf(
        "WALK lib=%s objects=%zu arrays=%zu keys=%zu key_bytes=%zu strings=%zu "
        "string_bytes=%zu first_bytes=%zu numbers=%zu bools=%zu nulls=%zu\n",
        name, c.objects, c.arrays, c.keys, c.key_bytes, c.strings, c.string_bytes, c.first_bytes,
        c.numbers, c.bools, c.nulls);
}

// ---- BN ----

auto make_streams(const std::vector<data_file>& files)
    -> std::vector<std::unique_ptr<memory_istream>> {
    auto streams = std::vector<std::unique_ptr<memory_istream>>{};
    for (const auto& f : files) { streams.push_back(std::make_unique<memory_istream>(f.text)); }
    return streams;
}

/// What DynamicDataLoader::load_all_from_json does before it calls a loader.
auto bn_index_file(JsonIn& jsin) -> size_t {
    if (jsin.test_object()) {
        const auto jo = jsin.get_object();
        jo.allow_omitted_members();
        return 1;
    }
    auto objects = size_t{0};
    jsin.start_array();
    while (!jsin.end_array()) {
        const auto jo = jsin.get_object();
        jo.allow_omitted_members();
        ++objects;
    }
    return objects;
}

auto bn_walk(const JsonValue& value, walk_counts& c) -> void {
    if (value.test_object()) {
        ++c.objects;
        const auto jo = value.get_object();
        jo.allow_omitted_members();
        for (const JsonMember member : jo) {
            count_key(c, member.name());
            bn_walk(member, c);
        }
    } else if (value.test_array()) {
        ++c.arrays;
        for (const JsonValue element : value.get_array()) { bn_walk(element, c); }
    } else if (value.test_string()) {
        count_string(c, value.get_string());
    } else if (value.test_float()) {
        ++c.numbers;
        number_sink += value.get_float();
    } else if (value.test_bool()) {
        ++c.bools;
        number_sink += value.get_bool();
    } else {
        ++c.nulls;
    }
}

auto bn_walk_file(memory_istream& stream) -> walk_counts {
    auto c = walk_counts{};
    auto jsin = JsonIn(stream);
    bn_walk(JsonValue(jsin, 0), c);
    return c;
}

// ---- yyjson ----

auto yy_walk(yyjson_val* v, walk_counts& c) -> void {
    switch (yyjson_get_type(v)) {
        case YYJSON_TYPE_OBJ: {
            ++c.objects;
            auto iter = yyjson_obj_iter_with(v);
            while (auto* key = yyjson_obj_iter_next(&iter)) {
                count_key(c, {yyjson_get_str(key), yyjson_get_len(key)});
                yy_walk(yyjson_obj_iter_get_val(key), c);
            }
            break;
        }
        case YYJSON_TYPE_ARR: {
            ++c.arrays;
            auto iter = yyjson_arr_iter_with(v);
            while (auto* element = yyjson_arr_iter_next(&iter)) { yy_walk(element, c); }
            break;
        }
        case YYJSON_TYPE_STR:
            count_string(c, {yyjson_get_str(v), yyjson_get_len(v)});
            break;
        case YYJSON_TYPE_NUM:
            ++c.numbers;
            number_sink += yyjson_get_num(v);
            break;
        case YYJSON_TYPE_BOOL:
            ++c.bools;
            break;
        default:
            ++c.nulls;
            break;
    }
}

auto yy_read(const std::string& text) -> yyjson_doc* {
    auto err = yyjson_read_err{};
    auto* doc = yyjson_read_opts(const_cast<char*>(text.data()), text.size(), 0, nullptr, &err);
    if (doc == nullptr) {
        throw std::runtime_error(std::format("yyjson: {} at {}", err.msg, err.pos));
    }
    return doc;
}

auto yy_walk_file(const std::string& text) -> walk_counts {
    auto c = walk_counts{};
    auto* doc = yy_read(text);
    yy_walk(yyjson_doc_get_root(doc), c);
    yyjson_doc_free(doc);
    return c;
}

// ---- simdjson ----

auto sj_dom_walk(const simdjson::dom::element& e, walk_counts& c) -> void {
    using simdjson::dom::element_type;
    switch (e.type()) {
        case element_type::OBJECT:
            ++c.objects;
            for (const auto field : e.get_object().value()) {
                count_key(c, field.key);
                sj_dom_walk(field.value, c);
            }
            break;
        case element_type::ARRAY:
            ++c.arrays;
            for (const auto element : e.get_array().value()) { sj_dom_walk(element, c); }
            break;
        case element_type::STRING:
            count_string(c, e.get_string().value());
            break;
        case element_type::INT64:
            ++c.numbers;
            number_sink += static_cast<double>(e.get_int64().value());
            break;
        case element_type::UINT64:
            ++c.numbers;
            number_sink += static_cast<double>(e.get_uint64().value());
            break;
        case element_type::DOUBLE:
        case element_type::BIGINT:
            ++c.numbers;
            number_sink += e.get_double().value();
            break;
        case element_type::BOOL:
            ++c.bools;
            break;
        case element_type::NULL_VALUE:
            ++c.nulls;
            break;
    }
}

auto sj_dom_walk_file(simdjson::dom::parser& parser, const simdjson::padded_string& text)
    -> walk_counts {
    auto c = walk_counts{};
    sj_dom_walk(parser.parse(text).value(), c);
    return c;
}

/// simdjson_result<field>::value() is the member value, so the field itself is taken this way.
auto take_field(simdjson::simdjson_result<simdjson::ondemand::field> result)
    -> simdjson::ondemand::field {
    if (result.error()) { throw simdjson::simdjson_error(result.error()); }
    return std::move(result).value_unsafe();
}

auto sj_od_walk(simdjson::ondemand::value& v, walk_counts& c) -> void {
    using simdjson::ondemand::json_type;
    switch (v.type().value()) {
        case json_type::object:
            ++c.objects;
            for (auto result : v.get_object().value()) {
                auto field = take_field(std::move(result));
                count_key(c, field.unescaped_key().value());
                sj_od_walk(field.value(), c);
            }
            break;
        case json_type::array:
            ++c.arrays;
            for (auto result : v.get_array().value()) { sj_od_walk(result.value(), c); }
            break;
        case json_type::string:
            count_string(c, v.get_string().value());
            break;
        case json_type::number:
            ++c.numbers;
            number_sink += v.get_double().value();
            break;
        case json_type::boolean:
            ++c.bools;
            number_sink += v.get_bool().value();
            break;
        default:
            ++c.nulls;
            break;
    }
}

auto sj_od_walk_file(simdjson::ondemand::parser& parser, const simdjson::padded_string& text)
    -> walk_counts {
    auto c = walk_counts{};
    auto doc = parser.iterate(text).value();
    auto root = doc.get_value().value();
    sj_od_walk(root, c);
    return c;
}

// ---- object index: what JsonObject::JsonObject computes, for every object of a file ----

struct member_entry {
    std::string name;
    /// Offset just after the ':' that precedes the value, as JsonObject stores it.
    int offset = 0;

    auto operator<=>(const member_entry&) const = default;
};

struct object_entry {
    /// Offset of the '{'.
    int start = 0;
    /// Offset of the '}'.
    int close = 0;
    /// Sorted by name, as in JsonObject.
    std::vector<member_entry> members;

    auto operator<=>(const object_entry&) const = default;
};

/// Every object of a file, sorted by start offset.
using file_index = std::vector<object_entry>;

auto is_space(const char ch) -> bool { return ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r'; }

auto skip_space(const std::string_view text, size_t pos) -> size_t {
    while (pos < text.size() && is_space(text[pos])) { ++pos; }
    return pos;
}

/// Returns `pos` if `text[pos]` is `ch`; throws otherwise.
auto expect(const std::string_view text, const size_t pos, const char ch) -> size_t {
    if (pos >= text.size() || text[pos] != ch) {
        throw std::runtime_error(std::format("expected '{}' at {}", ch, pos));
    }
    return pos;
}

/// Offset of the closing quote of the string whose content starts at `content` and whose
/// unescaped length is `length`. An escape always shortens a string, so a string without a
/// backslash in its first `length` bytes has none.
auto string_close(const std::string_view text, const size_t content, const size_t length)
    -> size_t {
    if (content + length < text.size() && text[content + length] == '"'
        && text.substr(content, length).find('\\') == std::string_view::npos) {
        return content + length;
    }
    for (auto pos = content; pos < text.size(); ++pos) {
        if (text[pos] == '\\') {
            ++pos;
        } else if (text[pos] == '"') {
            return pos;
        }
    }
    throw std::runtime_error(std::format("unterminated string at {}", content));
}

auto sort_members(std::vector<member_entry>& members) -> void {
    std::ranges::sort(members, {}, &member_entry::name);
}

/// yyjson keeps no value positions. Read in place with numbers as raw text, strings and numbers
/// point into the buffer; this walks the original text along the DOM and finds the brackets,
/// colons and literals between them, jumping over strings and numbers.
struct yy_indexer {
    std::string_view text;
    /// The in-place copy that yyjson read.
    const char* base;
    file_index& out;

    /// Indexes the value starting at `pos` and returns the offset after it.
    auto value(yyjson_val* v, size_t pos) -> size_t {
        switch (yyjson_get_type(v)) {
            case YYJSON_TYPE_OBJ: {
                expect(text, pos, '{');
                const auto slot = out.size();
                out.push_back({.start = static_cast<int>(pos), .close = 0, .members = {}});
                auto members = std::vector<member_entry>{};
                members.reserve(yyjson_obj_size(v));
                pos = skip_space(text, pos + 1);
                auto iter = yyjson_obj_iter_with(v);
                while (auto* key = yyjson_obj_iter_next(&iter)) {
                    const auto content = static_cast<size_t>(yyjson_get_str(key) - base);
                    if (content != expect(text, pos, '"') + 1) {
                        throw std::runtime_error(std::format("key at {}, not {}", content, pos));
                    }
                    const auto close = string_close(text, content, yyjson_get_len(key));
                    const auto colon = expect(text, skip_space(text, close + 1), ':');
                    members.push_back(
                        {.name = std::string(yyjson_get_str(key), yyjson_get_len(key)),
                         .offset = static_cast<int>(colon + 1)});
                    pos = skip_space(
                        text, value(yyjson_obj_iter_get_val(key), skip_space(text, colon + 1)));
                    if (pos < text.size() && text[pos] == ',') { pos = skip_space(text, pos + 1); }
                }
                expect(text, pos, '}');
                sort_members(members);
                out[slot].close = static_cast<int>(pos);
                out[slot].members = std::move(members);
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
                    throw std::runtime_error(std::format("string at {}, not {}", content, pos));
                }
                return string_close(text, content, yyjson_get_len(v)) + 1;
            }
            case YYJSON_TYPE_RAW: {
                if (static_cast<size_t>(yyjson_get_raw(v) - base) != pos) {
                    throw std::runtime_error(std::format("number not at {}", pos));
                }
                return pos + yyjson_get_len(v);
            }
            case YYJSON_TYPE_BOOL:
                return pos + (yyjson_get_bool(v) ? 4 : 5);
            default:
                return pos + 4;
        }
    }
};

/// A copy of `text` with the zero padding that yyjson needs to read in place.
auto yy_insitu_copy(const std::string& text) -> std::string {
    auto copy = text;
    copy.append(YYJSON_PADDING_SIZE, '\0');
    return copy;
}

auto yy_index_file(const std::string& text, std::string& insitu) -> file_index {
    auto out = file_index{};
    auto err = yyjson_read_err{};
    auto* doc = yyjson_read_opts(
        insitu.data(), text.size(), YYJSON_READ_INSITU | YYJSON_READ_NUMBER_AS_RAW, nullptr, &err);
    if (doc == nullptr) {
        throw std::runtime_error(std::format("yyjson: {} at {}", err.msg, err.pos));
    }
    auto indexer = yy_indexer{.text = text, .base = insitu.data(), .out = out};
    indexer.value(yyjson_doc_get_root(doc), skip_space(text, 0));
    yyjson_doc_free(doc);
    return out;
}

/// On-Demand gives each token's position in the input; this records objects as it visits them.
struct sj_indexer {
    std::string_view text;
    file_index& out;

    /// Indexes `v` and returns the offset after its last token.
    auto value(simdjson::ondemand::value& v) -> size_t {
        using simdjson::ondemand::json_type;
        const auto token = v.raw_json_token();
        const auto pos = static_cast<size_t>(token.data() - text.data());
        switch (v.type().value()) {
            case json_type::object: {
                const auto slot = out.size();
                out.push_back({.start = static_cast<int>(pos), .close = 0, .members = {}});
                auto members = std::vector<member_entry>{};
                auto end = pos + 1;
                for (auto result : v.get_object().value()) {
                    auto field = take_field(std::move(result));
                    const auto key = field.escaped_key();
                    const auto close = static_cast<size_t>(key.data() + key.size() - text.data());
                    const auto colon = expect(text, skip_space(text, close + 1), ':');
                    const auto name =
                        key.find('\\') == std::string_view::npos
                            ? key
                            : field.unescaped_key().value();
                    members.push_back(
                        {.name = std::string(name), .offset = static_cast<int>(colon + 1)});
                    end = value(field.value());
                }
                const auto close = expect(text, skip_space(text, end), '}');
                sort_members(members);
                out[slot].close = static_cast<int>(close);
                out[slot].members = std::move(members);
                return close + 1;
            }
            case json_type::array: {
                auto end = pos + 1;
                for (auto result : v.get_array().value()) { end = value(result.value()); }
                return expect(text, skip_space(text, end), ']') + 1;
            }
            default:
                return pos + token.size();
        }
    }
};

auto sj_index_file(simdjson::ondemand::parser& parser, const simdjson::padded_string& text)
    -> file_index {
    auto out = file_index{};
    auto doc = parser.iterate(text).value();
    auto root = doc.get_value().value();
    auto indexer = sj_indexer{.text = {text.data(), text.size()}, .out = out};
    indexer.value(root);
    return out;
}

/// The table JsonObject builds for every object of a file. `close` holds where JsonObject leaves
/// the stream (after the '}', the whitespace and a ',' if present) because '}' is not kept.
auto bn_reference(JsonIn& jsin, file_index& out) -> void {
    jsin.eat_whitespace();
    if (jsin.test_object()) {
        const auto start = jsin.tell();
        auto jo = jsin.get_object();
        jo.allow_omitted_members();
        auto entry = object_entry{.start = start, .close = jsin.tell(), .members = {}};
        for (const JsonMember member : jo) {
            entry.members.push_back(
                {.name = member.name(),
                 .offset = jo.get_member_source_location(member.name()).offset});
        }
        const auto members = entry.members;
        out.push_back(std::move(entry));
        for (const auto& member : members) { bn_reference(*jo.get_raw(member.name), out); }
        jo.finish();
    } else if (jsin.test_array()) {
        jsin.start_array();
        while (!jsin.end_array()) { bn_reference(jsin, out); }
    } else {
        jsin.skip_value();
    }
}

auto bn_reference_file(const data_file& file) -> file_index {
    auto stream = memory_istream(file.text);
    auto jsin = JsonIn(stream, file.path);
    auto out = file_index{};
    bn_reference(jsin, out);
    std::ranges::sort(out, {}, &object_entry::start);
    return out;
}

/// Turns each '}' offset into where JsonObject leaves the stream, to compare with bn_reference.
auto as_bn_ends(file_index index, const std::string_view text) -> file_index {
    for (auto& entry : index) {
        auto pos = skip_space(text, static_cast<size_t>(entry.close) + 1);
        if (pos < text.size() && text[pos] == ',') { ++pos; }
        // JsonIn::tell() is -1 once the stream hits the end of the file.
        entry.close = pos < text.size() ? static_cast<int>(pos) : -1;
    }
    return index;
}

/// Describes the first difference between two indexes of the same file, or "" when equal.
auto index_difference(const file_index& expected, const file_index& actual) -> std::string {
    if (expected == actual) { return ""; }
    for (size_t i = 0; i < std::min(expected.size(), actual.size()); ++i) {
        const auto& e = expected[i];
        const auto& a = actual[i];
        if (e.start != a.start) {
            return std::format("object {}: start {} vs {}", i, e.start, a.start);
        }
        if (e.close != a.close) {
            return std::format("object at {}: end {} vs {}", e.start, e.close, a.close);
        }
        if (e.members.size() != a.members.size()) {
            return std::format(
                "object at {}: {} vs {} members", e.start, e.members.size(), a.members.size());
        }
        for (size_t m = 0; m < e.members.size(); ++m) {
            if (e.members[m] != a.members[m]) {
                return std::format(
                    "object at {}: member \"{}\"@{} vs \"{}\"@{}", e.start, e.members[m].name,
                    e.members[m].offset, a.members[m].name, a.members[m].offset);
            }
        }
    }
    return std::format("{} vs {} objects", expected.size(), actual.size());
}

// ---- timing ----

using timed_run = std::function<auto()->void>;

struct bench_case {
    const char* name;
    /// Builds the inputs of one repetition outside the timed region and returns the timed part.
    std::function<auto(const std::vector<data_file>&)->timed_run> prepare;
};

auto bench_cases() -> std::vector<bench_case> {
    return {
        {"bn_index",
         [](const auto& files) -> timed_run {
             return
                 [streams = std::make_shared<decltype(make_streams(files))>(make_streams(files))] {
                     for (auto& stream : *streams) {
                         auto jsin = JsonIn(*stream);
                         index_sink += bn_index_file(jsin);
                     }
                 };
         }},
        {"bn_walk",
         [](const auto& files) -> timed_run {
             return
                 [streams = std::make_shared<decltype(make_streams(files))>(make_streams(files))] {
                     for (auto& stream : *streams) { index_sink += bn_walk_file(*stream).objects; }
                 };
         }},
        {"yyjson_parse",
         [](const auto& files) -> timed_run {
             return [&files] {
                 for (const auto& f : files) { yyjson_doc_free(yy_read(f.text)); }
             };
         }},
        {"yyjson_walk",
         [](const auto& files) -> timed_run {
             return [&files] {
                 for (const auto& f : files) { index_sink += yy_walk_file(f.text).objects; }
             };
         }},
        {"yyjson_index",
         [](const auto& files) -> timed_run {
             auto copies = std::make_shared<std::vector<std::string>>();
             for (const auto& f : files) { copies->push_back(yy_insitu_copy(f.text)); }
             return [&files, copies] {
                 for (size_t i = 0; i < files.size(); ++i) {
                     index_sink += yy_index_file(files[i].text, (*copies)[i]).size();
                 }
             };
         }},
        {"simdjson_dom_parse",
         [](const auto& files) -> timed_run {
             auto padded = std::make_shared<std::vector<simdjson::padded_string>>();
             for (const auto& f : files) { padded->emplace_back(f.text); }
             return [padded, parser = std::make_shared<simdjson::dom::parser>()] {
                 for (const auto& p : *padded) {
                     index_sink +=
                         parser->parse(p).value().type() == simdjson::dom::element_type::ARRAY;
                 }
             };
         }},
        {"simdjson_dom_walk",
         [](const auto& files) -> timed_run {
             auto padded = std::make_shared<std::vector<simdjson::padded_string>>();
             for (const auto& f : files) { padded->emplace_back(f.text); }
             return [padded, parser = std::make_shared<simdjson::dom::parser>()] {
                 for (const auto& p : *padded) {
                     index_sink += sj_dom_walk_file(*parser, p).objects;
                 }
             };
         }},
        {"simdjson_ondemand_walk",
         [](const auto& files) -> timed_run {
             auto padded = std::make_shared<std::vector<simdjson::padded_string>>();
             for (const auto& f : files) { padded->emplace_back(f.text); }
             return [padded, parser = std::make_shared<simdjson::ondemand::parser>()] {
                 for (const auto& p : *padded) {
                     index_sink += sj_od_walk_file(*parser, p).objects;
                 }
             };
         }},
        {"simdjson_index",
         [](const auto& files) -> timed_run {
             auto padded = std::make_shared<std::vector<simdjson::padded_string>>();
             for (const auto& f : files) { padded->emplace_back(f.text); }
             return [padded, parser = std::make_shared<simdjson::ondemand::parser>()] {
                 for (const auto& p : *padded) { index_sink += sj_index_file(*parser, p).size(); }
             };
         }},
    };
}

auto load_checked_files() -> std::vector<data_file> {
    auto files = load_data_files();
    const auto bytes = total_bytes(files);
    std::printf("FILES files=%zu bytes=%zu\n", files.size(), bytes);
    REQUIRE(files.size() == expected_files);
    REQUIRE(bytes == expected_bytes);
    return files;
}

/// The game's index (utils/json_index.h) in the layout of this file's checks. Objects that the
/// index leaves to JsonObject are counted, not listed.
auto from_game_index(const json_file_index& index, size_t& unindexed) -> file_index {
    auto out = file_index{};
    for (const auto& object : index.objects) {
        if (!object.indexed) {
            ++unindexed;
            continue;
        }
        auto entry = object_entry{.start = object.start, .close = object.close, .members = {}};
        for (const auto& member : std::span(index.members).subspan(object.first, object.count)) {
            entry.members.push_back({.name = member.name, .offset = member.offset});
        }
        out.push_back(std::move(entry));
    }
    return out;
}

} // namespace

/// Times BN's parser, yyjson and simdjson on the reference world's data files in one thread.
/// BENCH_JSON_CASES picks cases by name (comma-separated; all when unset). Each case prints the
/// best of 5 repetitions; inputs (streams, padded or in-place copies) are built before each.
TEST_CASE("json_lib_bench", "[.][json_lib_bench]") {
    const auto files = load_checked_files();
    const auto bytes = total_bytes(files);
    const auto* selected = std::getenv("BENCH_JSON_CASES");
    const auto wanted = std::string(selected == nullptr ? "" : selected);
    for (const auto& bench : bench_cases()) {
        if (!wanted.empty()
            && ("," + wanted + ",").find(std::string(",") + bench.name + ",") == std::string::npos) {
            continue;
        }
        auto best_ns = INT64_MAX;
        for (auto rep = 0; rep < repetitions; ++rep) {
            const auto run = bench.prepare(files);
            const auto t0 = std::chrono::steady_clock::now();
            run();
            const auto ns =
                std::chrono::duration_cast<std::chrono::nanoseconds>(
                    std::chrono::steady_clock::now() - t0)
                    .count();
            best_ns = std::min<int64_t>(best_ns, ns);
        }
        const auto ms = static_cast<double>(best_ns) / 1e6;
        std::printf(
            "BENCH case=%s files=%zu bytes=%zu best_ms=%.3f mib_s=%.1f\n", bench.name, files.size(),
            bytes, ms, static_cast<double>(bytes) / (1024.0 * 1024.0) / (ms / 1e3));
    }
    std::printf("SINK %zu %g\n", index_sink, number_sink);
}

/// Checks that the libraries read the data like BN: a full visit sees the same values in every
/// library, and each library's object index matches the member tables JsonObject builds.
/// Prints each file that differs and why.
TEST_CASE("json_lib_check", "[.][json_lib_check]") {
    const auto files = load_checked_files();
    auto totals = std::array<walk_counts, 4>{};
    constexpr auto names = std::array{"bn", "yyjson", "simdjson_dom", "simdjson_ondemand"};
    auto dom = simdjson::dom::parser{};
    auto ondemand = simdjson::ondemand::parser{};
    auto walk_mismatches = 0;
    auto index_mismatches = 0;
    for (const auto& f : files) {
        const auto padded = simdjson::padded_string(f.text);
        const auto walk = [&](const char* lib, auto&& fn) -> std::optional<walk_counts> {
            try {
                return fn();
            } catch (const std::exception& e) {
                std::printf("WALK_ERROR lib=%s file=%s %s\n", lib, f.path.c_str(), e.what());
                return std::nullopt;
            }
        };
        const auto walks = std::array{
            walk(names[0],
                 [&] {
                     auto stream = memory_istream(f.text);
                     return bn_walk_file(stream);
                 }),
            walk(names[1], [&] { return yy_walk_file(f.text); }),
            walk(names[2], [&] { return sj_dom_walk_file(dom, padded); }),
            walk(names[3], [&] { return sj_od_walk_file(ondemand, padded); }),
        };
        for (size_t i = 0; i < walks.size(); ++i) {
            if (walks[i]) { totals[i] += *walks[i]; }
            if (walks[i] != walks[0]) {
                ++walk_mismatches;
                std::printf("WALK_DIFF lib=%s file=%s\n", names[i], f.path.c_str());
            }
        }
        const auto index = [&](const char* lib, auto&& fn) -> std::optional<file_index> {
            try {
                return fn();
            } catch (const std::exception& e) {
                std::printf("INDEX_ERROR lib=%s file=%s %s\n", lib, f.path.c_str(), e.what());
                return std::nullopt;
            }
        };
        const auto reference = index("bn", [&] { return bn_reference_file(f); });
        auto insitu = yy_insitu_copy(f.text);
        const auto libs = std::array{
            std::pair{"yyjson", index("yyjson", [&] { return yy_index_file(f.text, insitu); })},
            std::pair{"simdjson",
                      index("simdjson", [&] { return sj_index_file(ondemand, padded); })},
        };
        for (const auto& [lib, result] : libs) {
            if (!reference || !result) {
                ++index_mismatches;
                continue;
            }
            const auto diff = index_difference(*reference, as_bn_ends(*result, f.text));
            if (!diff.empty()) {
                ++index_mismatches;
                std::printf("INDEX_DIFF lib=%s file=%s %s\n", lib, f.path.c_str(), diff.c_str());
            }
        }
    }
    for (size_t i = 0; i < totals.size(); ++i) { print_counts(names[i], totals[i]); }
    std::
        printf("CHECK walk_mismatches=%d index_mismatches=%d\n", walk_mismatches, index_mismatches);
    CHECK(walk_mismatches == 0);
    CHECK(index_mismatches == 0);
}

/// Checks the game's index builders (CATA_JSON_INDEX) on every data file: each builder's tables
/// must equal the ones JsonObject builds, and a full visit through JsonObject must see the same
/// values with the index attached to the stream as without it, taking every table from the index.
TEST_CASE("json_index_check", "[.][json_lib_check]") {
    const auto files = load_checked_files();
    auto failures = 0;
    for (const auto mode :
         {json_index_mode::scan, json_index_mode::yyjson, json_index_mode::simdjson}) {
        auto rejected = 0;
        auto unindexed = size_t{0};
        auto objects = size_t{0};
        const auto before = get_json_index_counts();
        for (const auto& f : files) {
            const auto index = build_json_index(f.text, mode);
            if (!index) {
                ++rejected;
                std::printf("INDEX_REJECTED mode=%d file=%s\n", static_cast<int>(mode),
                            f.path.c_str());
                continue;
            }
            objects += index->objects.size();
            // Objects left to JsonObject are not compared.
            auto reference = bn_reference_file(f);
            std::erase_if(reference, [&](const object_entry& entry) {
                const auto found =
                    std::ranges::find(index->objects, entry.start, &json_indexed_object::start);
                return found != index->objects.end() && !found->indexed;
            });
            const auto diff =
                index_difference(reference, as_bn_ends(from_game_index(*index, unindexed), f.text));
            auto plain = memory_istream(f.text);
            auto indexed = memory_istream(f.text);
            indexed.set_json_index(index);
            const auto same_walk = bn_walk_file(plain) == bn_walk_file(indexed);
            if (!diff.empty() || !same_walk) {
                ++failures;
                std::printf("INDEX_DIFF mode=%d file=%s %s%s\n", static_cast<int>(mode),
                            f.path.c_str(), diff.c_str(), same_walk ? "" : " walk differs");
            }
        }
        const auto after = get_json_index_counts();
        std::printf(
            "INDEX mode=%d rejected_files=%d objects=%zu unindexed_objects=%zu hits=%lld "
            "not_found=%lld\n",
            static_cast<int>(mode), rejected, objects, unindexed,
            static_cast<long long>(after.hits - before.hits),
            static_cast<long long>(after.not_found - before.not_found));
        CHECK(rejected == 0);
        CHECK(after.not_found - before.not_found == static_cast<int64_t>(unindexed));
    }
    CHECK(failures == 0);
}
