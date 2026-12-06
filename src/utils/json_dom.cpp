#include "utils/json_dom.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <iterator>
#include <optional>
#include <span>
#include <string_view>
#include <unordered_map>

namespace {

/// Value indices must fit the JsonIn positions (4 per value) in an int.
constexpr auto max_values = uint32_t{1} << 29;

auto key_view(const json_dom_doc& doc, const uint32_t key) -> std::string_view {
    const auto* const k = doc.root + key;
    return {unsafe_yyjson_get_str(k), unsafe_yyjson_get_len(k)};
}

/// The index after the value and everything in it.
auto subtree_end(const json_dom_doc& doc, const uint32_t idx) -> uint32_t {
    const auto* const v = doc.root + idx;
    return unsafe_yyjson_is_ctn(v)
             ? idx + static_cast<uint32_t>(v->uni.ofs / sizeof(yyjson_val))
             : idx + 1;
}

auto hex_value(const char c) -> int {
    if (c >= '0' && c <= '9') { return c - '0'; }
    if (c >= 'a' && c <= 'f') { return c - 'a' + 10; }
    if (c >= 'A' && c <= 'F') { return c - 'A' + 10; }
    return -1;
}

/// Why the text parser would read `text` differently from yyjson, if it would.
/// The text parser turns "\u0000" into nothing and each half of a surrogate pair into its own
/// 3-byte sequence. It ends a "//" comment only at '\n', yyjson also at a lone '\r'.
auto text_parser_difference(const std::string_view text) -> std::optional<std::string> {
    for (auto at = text.find("\\u"); at != std::string_view::npos; at = text.find("\\u", at + 2)) {
        auto code = 0;
        for (size_t i = at + 2; i < at + 6; ++i) {
            const auto digit = i < text.size() ? hex_value(text[i]) : -1;
            if (digit < 0) {
                code = -1;
                break;
            }
            code = code * 16 + digit;
        }
        if (code == 0 || (code >= 0xD800 && code <= 0xDFFF)) {
            return std::format("\\u{:04X} escape at byte {}", code, at);
        }
    }
    for (auto at = text.find('\r'); at != std::string_view::npos; at = text.find('\r', at + 1)) {
        if (at + 1 >= text.size() || text[at + 1] != '\n') {
            return std::format("lone carriage return at byte {}", at);
        }
    }
    return std::nullopt;
}

auto is_whitespace(const char c) -> bool { return c == ' ' || c == '\n' || c == '\t' || c == '\r'; }

/// Walks a text that yyjson accepted the way JsonIn's text mode does, numbering values in pool
/// order.
struct offset_walker {
    std::string_view text;
    json_dom_doc::source_offsets& out;
    size_t pos = 0;
    uint32_t next = 0;

    auto ch() const -> char { return pos < text.size() ? text[pos] : '\0'; }

    /// Skips whitespace and comments like JsonIn::eat_whitespace.
    auto skip_whitespace() -> void {
        while (true) {
            while (is_whitespace(ch())) { ++pos; }
            if (ch() != '/' || pos + 1 >= text.size()) { return; }
            if (text[pos + 1] == '/') {
                const auto end = text.find('\n', pos + 2);
                pos = end == std::string_view::npos ? text.size() : end + 1;
            } else if (text[pos + 1] == '*') {
                const auto end = text.find("*/", pos + 2);
                pos = end == std::string_view::npos ? text.size() : end + 2;
            } else {
                return;
            }
        }
    }

    /// Walks the array or object `idx` from its opening bracket at `pos`.
    auto container(const uint32_t idx, const char close) -> void {
        ++pos;
        const auto open_end = pos;
        skip_whitespace();
        const auto empty = ch() == close;
        pos = open_end;
        if (!empty) {
            auto before = static_cast<int>(pos);
            while (true) {
                value(before);
                if (close == '}') {
                    skip_whitespace();
                    ++pos; // ':'
                    value(static_cast<int>(pos));
                }
                skip_whitespace();
                if (ch() != ',') { break; }
                ++pos;
                before = static_cast<int>(pos);
            }
        }
        skip_whitespace();
        out.close[idx] = static_cast<int>(pos);
        ++pos;
    }

