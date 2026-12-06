#include "cached_options.h"
#include "cata_utility.h"
#include "catch/catch.hpp"
#include "debug.h"
#include "json.h"
#include "utils/json_dom.h"
#include "utils/memory_stream.h"

#include <algorithm>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <ranges>
#include <set>
#include <string>
#include <vector>

namespace {

/// The result of one reader operation: its value as text, or its error message.
struct outcome {
    std::string value;
    std::string error;

    auto operator==(const outcome&) const -> bool = default;
};

template <typename Op> auto attempt(Op&& op) -> outcome {
    try {
        return outcome{.value = op(), .error = {}};
    } catch (const JsonError& e) { return outcome{.value = {}, .error = e.what()}; }
}

auto describe(const outcome& o) -> std::string {
    return o.error.empty() ? "value \"" + o.value + "\"" : "error \"" + o.error + "\"";
}

auto flag(const bool b) -> std::string { return b ? "1" : "0"; }

/// Limits on the slow checks per file: error messages and JsonObject::str() copies.
constexpr auto max_error_probes = 12;
constexpr auto max_str_probes = 40;

/// A text-mode and a DOM-mode reader of the same text, moved in step. Every operation runs on
/// both and must give the same value or error. After it, both must be at the same byte offset
/// (the DOM position converted to bytes), with the same separator and stream state.
struct reader_pair {
    JsonIn& text;
    JsonIn& dom;
    std::vector<std::string> mismatches = {};
    int mismatch_count = 0;
    int error_probes = 0;
    int str_probes = 0;
    /// Containers entered so far. JsonArray::str() of the root array throws std::length_error
    /// in text mode (its end is -1 at the end of the file), so str() is compared below the root.
    int depth = 0;

    auto mismatch(const std::string& what) -> void {
        ++mismatch_count;
        if (mismatches.size() < 10) { mismatches.push_back(what); }
    }

    auto same_place(const std::string& what) -> void {
        const auto t = text.source_offset();
        const auto d = dom.source_offset();
        if (t != d) { mismatch(std::format("{}: text at byte {}, DOM at byte {}", what, t, d)); }
        if (text.get_ate_separator() != dom.get_ate_separator()) {
            mismatch(std::format("{}: ate_separator differs at byte {}", what, t));
        }
        if (text.good() != dom.good()) {
            mismatch(std::format("{}: good() differs at byte {}", what, t));
        }
    }

    template <typename Op> auto both(const std::string& what, Op&& op) -> outcome {
        const auto t = attempt([&] { return op(text); });
        const auto d = attempt([&] { return op(dom); });
        if (t != d) {
            mismatch(std::format("{}: text {}, DOM {}", what, describe(t), describe(d)));
        }
        same_place(what);
        return t;
    }

    /// Runs `op` on both readers and moves both back to where they were.
    template <typename Op> auto both_and_back(const std::string& what, Op&& op) -> outcome {
        const auto t_pos = text.tell();
        const auto d_pos = dom.tell();
        const auto result = both(what, op);
        text.seek(t_pos);
        dom.seek(d_pos);
        return result;
    }

    auto probe_error(const std::string& what) -> void {
        if (error_probes >= max_error_probes) { return; }
        ++error_probes;
        both_and_back(what + " error()", [](JsonIn& j) -> std::string {
            j.error("probe");
            return "no error";
        });
        both_and_back(what + " line_number()", [](JsonIn& j) { return j.line_number(); });
    }

    /// Lookups by name in the JsonObject made at this place, which stage 3 answers from the member
    /// index: every member name in order, some of them read (which marks them visited) and asked
    /// for again, names that are missing, and the names again in reverse order. Within the error
    /// probe budget, the object then goes out of scope with half of its members unread, and the
    /// report of those members must match too.
    auto compare_lookups() -> void {
        const auto report = error_probes < max_error_probes;
        if (report) { ++error_probes; }
        both_and_back("JsonObject lookups", [&](JsonIn& j) {
            auto out = std::string{};
            const auto lookups = [&] {
                const auto jo = j.get_object();
                auto names = std::vector<std::string>{};
                {
                    const auto copy = jo;
                    copy.allow_omitted_members();
                    for (const JsonMember member : copy) { names.push_back(member.name()); }
                }
                for (auto i = size_t{0}; i < names.size(); ++i) {
                    const auto& name = names[i];
                    out += flag(jo.has_member(name));
                    if (i % 2 == 0) {
                        out += std::format(" {} ", jo.get_raw(name)->source_offset());
                        out += flag(jo.has_member(name));
                    } else {
                        out += flag(jo.has_string(name)) + flag(jo.has_number(name));
                    }
                    out += flag(jo.has_member(name + "#")) + flag(jo.has_member("#" + name));
                }
                for (const auto& name : std::views::reverse(names)) {
                    out += flag(jo.has_object(name));
                }
                out += flag(jo.has_member("")) + flag(jo.has_member("relative"));
                if (!report || names.size() > 80) { jo.allow_omitted_members(); }
            };
            if (report) {
                out += " report " + capture_debugmsg_during(lookups);
            } else {
                lookups();
            }
            return out;
        });
    }

    /// The JsonObject or JsonArray made at this place: members, sizes and text.
    auto compare_views(const bool object) -> void {
        const auto with_str = depth > 0 && str_probes++ < max_str_probes;
        both_and_back(object ? "JsonObject" : "JsonArray", [&](JsonIn& j) {
            auto out = std::string{};
            if (object) {
                const auto jo = j.get_object();
                jo.allow_omitted_members();
                out = std::format("size {}:", jo.size());
                for (const JsonMember member : jo) { out += " " + member.name(); }
                if (with_str) { out += " str " + jo.str(); }
            } else {
                auto ja = j.get_array();
                out = std::format("size {}", ja.size());
                if (with_str) { out += " str " + ja.str(); }
            }
            return out;
        });
        if (object && mismatch_count == 0) { compare_lookups(); }
        // Errors at the last member or element show the place that the view keeps for it.
        if (error_probes >= max_error_probes) { return; }
        ++error_probes;
        both_and_back(
            object ? "JsonObject member error" : "JsonArray element error",
            [&](JsonIn& j) -> std::string {
                if (object) {
                    const auto jo = j.get_object();
                    jo.allow_omitted_members();
                    auto last = std::string{};
                    for (const JsonMember member : jo) { last = member.name(); }
                    if (jo.empty()) { return "empty"; }
                    jo.throw_error("probe", last);
                }
                auto ja = j.get_array();
                if (ja.empty()) { return "empty"; }
                ja.throw_error("probe", static_cast<int>(ja.size()) - 1);
            });
    }

    auto walk_number() -> void {
        both_and_back("get_float bits", [](JsonIn& j) {
            return std::format("{:016x}", std::bit_cast<uint64_t>(j.get_float()));
        });
        both_and_back("get_int", [](JsonIn& j) { return std::to_string(j.get_int()); });
        both_and_back("get_int64", [](JsonIn& j) { return std::to_string(j.get_int64()); });
        both_and_back("get_uint64", [](JsonIn& j) { return std::to_string(j.get_uint64()); });
        both_and_back("get_uint", [](JsonIn& j) { return std::to_string(j.get_uint()); });
        both("skip_value", [](JsonIn& j) {
            j.skip_value();
            return std::string{};
        });
    }