    auto value(const int before) -> void {
        const auto idx = next++;
        if (idx >= out.before.size()) { return; }
        out.before[idx] = before;
        skip_whitespace();
        out.at[idx] = static_cast<int>(pos);
        switch (ch()) {
            case '{':
                container(idx, '}');
                return;
            case '[':
                container(idx, ']');
                return;
            case '"':
                for (++pos; pos < text.size() && text[pos] != '"'; ++pos) {
                    if (text[pos] == '\\') { ++pos; }
                }
                ++pos;
                return;
            case 't':
            case 'n':
                pos += 4;
                return;
            case 'f':
                pos += 5;
                return;
            default:
                while (
                    pos < text.size()
                    && (text[pos] == '+' || text[pos] == '-'
                        || (text[pos] >= '0' && text[pos] <= '9') || text[pos] == 'e'
                        || text[pos] == 'E' || text[pos] == '.')) {
                    ++pos;
                }
                return;
        }
    }
};

struct dom_registry {
    std::mutex mutex;
    std::unordered_map<std::string, std::shared_ptr<const json_dom_doc>> docs;
};

auto registry() -> dom_registry& {
    static auto instance = dom_registry{};
    return instance;
}

} // namespace

auto json_dom_first_duplicate(const json_dom_doc& doc, const uint32_t object, const size_t count)
    -> std::optional<uint32_t> {
    // Most objects are small: compare each pair of names, without an allocation.
    constexpr auto small = size_t{32};
    if (count <= small) {
        auto names = std::array<std::string_view, small>{};
        auto key = object + 1;
        for (size_t j = 0; j < count; ++j) {
            names[j] = key_view(doc, key);
            if (std::ranges::find(names.begin(), names.begin() + j, names[j])
                != names.begin() + j) {
                return key;
            }
            key = subtree_end(doc, key + 1);
        }
        return std::nullopt;
    }
    auto keys = std::vector<uint32_t>{};
    keys.reserve(count);
    for (auto key = object + 1; keys.size() < count; key = subtree_end(doc, key + 1)) {
        keys.push_back(key);
    }
    // Keys with the same name stay in document order, so the earliest repeat is the smallest key
    // that follows an equal one.
    std::ranges::stable_sort(keys, std::less<>(), [&](const uint32_t key) {
        return key_view(doc, key);
    });
    auto first = std::optional<uint32_t>{};
    for (size_t i = 1; i < keys.size(); ++i) {
        if (key_view(doc, keys[i]) == key_view(doc, keys[i - 1])) {
            first = std::min(first.value_or(keys[i]), keys[i]);
        }
    }
    return first;
}

namespace {

/// json_dom_first_duplicate with the member index: names are compared only when their hashes are
/// equal. The first repeated key in document order is the same one.
auto first_duplicate_by_hash(const json_dom_doc& doc, const uint32_t object, const size_t count)
    -> std::optional<uint32_t> {
    if (count > 32) { return json_dom_first_duplicate(doc, object, count); }
    const auto members = std::span(doc.members).subspan(doc.member_block[object], count);
    for (size_t j = 1; j < count; ++j) {
        for (size_t i = 0; i < j; ++i) {
            if (members[i].hash == members[j].hash
                && key_view(doc, members[i].key) == key_view(doc, members[j].key)) {
                return members[j].key;
            }
        }
    }
    return std::nullopt;
}

} // namespace

json_dom_doc::~json_dom_doc() { yyjson_doc_free(doc); }

auto json_dom_doc::offsets() const -> const source_offsets& {
    std::call_once(offsets_once_, [this] {
        offsets_.before.assign(count, 0);
        offsets_.at.assign(count, 0);
        offsets_.close.assign(count, 0);
        auto walker = offset_walker{.text = text, .out = offsets_};
        walker.value(0);
    });
    return offsets_;
}