    auto walk_value() -> void {
        const auto kind = both("test_*", [](JsonIn& j) {
            return flag(j.test_object()) + flag(j.test_array()) + flag(j.test_string())
                 + flag(j.test_number()) + flag(j.test_bool()) + flag(j.test_null());
        });
        if (!kind.error.empty() || mismatch_count > 0) { return; }
        const auto& k = kind.value;
        if (k[0] == '1' || k[1] == '1') {
            const auto object = k[0] == '1';
            compare_views(object);
            probe_error(object ? "object" : "array");
            both("start", [&](JsonIn& j) {
                object ? j.start_object() : j.start_array();
                return std::string{};
            });
            ++depth;
            while (mismatch_count == 0) {
                const auto end = both("end", [&](JsonIn& j) {
                    return flag(object ? j.end_object() : j.end_array());
                });
                if (end.value != "0") { break; }
                if (object) {
                    both("get_member_name", [](JsonIn& j) { return j.get_member_name(); });
                }
                walk_value();
            }
            --depth;
        } else if (k[2] == '1') {
            if (error_probes < max_error_probes) {
                both_and_back("string_error", [](JsonIn& j) -> std::string {
                    j.string_error("probe", 1);
                    return "no error";
                });
            }
            both("get_string", [](JsonIn& j) { return j.get_string(); });
        } else if (k[3] == '1') {
            walk_number();
        } else if (k[4] == '1') {
            both("get_bool", [](JsonIn& j) { return flag(j.get_bool()); });
        } else if (k[5] == '1') {
            both("read_null", [](JsonIn& j) { return flag(j.read_null()); });
        } else {
            both("skip_value", [](JsonIn& j) {
                j.skip_value();
                return std::string{};
            });
        }
    }
};

struct walk_result {
    int mismatch_count = 0;
    std::vector<std::string> mismatches;
};

/// Walks `doc` with a DOM reader and `text` with a text reader in step, from the start to the end.
auto walk_both(
    const std::string& text, std::shared_ptr<const json_dom_doc> doc, const std::string& path)
    -> walk_result {
    auto stream = memory_istream(text);
    auto text_in = JsonIn(stream, path);
    auto dom_in = JsonIn(std::move(doc), path);
    auto pair = reader_pair{.text = text_in, .dom = dom_in};
    pair.same_place("start");
    pair.walk_value();
    pair.both("after root", [](JsonIn& j) {
        j.eat_whitespace();
        return flag(j.good());
    });
    return walk_result{.mismatch_count = pair.mismatch_count, .mismatches = pair.mismatches};
}

auto read_file(const std::filesystem::path& path) -> std::string {
    auto file = std::ifstream(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

auto dom_of(const std::string& text) -> std::shared_ptr<const json_dom_doc> {
    return parse_json_dom(text).doc;
}

} // namespace

/// Checks that DOM mode reads every data file exactly like text mode. For each .json file under
/// data/, a text-mode JsonIn and a DOM-mode JsonIn walk the whole file in step: the same token
/// kinds, member names, strings, float bits, integers (and integer range errors), bools, nulls,
/// JsonObject members and JsonArray sizes, and for some values the same error text. After each
/// step the DOM position converted to a byte offset must equal the text reader's offset. Files
/// that DOM mode leaves to the text parser are listed with the reason.
TEST_CASE("json_dom_reads_every_data_file_like_text_mode", "[json]") {
    auto restore_error_log_format = restore_on_out_of_scope<error_log_format_t>(error_log_format);
    error_log_format = error_log_format_t::human_readable;
    auto paths = std::vector<std::filesystem::path>{};
    for (const auto& entry : std::filesystem::recursive_directory_iterator("data")) {
        if (entry.is_regular_file() && entry.path().extension() == ".json") {
            paths.push_back(entry.path());
        }
    }
    std::ranges::sort(paths);
    REQUIRE(paths.size() > 1000);
    auto fallbacks = 0;
    for (const auto& path : paths) {
        auto text = read_file(path);
        auto parsed = parse_json_dom(text);
        if (!parsed.doc) {
            ++fallbacks;
            WARN("text parser reads " << path.generic_string() << ": " << parsed.fallback);
            continue;
        }
        const auto result = walk_both(text, parsed.doc, path.generic_string());
        CAPTURE(path.generic_string());
        for (const auto& m : result.mismatches) { UNSCOPED_INFO(m); }
        CHECK(result.mismatch_count == 0);
    }
    WARN(std::format("{} files, {} read by the text parser", paths.size(), fallbacks));
}

/// Checks DOM mode on small texts with edge cases: numbers whose double or integer parsing is
/// easy to get wrong, escapes, comments, empty containers, a single value at the root and large
/// objects with repeated names. Each one is walked in step with text mode like a data file.
TEST_CASE("json_dom_reads_edge_cases_like_text_mode", "[json]") {
    auto restore_error_log_format = restore_on_out_of_scope<error_log_format_t>(error_log_format);
    error_log_format = error_log_format_t::human_readable;
    // Objects with more members than DOM mode compares pair by pair, without and with repeats.
    auto big = std::string("{");
    auto big_repeats = std::string("{");
    for (auto i = 39; i >= 0; --i) {
        big += std::format(R"("m{:02}": {}, )", i, i);
        big_repeats += std::format(R"("m{:02}": {}, )", i, i);
        if (i == 20) { big_repeats += R"("m05": 0, )"; }
        if (i == 10) { big_repeats += R"("m30": 0, )"; }
    }
    big += R"("end": 0 })";
    big_repeats += R"("end": 0 })";
    // Objects around the 64 visited marks that a JsonObject keeps in place, and one past it with a
    // repeated name in a nested object.
    const auto numbered = [](const int count, const std::string& last) {
        auto text = std::string("{");
        for (auto i = 0; i < count; ++i) { text += std::format(R"("k{}": {}, )", i, i); }
        return text + last + " }";
    };
    const auto texts = std::vector<std::string>{
        big,
        big_repeats,
        numbered(62, R"("end": 0)"),
        numbered(63, R"("end": 0)"),
        numbered(64, R"("end": 0)"),
        numbered(69, R"("end": 0)"),
        numbered(69, R"("k68": 0)"),
        numbered(69, R"("end": { "k1": 1, "x": 2, "k1": 3 })"),
        R"([ { "a": 1, "b": { "a": 1, "b": 2 }, "c": 3, "b": 4 } ])",
        R"([ { "x": { "y": 1, "z": [ { "y": 1 } ], "y": 2 } } ])",
        R"([ 0, -0, 1, -1, 0.1, 1.5e-3, 1E5, 2e+2, 123456789012345678901234567890, 9223372036854775807,
             9223372036854775808, 18446744073709551616, -2147483649, 2147483648, 4294967296,
             4.9e-324, 1.7976931348623157e308, 1e400, -1e-400, 0.30000000000000004, 1.0000000000000002 ])",
        R"({ "s": "a\"b\\c\/d\b\f\n\r\t", "u": "\u00e9\u20ac\uFFFF\u0041", "utf8": "漢字 é", "": "" })",
        "// head\n{ /* a */ \"xs\": [ 1, /* b */ 2 ], // c\r\n \"o\": {}, \"a\": [], \"n\": null, \"t\": true, "
        "\"f\": false } // end",
        "  42  ",
        R"("root string")",
        "[]",
        "{ \"dup\": 1, \"dup\": 2 }",
        R"([ { "a": [ [ [ ] ], { } ] }, [ { "b": { "c": [ 1 ] } } ] ])",
        R"({ "aa": 1, "ab": 2, "ba": 3, "a": 4, "": 5, "abcdefgh": 6, "abcdefgi": 7,
             "abcdefghijklmnopq": 8, "abcdefghijklmnopr": { "abcdefgh": 1, "": [] } })",
    };
    for (const auto& text : texts) {
        CAPTURE(text);
        const auto doc = dom_of(text);
        REQUIRE(doc);
        const auto result = walk_both(text, doc, "edge.json");
        for (const auto& m : result.mismatches) { UNSCOPED_INFO(m); }
        CHECK(result.mismatch_count == 0);
    }
}

/// Checks the texts that DOM mode leaves to the text parser: syntax that yyjson rejects (so the
/// text parser reports the error as before) and escapes or line ends that the two parsers read
/// differently.
TEST_CASE("json_dom_leaves_differing_texts_to_the_text_parser", "[json]") {
    for (const auto* const text :
         {"[ 1, ]", "[ 01 ]", "[ .5 ]", "[ \"\\u0000\" ]", "[ \"\\ud83d\\ude00\" ]", "[ 1 ] x",
          "// comment\r[ 1 ]", "\xEF\xBB\xBF[ 1 ]", "[ \"\t\" ]", "", "[ /* open"}) {
        CAPTURE(text);
        const auto parsed = parse_json_dom(text);
        CHECK_FALSE(parsed.doc);
        CHECK_FALSE(parsed.fallback.empty());
        CHECK(parsed.text == text);
    }
}

/// Checks that the errors that loaders raise read the same in both modes: a wrong type, a
/// missing member, a duplicate member, an unknown member report, an invalid enum value and a
/// string error at an offset. Each one runs on a text reader and on a DOM reader of the same text.
TEST_CASE("json_dom_errors_match_text_mode", "[json]") {
    auto restore_error_log_format = restore_on_out_of_scope<error_log_format_t>(error_log_format);
    error_log_format = error_log_format_t::human_readable;
    const auto text = std::string(R"([
  { "type": "GENERIC", "id": "a", "weight": "1 g",
    "one": [ { "x": 1 } ],
    "nested": { "inner": 5 }, "list": [ 1, "two", 3 ] },
  { "type": 5, "dup": 1, "dup": 2 }
])");
    const auto doc = dom_of(text);
    REQUIRE(doc);
    const auto run = [&](const auto& op) {
        auto stream = memory_istream(text);
        auto text_in = JsonIn(stream, std::string("errors.json"));
        auto dom_in = JsonIn(doc, std::string("errors.json"));
        const auto t = attempt([&] { return op(text_in); });
        const auto d = attempt([&] { return op(dom_in); });
        CHECK(t == d);
        CHECK_FALSE(t.error.empty());
        CHECK(text_in.source_offset() == dom_in.source_offset());
    };
    // A string where a number belongs.
    run([](JsonIn& j) {
        auto ja = j.get_array();
        auto jo = ja.next_object();
        jo.allow_omitted_members();
        return std::to_string(jo.get_int("id"));
    });
    // A number where a string belongs.
    run([](JsonIn& j) {
        auto ja = j.get_array();
        ja.next_object().allow_omitted_members();
        auto jo = ja.next_object();
        jo.allow_omitted_members();
        return jo.get_string("type");
    });
    // The text of an object that is the last member of its parent, and of an object that is the
    // only element of an array: their ends are the closing bracket of the parent.
    run([](JsonIn& j) -> std::string {
        auto ja = j.get_array();
        auto jo = ja.next_object();
        jo.allow_omitted_members();
        const auto nested = jo.get_object("nested");
        nested.allow_omitted_members();
        auto& one = *jo.get_raw("one");
        one.start_array();
        const auto only = one.get_object();
        only.allow_omitted_members();
        throw JsonError(nested.str() + "|" + only.str() + "|" + jo.get_array("list").str());
    });
    run([](JsonIn& j) -> std::string {
        j.start_array();
        auto first = j.get_object();
        first.allow_omitted_members();
        auto second = j.get_object();
        second.allow_omitted_members();
        throw JsonError(first.str() + "|" + second.str());
    });
    // A missing member inside a nested object.
    run([](JsonIn& j) {
        auto ja = j.get_array();
        auto jo = ja.next_object();
        jo.allow_omitted_members();
        auto nested = jo.get_object("nested");
        nested.allow_omitted_members();
        return std::to_string(nested.get_int("missing"));
    });
    // A duplicate member.
    run([](JsonIn& j) {
        auto ja = j.get_array();
        ja.next_object().allow_omitted_members();
        ja.next_object();
        return std::string("no error");
    });
    // An error at a member and an element.
    run([](JsonIn& j) -> std::string {
        auto ja = j.get_array();
        auto jo = ja.next_object();
        jo.allow_omitted_members();
        jo.get_array("list").throw_error("bad list entry", 1);
    });
    run([](JsonIn& j) -> std::string {
        auto ja = j.get_array();
        auto jo = ja.next_object();
        jo.allow_omitted_members();
        jo.throw_error("member", "weight");
    });
    // A string error two characters into a string.
    run([](JsonIn& j) -> std::string {
        auto ja = j.get_array();
        auto jo = ja.next_object();
        jo.allow_omitted_members();
        jo.get_raw("id")->string_error("inside", 2);
    });
    // An unknown member, reported when the object goes out of scope.
    const auto unvisited = [&](JsonIn& j) {
        return capture_debugmsg_during([&] {
            auto ja = j.get_array();
            auto jo = ja.next_object();
            jo.get_string("type");
            jo.get_string("id");
        });
    };
    auto stream = memory_istream(text);
    auto text_in = JsonIn(stream, std::string("errors.json"));
    auto dom_in = JsonIn(doc, std::string("errors.json"));
    const auto text_message = unvisited(text_in);
    CHECK(text_message.find("Invalid or misplaced field name") != std::string::npos);
    CHECK(text_message == unvisited(dom_in));
}