auto parse_json_dom(std::string text) -> json_dom_file {
    if (auto why = text_parser_difference(text)) {
        return json_dom_file{.doc = nullptr, .text = std::move(text), .fallback = std::move(*why)};
    }
    auto err = yyjson_read_err{};
    constexpr auto flags = YYJSON_READ_ALLOW_COMMENTS | YYJSON_READ_NUMBER_AS_RAW;
    auto* const doc = yyjson_read_opts(text.data(), text.size(), flags, nullptr, &err);
    if (doc == nullptr) {
        return json_dom_file{
            .doc = nullptr,
            .text = std::move(text),
            .fallback = std::format("yyjson: {} at byte {}", err.msg, err.pos)};
    }
    const auto count = yyjson_doc_get_val_count(doc);
    if (count >= max_values) {
        yyjson_doc_free(doc);
        return json_dom_file{
            .doc = nullptr, .text = std::move(text), .fallback = std::format("{} values", count)};
    }
    auto result = std::make_shared<json_dom_doc>();
    result->doc = doc;
    result->root = yyjson_doc_get_root(doc);
    result->count = static_cast<uint32_t>(count);
    result->parent.resize(count);
    const auto index = json_dom_stage3().lookup;
    if (index) { result->member_block.resize(count); }
    result->duplicates_known = json_dom_stage3().object;
    struct frame {
        uint32_t idx = 0;
        uint32_t end = 0;
        bool object = false;
        bool next_is_key = false;
        /// The slot in `members` of the next key of the object.
        size_t next_member = 0;
    };
    auto open = std::vector<frame>{};
    for (auto i = uint32_t{0}; i < result->count; ++i) {
        while (!open.empty() && i >= open.back().end) { open.pop_back(); }
        const auto* const v = result->root + i;
        if (open.empty()) {
            result->parent[i] = json_dom_doc::no_parent;
        } else {
            auto& f = open.back();
            const auto key = f.object && f.next_is_key;
            result->parent[i] = f.idx | (key ? json_dom_doc::key_bit : 0);
            f.next_is_key = f.object && !f.next_is_key;
            if (key && index) {
                const auto name =
                    std::string_view(unsafe_yyjson_get_str(v), unsafe_yyjson_get_len(v));
                result->members[f.next_member++] = {.hash = json_dom_key_hash(name), .key = i};
            }
        }
        if (unsafe_yyjson_is_ctn(v)) {
            const auto first_member = result->members.size();
            if (index && unsafe_yyjson_is_obj(v)) {
                result->member_block[i] = static_cast<uint32_t>(first_member);
                result->members.resize(first_member + unsafe_yyjson_get_len(v));
            }
            open.push_back(frame{
                .idx = i,
                .end = i + static_cast<uint32_t>(v->uni.ofs / sizeof(yyjson_val)),
                .object = unsafe_yyjson_is_obj(v),
                .next_is_key = true,
                .next_member = first_member});
        }
    }
    if (result->duplicates_known) {
        for (auto i = uint32_t{0}; i < result->count; ++i) {
            const auto* const v = result->root + i;
            if (!unsafe_yyjson_is_obj(v)) { continue; }
            const auto n = unsafe_yyjson_get_len(v);
            const auto dup =
                index ? first_duplicate_by_hash(*result, i, n)
                      : json_dom_first_duplicate(*result, i, n);
            if (dup) { result->duplicates.push_back({.object = i, .key = *dup}); }
        }
    }
    result->text = std::move(text);
    return json_dom_file{.doc = std::move(result), .text = {}, .fallback = {}};
}

auto json_dom_enabled() -> bool {
    static const auto enabled = [] {
        const auto* const value = std::getenv("CATA_JSON_DOM");
        return value == nullptr || std::strcmp(value, "0") != 0;
    }();
    return enabled;
}

auto json_dom_stage3() -> const json_dom_steps& {
    static const auto steps = [] {
        const auto* const value = std::getenv("CATA_JSON_DOM_STAGE3");
        if (value == nullptr) { return json_dom_steps{}; }
        const auto has = [&](const char step) { return std::strchr(value, step) != nullptr; };
        return json_dom_steps{.lookup = has('a'), .object = has('b')};
    }();
    return steps;
}

auto register_json_dom(const std::string& path, std::shared_ptr<const json_dom_doc> doc) -> void {
    auto& r = registry();
    const auto lock = std::scoped_lock(r.mutex);
    r.docs.insert_or_assign(path, std::move(doc));
}

auto find_json_dom(const std::string& path) -> std::shared_ptr<const json_dom_doc> {
    auto& r = registry();
    {
        const auto lock = std::scoped_lock(r.mutex);
        if (const auto found = r.docs.find(path); found != r.docs.end()) { return found->second; }
    }
    auto file = std::ifstream(path, std::ios::binary);
    if (!file) { return nullptr; }
    auto parsed = parse_json_dom(
        std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()));
    if (!parsed.doc) { return nullptr; }
    const auto lock = std::scoped_lock(r.mutex);
    return r.docs.try_emplace(path, std::move(parsed.doc)).first->second;
}

auto clear_json_dom_registry() -> void {
    auto& r = registry();
    const auto lock = std::scoped_lock(r.mutex);
    r.docs.clear();
}