/// Checks the lookups by name that loaders make, in both modes: a member tested and then read (the
/// same name looked up again), missing members asked for again and again like "relative" in
/// assign(), reads with fallbacks, get_tags, names of equal length that differ only in the last
/// byte, the empty name, and then the report of the members left unread. DOM mode answers these
/// from the member index with one lookup per read, so each result and the report must be the same.
TEST_CASE("json_dom_member_lookups_match_text_mode", "[json]") {
    auto restore_error_log_format = restore_on_out_of_scope<error_log_format_t>(error_log_format);
    error_log_format = error_log_format_t::human_readable;
    const auto text = std::string(R"([
  { "id": "x", "name": { "str": "n" }, "weight": 5, "flags": [ "A", "B" ], "tag": "T",
    "relative": { "weight": 1 }, "abcdefgh": 1, "abcdefgi": 2, "abcdefghijklmnopq": 3, "": 4,
    "left": 1, "also_left": { "x": 1 } }
])");
    const auto doc = dom_of(text);
    REQUIRE(doc);
    const auto lookups = [](JsonIn& j) {
        auto out = std::string{};
        const auto report = capture_debugmsg_during([&] {
            auto ja = j.get_array();
            const auto jo = ja.next_object();
            out += flag(jo.has_string("id")) + jo.get_string("id") + flag(jo.has_string("id"));
            for (auto i = 0; i < 3; ++i) {
                out += flag(jo.has_object("proportional")) + flag(jo.has_object("relative"));
                out += std::to_string(jo.get_object("proportional").size());
                const auto relative = jo.get_object("relative");
                out += std::to_string(relative.get_int("weight", -1));
            }
            out += std::format(
                " {} {} {} {}", jo.get_int("weight", 0), jo.get_int("missing", 7),
                jo.get_float("missing", 1.5), jo.get_string("missing", "fallback"));
            for (const auto& tag : jo.get_tags("flags")) { out += " " + tag; }
            for (const auto& tag : jo.get_tags("tag")) { out += " " + tag; }
            out += flag(jo.get_tags("missing").empty());
            auto n = 0;
            out += flag(jo.read("abcdefgi", n)) + std::to_string(n);
            out += flag(jo.has_member("abcdefgh")) + flag(jo.has_member("abcdefghijklmnopq"))
                 + flag(jo.has_member("abcdefghijklmnopr")) + flag(jo.has_member("abcdefgj"));
            out += std::to_string(jo.get_int("", -1)) + flag(jo.read("missing", n));
            out += jo.get_member("name").get_object().get_string("str");
            out +=
                std::format(" {}", jo.get_member_source_location("abcdefghijklmnopq").offset > 0);
        });
        return out + " report " + report;
    };
    auto stream = memory_istream(text);
    auto text_in = JsonIn(stream, std::string("lookups.json"));
    auto dom_in = JsonIn(doc, std::string("lookups.json"));
    const auto t = attempt([&] { return lookups(text_in); });
    const auto d = attempt([&] { return lookups(dom_in); });
    CHECK(t.error.empty());
    CHECK(t == d);
    CHECK(t.value.find("name \"left\"") != std::string::npos);
    CHECK(t.value.find("name \"also_left\"") != std::string::npos);
    CHECK(t.value.find("name \"abcdefgh\"") != std::string::npos);
    CHECK(t.value.find("name \"abcdefgi\"") == std::string::npos);
}

/// Checks the visited marks around the 64 members that a JsonObject keeps without a heap allocation
/// in DOM mode. For 63, 64 and 65 members: reading every member reports nothing, reading all but
/// the last one reports that one, and an object that was moved from reports nothing while the
/// object it was moved to reports what is left unread. Text mode keeps its marks in a
/// std::vector<bool>, so its reports show what DOM mode must give.
TEST_CASE("json_dom_visited_marks_match_text_mode", "[json]") {
    auto restore_error_log_format = restore_on_out_of_scope<error_log_format_t>(error_log_format);
    error_log_format = error_log_format_t::human_readable;
    for (const auto count : {63, 64, 65}) {
        auto text = std::string("{ \"k0\": 0");
        for (auto i = 1; i < count; ++i) { text += std::format(R"(, "k{}": {})", i, i); }
        text += " }";
        const auto doc = dom_of(text);
        REQUIRE(doc);
        for (const auto unread : {0, 1}) {
            CAPTURE(count, unread);
            const auto report = [&](JsonIn& j) {
                return capture_debugmsg_during([&] {
                    const auto jo = j.get_object();
                    for (auto i = 0; i < count - unread; ++i) {
                        static_cast<void>(jo.get_int(std::format("k{}", i)));
                    }
                });
            };
            auto stream = memory_istream(text);
            auto text_in = JsonIn(stream, std::string("marks.json"));
            auto dom_in = JsonIn(doc, std::string("marks.json"));
            const auto t = report(text_in);
            CHECK(t == report(dom_in));
            CHECK((t.find(std::format("name \"k{}\"", count - 1)) != std::string::npos)
                  == (unread == 1));
        }
        const auto moved = [&](JsonIn& j) {
            return capture_debugmsg_during([&] {
                auto from = j.get_object();
                static_cast<void>(from.get_int("k0"));
                const auto to = std::move(from);
                static_cast<void>(to.get_int("k1"));
            });
        };
        auto stream = memory_istream(text);
        auto text_in = JsonIn(stream, std::string("marks.json"));
        auto dom_in = JsonIn(doc, std::string("marks.json"));
        const auto t = moved(text_in);
        CHECK(t == moved(dom_in));
        CHECK(t.find("name \"k2\"") != std::string::npos);
        CHECK(t.find("name \"k1\"") == std::string::npos);
    }
}

/// Checks that a JsonObject's saved source location reads the same object again in DOM mode,
/// as deferred loading and mapgen do, and that it is marked as a DOM location.
TEST_CASE("json_dom_source_location_reads_the_object_again", "[json]") {
    const auto text = std::string(R"([ { "id": "x", "object": { "n": 7 } } ])");
    const auto doc = dom_of(text);
    REQUIRE(doc);
    auto first = JsonIn(doc, std::string("loc.json"));
    auto ja = first.get_array();
    auto jo = ja.next_object();
    jo.allow_omitted_members();
    const auto loc = jo.get_member_source_location("object");
    CHECK(loc.dom);
    auto second = JsonIn(doc, loc);
    CHECK(second.get_object().get_int("n") == 7);
}
