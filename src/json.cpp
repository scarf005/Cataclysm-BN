#include "json.h"

#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cmath> // pow
#include <cstdint>
#include <cstdio>
#include <cstdlib> // strtoul
#include <cstring> // strcmp
#include <exception>
#include <iterator>
#include <limits>
#include <locale> // ensure user's locale doesn't interfere with output
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <typeinfo>
#include <unordered_set>
#include <utility>
#include <vector>

#include "cached_options.h"
#include "cata_utility.h"
#include "debug.h"
#include "utils/json_dom.h"
#include "utils/memory_stream.h"
#include "utils/string_formatter.h"
#include "utils/string_utils.h"

// JSON parsing and serialization tools for Cataclysm-DDA.
// For documentation, see the included header, json.h.

namespace
{

/// Like std::istream::get(), but reads straight from the buffer while the stream is good.
auto consume_char( std::istream &s ) -> void
{
    if( !s.good() ) {
        s.get();
        return;
    }
    if( s.rdbuf()->sbumpc() == std::char_traits<char>::eof() ) {
        s.setstate( std::ios_base::eofbit | std::ios_base::failbit );
    }
}

/// Like std::istream::get( ch ), but reads straight from the buffer while the stream is good.
auto read_char( std::istream &s, char &ch ) -> void
{
    if( !s.good() ) {
        s.get( ch );
        return;
    }
    const auto c = s.rdbuf()->sbumpc();
    if( c == std::char_traits<char>::eof() ) {
        s.setstate( std::ios_base::eofbit | std::ios_base::failbit );
        return;
    }
    ch = static_cast<char>( c );
}

/// The stream's buffer if it is a memory_streambuf, whose unread bytes can be scanned directly.
auto memory_buffer( std::istream &s ) -> memory_streambuf *
{
    auto *const buf = s.rdbuf();
    if( buf != nullptr && typeid( *buf ) == typeid( memory_streambuf ) ) {
        return static_cast<memory_streambuf *>( buf );
    }
    return nullptr;
}

/// Length of the leading run of `text` for which `pred` holds.
template<typename Pred>
auto run_length( const std::string_view text, Pred pred ) -> size_t
{
    return static_cast<size_t>( std::ranges::find_if_not( text, pred ) - text.begin() );
}

/// Length of the UTF-8 sequence starting `text`, or 0 if get_escaped_or_unicode would reject it.
auto utf8_sequence_length( const std::string_view text ) -> size_t
{
    if( text.empty() ) {
        return 0;
    }
    const auto lead = static_cast<unsigned char>( text.front() );
    const auto [continuations, mask] = [&]() -> std::array<uint32_t, 2> {
        if( lead >= 0xFC )
        {
            return { 5, 0x01 };
        } else if( lead >= 0xF8 )
        {
            return { 4, 0x03 };
        } else if( lead >= 0xF0 )
        {
            return { 3, 0x07 };
        } else if( lead >= 0xE0 )
        {
            return { 2, 0x0f };
        } else if( lead >= 0xC0 )
        {
            return { 1, 0x1f };
        }
        return { 0, 0 };
    }();
    if( continuations == 0 || text.size() <= continuations ) {
        return 0;
    }
    auto unicode = static_cast<uint32_t>( lead & mask );
    for( size_t i = 1; i <= continuations; ++i ) {
        const auto uc = static_cast<unsigned char>( text[i] );
        if( uc < 0x80 || uc >= 0xC0 ) {
            return 0;
        }
        unicode = ( unicode << 6 ) | ( uc & 0x3f );
    }
    return unicode > 0x10FFFF ? 0 : continuations + 1;
}

/// Like `static_cast<bool>( std::istream::get( ch ) )`, but reads straight from the buffer while the stream is good.
auto read_char_ok( std::istream &s, char &ch ) -> bool
{
    read_char( s, ch );
    return !s.fail();
}

} // namespace

static bool is_whitespace( char ch )
{
    // These are all the valid whitespace characters allowed by RFC 4627.
    return ( ch == ' ' || ch == '\n' || ch == '\t' || ch == '\r' );
}

/// Skips comments and the whitespace after each of them in `mem`, which starts at the '/' of a comment.
/// Like JsonIn::eat_whitespace, lets the '\0' after the unread bytes stop each scan.
/// Out of line, so that plain JSON does not pay for it in JsonIn::eat_whitespace.
[[gnu::noinline]] static void skip_comments( JsonIn &jsin, memory_streambuf &mem )
{
    const auto text = mem.unread();
    const auto *const end = text.data() + text.size();
    const auto *next = text.data();
    while( *next == '/' ) {
        const auto *const start = next;
        if( next[1] == '/' ) {
            next = static_cast<const char *>( std::memchr( next + 2, '\n', end - next - 2 ) );
            next = next == nullptr ? end : next + 1;
        } else if( next[1] == '*' ) {
            // Start after "/*", so that "/*/" does not end the comment.
            next += 2;
            while( ( next = static_cast<const char *>( std::memchr( next, '*', end - next ) ) ) != nullptr &&
                   next[1] != '/' ) {
                ++next;
            }
            if( next == nullptr ) {
                mem.advance( start - text.data() );
                jsin.error( "unterminated block comment" );
            }
            next += 2;
        } else {
            mem.advance( start - text.data() );
            jsin.error( "expected '//' or '/*' comment" );
        }
        while( is_whitespace( *next ) ) {
            ++next;
        }
    }
    mem.advance( next - text.data() );
}

/// Skips comments and the whitespace after each of them in `s`, which starts at the '/' of a comment.
[[gnu::noinline]] static void skip_comments( JsonIn &jsin, std::istream &s )
{
    constexpr auto all = std::numeric_limits<std::streamsize>::max();
    do {
        s.get();
        const auto kind = s.get();
        if( kind == '/' ) {
            s.ignore( all, '\n' );
        } else if( kind == '*' ) {
            do {
                s.ignore( all, '*' );
            } while( s.good() && s.peek() != '/' );
            if( s.get() != '/' ) {
                jsin.error( "unterminated block comment" );
            }
        } else {
            jsin.error( "expected '//' or '/*' comment" );
        }
        while( is_whitespace( static_cast<char>( s.peek() ) ) ) {
            consume_char( s );
        }
    } while( s.peek() == '/' );
}

// for parsing \uxxxx escapes
static std::string utf16_to_utf8( uint32_t ch )
{
    char out[5];
    char *buf = out;
    static const unsigned char utf8FirstByte[7] = { 0x00, 0x00, 0xC0, 0xE0, 0xF0, 0xF8, 0xFC };
    int utf8Bytes;
    if( ch < 0x80 ) {
        utf8Bytes = 1;
    } else if( ch < 0x800 ) {
        utf8Bytes = 2;
    } else if( ch < 0x10000 ) {
        utf8Bytes = 3;
    } else if( ch <= 0x10FFFF ) {
        utf8Bytes = 4;
    } else {
        std::stringstream err;
        err << "unknown unicode: " << ch;
        throw std::runtime_error( err.str() );
    }

    buf += utf8Bytes;
    switch( utf8Bytes ) {
        case 4:
            *--buf = ( ch | 0x80 ) & 0xBF;
            ch >>= 6;
        /* fallthrough */
        case 3:
            *--buf = ( ch | 0x80 ) & 0xBF;
            ch >>= 6;
        /* fallthrough */
        case 2:
            *--buf = ( ch | 0x80 ) & 0xBF;
            ch >>= 6;
        /* fallthrough */
        case 1:
            *--buf = ch | utf8FirstByte[utf8Bytes];
    }
    out[utf8Bytes] = '\0';
    return out;
}

namespace
{

/// JsonIn::get_any_number on the text of a number that yyjson accepted. The same steps as text
/// mode give the same double bits and integer overflow. yyjson rejects the inputs for which text
/// mode reports errors, and a separator always follows a number in text mode.
auto number_from_text( const std::string_view text ) -> number_sci_notation
{
    auto ret = number_sci_notation{};
    auto next = size_t{ 0 };
    const auto read = [&]( char &ch ) {
        ch = next < text.size() ? text[next] : ',';
        ++next;
        return true;
    };
    auto ch = '\0';
    auto mod_e = 0;
    read( ch );
    ret.negative = ch == '-';
    if( ret.negative ) {
        read( ch );
    }
    if( ch == '0' ) {
        read( ch );
    }
    while( ch >= '0' && ch <= '9' ) {
        ret.integral *= 10;
        ret.integral += ( ch - '0' );
        read( ch );
    }
    if( ch == '.' ) {
        while( read( ch ) && ch >= '0' && ch <= '9' ) {
            ret.fract *= 10;
            ret.fract += ( ch - '0' );
            mod_e -= 1;
        }
    }
    if( ch == 'e' || ch == 'E' ) {
        read( ch );
        const auto neg = ch == '-';
        if( neg || ch == '+' ) {
            read( ch );
        }
        while( ch >= '0' && ch <= '9' ) {
            ret.integral_exp *= 10;
            ret.integral_exp += ( ch - '0' );
            read( ch );
        }
        if( neg ) {
            ret.integral_exp *= -1;
        }
    }
    ret.fract_exp += ret.integral_exp + mod_e;
    return ret;
}

/// The first character of `v` in the source text.
auto first_char( const yyjson_val *const v ) -> char
{
    switch( unsafe_yyjson_get_type( v ) ) {
        case YYJSON_TYPE_OBJ:
            return '{';
        case YYJSON_TYPE_ARR:
            return '[';
        case YYJSON_TYPE_STR:
            return '"';
        case YYJSON_TYPE_NULL:
            return 'n';
        case YYJSON_TYPE_BOOL:
            return unsafe_yyjson_get_bool( v ) ? 't' : 'f';
        case YYJSON_TYPE_RAW:
            return unsafe_yyjson_get_raw( v )[0];
        default:
            return '?';
    }
}

} // namespace

// Defined here rather than in utils/json_dom.cpp, so that the member lookups below can inline it.
// It reads the first and the last 8 bytes (4 bytes, or 3 single bytes, for shorter names) instead
// of every byte: equal hashes are always checked by comparing the names.
auto json_dom_key_hash( const std::string_view name ) -> uint32_t
{
    const auto n = name.size();
    const auto *const p = name.data();
    auto first = uint64_t{ 0 };
    auto last = uint64_t{ 0 };
    if( n >= 8 ) {
        std::memcpy( &first, p, 8 );
        std::memcpy( &last, p + n - 8, 8 );
    } else if( n >= 4 ) {
        auto a = uint32_t{ 0 };
        auto b = uint32_t{ 0 };
        std::memcpy( &a, p, 4 );
        std::memcpy( &b, p + n - 4, 4 );
        first = a;
        last = b;
    } else if( n > 0 ) {
        const auto byte = [&]( const size_t i ) {
            return uint64_t{ static_cast<unsigned char>( p[i] ) };
        };
        first = byte( 0 ) | byte( n / 2 ) << 8 | byte( n - 1 ) << 16;
    }
    auto h = ( first * 0x9E3779B97F4A7C15 ) ^ std::rotl( last * 0xBF58476D1CE4E5B9, 31 ) ^
             ( n * 0x94D049BB133111EB );
    h ^= h >> 32;
    h *= 0x9E3779B97F4A7C15;
    return static_cast<uint32_t>( h >> 32 );
}

/// JsonIn in DOM mode, see json.h.
struct json_dom_access {
    static constexpr auto before = 0;
    static constexpr auto at = 1;
    static constexpr auto open = 2;
    static constexpr auto close = 3;

    static auto make( const uint32_t idx, const int kind ) -> int {
        return static_cast<int>( idx * 4 ) + kind;
    }
    static auto index_of( const int pos ) -> uint32_t {
        return static_cast<uint32_t>( pos ) >> 2;
    }
    static auto kind_of( const int pos ) -> int {
        return pos & 3;
    }
    static auto end_pos( const JsonIn &in ) -> int {
        return make( in.dom->count, before );
    }
    static auto any_value( const void * /*val*/ ) -> bool {
        return true;
    }

    static auto val( const json_dom_doc &doc, const uint32_t idx ) -> const yyjson_val * { // *NOPAD*
        return doc.root + idx;
    }
    /// The index after the value and everything in it.
    static auto subtree_end( const json_dom_doc &doc, const uint32_t idx ) -> uint32_t {
        const auto *const v = val( doc, idx );
        return unsafe_yyjson_is_ctn( v ) ? idx + static_cast<uint32_t>( v->uni.ofs / sizeof(
                    yyjson_val ) ) :
               idx + 1;
    }
    static auto parent_of( const json_dom_doc &doc, const uint32_t idx ) -> uint32_t {
        return doc.parent[idx] & ~json_dom_doc::key_bit;
    }
    static auto is_key( const json_dom_doc &doc, const uint32_t idx ) -> bool {
        return ( doc.parent[idx] & json_dom_doc::key_bit ) != 0;
    }

    /// Whether the position is past the root, setting the eof bit like a text-mode peek there.
    static auto at_end( JsonIn &in ) -> bool {
        if( in.dom_fail ) {
            return true;
        }
        if( in.dom_pos >= end_pos( in ) ) {
            in.dom_eof = true;
            return true;
        }
        return false;
    }

    static auto eat_whitespace( JsonIn &in ) -> void {
        if( at_end( in ) ) {
            return;
        }
        const auto kind = kind_of( in.dom_pos );
        if( kind == before || kind == open ) {
            ++in.dom_pos;
        }
    }

    /// The value at the position after whitespace, or nullptr at a closing bracket or the end.
    static auto value_here( JsonIn &in ) -> const yyjson_val * { // *NOPAD*
        eat_whitespace( in );
        if( in.dom_eof || in.dom_fail || kind_of( in.dom_pos ) != at ) {
            return nullptr;
        }
        return val( *in.dom, index_of( in.dom_pos ) );
    }

    /// Moves past value `idx` and the comma after it, like JsonIn::end_value in text mode.
    static auto advance_past( JsonIn &in, const uint32_t idx ) -> void {
        const auto &doc = *in.dom;
        const auto parent = parent_of( doc, idx );
        if( parent == json_dom_doc::no_parent ) {
            in.dom_pos = end_pos( in );
            in.dom_eof = true;
            in.ate_separator = false;
            return;
        }
        const auto next = subtree_end( doc, idx );
        if( next < subtree_end( doc, parent ) ) {
            in.dom_pos = make( next, before );
            in.ate_separator = true;
        } else {
            in.dom_pos = make( parent, close );
            in.ate_separator = false;
        }
    }

    static auto byte_offset( const JsonIn &in, const int pos ) -> int {
        const auto &doc = *in.dom;
        if( pos < 0 || pos >= end_pos( in ) ) {
            return static_cast<int>( doc.text.size() );
        }
        const auto &offsets = doc.offsets();
        const auto idx = index_of( pos );
        switch( kind_of( pos ) ) {
            case before:
                return offsets.before[idx];
            case at:
                return offsets.at[idx];
            case open:
                return offsets.at[idx] + 1;
            default:
                return offsets.close[idx];
        }
    }

    /// Puts `twin`, a text-mode reader of the document's text, where `in` is.
    static auto place_twin( const JsonIn &in, JsonIn &twin ) -> void {
        twin.path = in.path;
        if( in.dom_eof ) {
            twin.seek( static_cast<int>( in.dom->text.size() ) );
            twin.stream->peek();
        } else {
            twin.seek( byte_offset( in, in.dom_pos ) );
        }
        if( in.dom_fail ) {
            twin.stream->setstate( std::ios_base::failbit );
        }
        twin.ate_separator = in.ate_separator;
    }

    /// Runs `op` on a text-mode reader at the same place, which throws the error of text mode.
    template<typename Op>
    [[noreturn]] static auto replay( JsonIn &in, Op &&op ) -> void {
        auto stream = memory_istream( in.dom->text );
        auto twin = JsonIn( stream );
        place_twin( in, twin );
        // Text mode moves to the end of the file after an error, or keeps a stream that is not good,
        // with the separator state of what it read.
        const auto after_error = [&]() {
            in.dom_pos = end_pos( in );
            in.dom_eof = twin.stream->eof();
            in.dom_fail = twin.stream->fail();
            in.ate_separator = twin.ate_separator;
        };
        try {
            op( twin );
        } catch( const JsonError & ) {
            after_error();
            throw;
        }
        after_error();
        throw JsonError( "JsonIn DOM mode found no error that text mode reports at " +
                         twin.line_number() );
    }

    static auto line_number( JsonIn &in, const int offset_modifier ) -> std::string {
        auto stream = memory_istream( in.dom->text );
        auto twin = JsonIn( stream );
        place_twin( in, twin );
        return twin.line_number( offset_modifier );
    }

    static auto tell( JsonIn &in ) -> int {
        if( in.dom_eof || in.dom_fail ) {
            in.dom_fail = true;
            return -1;
        }
        return in.dom_pos;
    }

    static auto seek( JsonIn &in, const int pos ) -> void {
        in.dom_eof = false;
        in.dom_fail = false;
        in.ate_separator = false;
        if( pos < 0 || pos > end_pos( in ) ) {
            in.dom_fail = true;
            return;
        }
        in.dom_pos = pos;
    }

    static auto peek( JsonIn &in ) -> char {
        if( at_end( in ) ) {
            return static_cast<char>( EOF );
        }
        const auto idx = index_of( in.dom_pos );
        const auto *const v = val( *in.dom, idx );
        const auto kind = kind_of( in.dom_pos );
        if( kind == open || kind == close ) {
            return unsafe_yyjson_is_obj( v ) ? '}' : ']';
        }
        return first_char( v );
    }

    static auto uneat_whitespace( JsonIn &in ) -> void {
        if( in.dom_eof || in.dom_fail || in.dom_pos >= end_pos( in ) ) {
            return;
        }
        const auto idx = index_of( in.dom_pos );
        const auto kind = kind_of( in.dom_pos );
        if( kind == at ) {
            in.dom_pos = make( idx, before );
        } else if( kind == close && unsafe_yyjson_get_len( val( *in.dom, idx ) ) == 0 ) {
            in.dom_pos = make( idx, open );
        }
    }

    /// start_array or start_object. False when the value is not of that type.
    static auto start_container( JsonIn &in, const bool object ) -> bool {
        const auto *const v = value_here( in );
        if( v == nullptr || ( object ? !unsafe_yyjson_is_obj( v ) : !unsafe_yyjson_is_arr( v ) ) ) {
            return false;
        }
        const auto idx = index_of( in.dom_pos );
        in.dom_pos = unsafe_yyjson_get_len( v ) == 0 ? make( idx, open ) : make( idx + 1, before );
        in.ate_separator = false;
        return true;
    }

    /// end_array or end_object.
    static auto end_container( JsonIn &in, const bool object ) -> bool {
        eat_whitespace( in );
        if( in.dom_eof || in.dom_fail || kind_of( in.dom_pos ) != close ) {
            return false;
        }
        const auto idx = index_of( in.dom_pos );
        if( unsafe_yyjson_is_obj( val( *in.dom, idx ) ) != object ) {
            return false;
        }
        advance_past( in, idx );
        return true;
    }

    /// The value here if `pred` holds for it, after which the caller moves past it.
    template<typename Pred>
    static auto value_if( JsonIn &in, Pred pred ) -> const yyjson_val * { // *NOPAD*
        const auto *const v = value_here( in );
        return v != nullptr && pred( v ) ? v : nullptr;
    }

    static auto get_string( JsonIn &in ) -> std::string {
        const auto *const v = value_if( in, unsafe_yyjson_is_str );
        if( v == nullptr ) {
            replay( in, []( JsonIn & twin ) {
                twin.get_string();
            } );
        }
        auto s = std::string( unsafe_yyjson_get_str( v ), unsafe_yyjson_get_len( v ) );
        advance_past( in, index_of( in.dom_pos ) );
        return s;
    }

    static auto get_member_name( JsonIn &in ) -> std::string {
        const auto *const v = value_here( in );
        const auto idx = index_of( in.dom_pos );
        if( v == nullptr || !is_key( *in.dom, idx ) ) {
            replay( in, []( JsonIn & twin ) {
                twin.get_member_name();
            } );
        }
        auto s = std::string( unsafe_yyjson_get_str( v ), unsafe_yyjson_get_len( v ) );
        in.dom_pos = make( idx + 1, before );
        in.ate_separator = true;
        return s;
    }

    static auto get_bool( JsonIn &in ) -> bool {
        const auto *const v = value_if( in, unsafe_yyjson_is_bool );
        if( v == nullptr ) {
            replay( in, []( JsonIn & twin ) {
                twin.get_bool();
            } );
        }
        advance_past( in, index_of( in.dom_pos ) );
        return unsafe_yyjson_get_bool( v );
    }

    static auto get_any_number( JsonIn &in ) -> number_sci_notation {
        const auto *const v = value_if( in, unsafe_yyjson_is_raw );
        if( v == nullptr ) {
            replay( in, []( JsonIn & twin ) {
                twin.get_any_number();
            } );
        }
        const auto n = number_from_text( { unsafe_yyjson_get_raw( v ), unsafe_yyjson_get_len( v ) } );
        advance_past( in, index_of( in.dom_pos ) );
        return n;
    }

    template<typename Pred>
    static auto test( JsonIn &in, Pred pred ) -> bool {
        return value_if( in, pred ) != nullptr;
    }

    /// Moves past the value here if `pred` holds for it, else throws the error of `op` in text mode.
    template<typename Pred, typename Op>
    static auto skip_if( JsonIn &in, Pred pred, Op &&op ) -> void {
        if( value_if( in, pred ) == nullptr ) {
            replay( in, op );
        }
        advance_past( in, index_of( in.dom_pos ) );
    }

    static auto skip_member( JsonIn &in ) -> void {
        const auto *const v = value_here( in );
        const auto idx = index_of( in.dom_pos );
        if( v == nullptr || !is_key( *in.dom, idx ) ) {
            replay( in, []( JsonIn & twin ) {
                twin.skip_member();
            } );
        }
        advance_past( in, idx + 1 );
    }

    static auto substr( JsonIn &in, const size_t pos, const size_t len ) -> std::string {
        const auto end = len == std::string::npos ? end_pos( in ) :
                         static_cast<int>( std::min<size_t>( pos + len, end_pos( in ) ) );
        const auto from = byte_offset( in, static_cast<int>( pos ) );
        const auto to = byte_offset( in, end );
        // Text mode leaves the stream after what it read.
        in.dom_pos = end;
        in.dom_eof = false;
        return in.dom->text.substr( from, std::max( to - from, 0 ) );
    }

    /// The text from position `from` to position `to`, for JsonObject::str() and JsonArray::str().
    /// DOM positions do not grow with the byte offset (the end of a last member is the closing
    /// bracket of its parent, which has a smaller index), so substr() with a length does not fit.
    static auto text_between( JsonIn &in, const int from, const int to ) -> std::string {
        const auto first = byte_offset( in, from );
        const auto last = byte_offset( in, to );
        // Text mode leaves the stream after what it read.
        in.dom_pos = to < 0 ? end_pos( in ) : to;
        in.dom_eof = false;
        in.dom_fail = false;
        return in.dom->text.substr( first, std::max( last - first, 0 ) );
    }

    /// The bit of a member name hash in the name filter of a JsonObject.
    static auto filter_bit( const uint32_t hash ) -> uint64_t {
        return uint64_t{ 1 } << ( hash >> 26 );
    }

    static auto key_view( const json_dom_doc &doc, const uint32_t key ) -> std::string_view {
        const auto *const k = val( doc, key );
        return { unsafe_yyjson_get_str( k ), unsafe_yyjson_get_len( k ) };
    }

    /// The key index of the first member whose name an earlier member has, from the list that the
    /// parse worker made (stage 3 step b) or else by comparing the names here.
    static auto first_duplicate( const json_dom_doc &doc, const uint32_t object,
                                 const size_t count ) -> std::optional<uint32_t> {
        if( !doc.duplicates_known ) {
            return json_dom_first_duplicate( doc, object, count );
        }
        const auto found = std::ranges::lower_bound( doc.duplicates, object, std::less<>(),
                           &json_dom_duplicate::object );
        if( found == doc.duplicates.end() || found->object != object ) {
            return std::nullopt;
        }
        return found->key;
    }

    /// JsonObject( JsonIn & ) in DOM mode: checks the members without copying their names.
    static auto read_object( JsonObject &jo ) -> void {
        auto &in = *jo.jsin;
        const auto *const v = value_here( in );
        if( v == nullptr || !unsafe_yyjson_is_obj( v ) ) {
            replay( in, []( JsonIn & twin ) {
                twin.start_object();
            } );
        }
        const auto &doc = *in.dom;
        const auto idx = index_of( in.dom_pos );
        jo.dom_object = idx;
        jo.member_count = unsafe_yyjson_get_len( v );
        jo.positions_ready = jo.member_count == 0;
        if( !doc.member_block.empty() ) {
            jo.dom_members = doc.members.data() + doc.member_block[idx];
            for( const auto &member : std::span( jo.dom_members, jo.member_count ) ) {
                jo.dom_mask |= filter_bit( member.hash );
            }
        }
        if( const auto dup = first_duplicate( doc, idx, jo.member_count ) ) {
            // Where text mode is when it finds the duplicate: after the name.
            in.dom_pos = make( *dup + 1, before );
            in.ate_separator = true;
            in.error( "duplicate entry in json object" );
        }
        advance_past( in, idx );
    }

    static auto find_member( const JsonObject &jo, const std::string_view name ) ->
    std::optional<json_member_ref> {
        const auto &doc = *jo.jsin->dom;
        if( jo.dom_members != nullptr ) {
            const auto hash = json_dom_key_hash( name );
            if( ( jo.dom_mask & filter_bit( hash ) ) == 0 ) {
                return std::nullopt;
            }
            for( size_t slot = 0; slot < jo.member_count; ++slot ) {
                const auto &member = jo.dom_members[slot];
                if( member.hash == hash && key_view( doc, member.key ) == name ) {
                    return json_member_ref{ .offset = make( member.key + 1, before ), .slot = slot };
                }
            }
            return std::nullopt;
        }
        auto key = jo.dom_object + 1;
        for( size_t slot = 0; slot < jo.member_count; ++slot ) {
            if( key_view( doc, key ) == name ) {
                return json_member_ref{ .offset = make( key + 1, before ), .slot = slot };
            }
            key = subtree_end( doc, key + 1 );
        }
        return std::nullopt;
    }

    /// JsonArray( JsonIn & ) in DOM mode: no element positions, see JsonArray::position.
    static auto read_array( JsonArray &ja ) -> void {
        auto &in = *ja.jsin;
        const auto *const v = value_here( in );
        if( v == nullptr || !unsafe_yyjson_is_arr( v ) ) {
            replay( in, []( JsonIn & twin ) {
                twin.start_array();
            } );
        }
        const auto idx = index_of( in.dom_pos );
        ja.element_count = unsafe_yyjson_get_len( v );
        ja.dom_first = idx + 1;
        ja.dom_cursor = 0;
        ja.dom_cursor_value = idx + 1;
        advance_past( in, idx );
    }

    static auto array_position( const JsonArray &ja, const size_t i ) -> int {
        const auto &doc = *ja.jsin->dom;
        if( i < ja.dom_cursor ) {
            ja.dom_cursor = 0;
            ja.dom_cursor_value = ja.dom_first;
        }
        for( ; ja.dom_cursor < i; ++ja.dom_cursor ) {
            ja.dom_cursor_value = subtree_end( doc, ja.dom_cursor_value );
        }
        // Text mode stores where the element starts, after whitespace.
        return make( ja.dom_cursor_value, at );
    }

    /// The members of `jo` sorted by name, as text mode keeps them.
    static auto fill_positions( const JsonObject &jo ) -> void {
        const auto &doc = *jo.jsin->dom;
        jo.positions.clear();
        jo.positions.reserve( jo.member_count );
        auto key = jo.dom_object + 1;
        for( size_t slot = 0; slot < jo.member_count; ++slot ) {
            jo.positions.push_back( { .name = std::string( key_view( doc, key ) ), .offset = make( key + 1, before ), .slot = slot } );
            key = subtree_end( doc, key + 1 );
        }
        std::ranges::sort( jo.positions, std::less<>(), &json_member_position::name );
        jo.positions_ready = true;
    }
};

JsonIn::JsonIn( std::shared_ptr<const json_dom_doc> doc, const std::string &path )
    : stream( nullptr ), path( make_shared_fast<std::string>( path ) ), dom( std::move( doc ) )
{
}

JsonIn::JsonIn( std::shared_ptr<const json_dom_doc> doc, const json_source_location &loc )
    : stream( nullptr ), path( loc.path ), dom( std::move( doc ) )
{
    seek( loc.offset );
}

auto JsonIn::source_offset() -> int
{
    const auto pos = tell();
    return dom && pos >= 0 ? json_dom_access::byte_offset( *this, pos ) : pos;
}

json_visited_marks::json_visited_marks( const size_t count, const bool in_place ) : count_( count )
{
    if( !in_place || count > 64 ) {
        heap_.assign( count, false );
    }
}

json_visited_marks::json_visited_marks( json_visited_marks &&other ) noexcept
    : count_( std::exchange( other.count_, 0 ) ), bits_( std::exchange( other.bits_, 0 ) ),
      heap_( std::exchange( other.heap_, {} ) )
{
}

auto json_visited_marks::operator=( json_visited_marks &&
                                    other ) noexcept -> json_visited_marks & // *NOPAD*
{
    count_ = std::exchange( other.count_, 0 );
    bits_ = std::exchange( other.bits_, 0 );
    heap_ = std::exchange( other.heap_, {} );
    return *this;
}

auto json_visited_marks::set( const size_t slot ) -> void
{
    if( slot >= count_ ) {
        return;
    }
    if( heap_.empty() ) {
        bits_ |= uint64_t{ 1 } << slot;
    } else {
        heap_[slot] = true;
    }
}

auto json_visited_marks::test( const size_t slot ) const -> bool
{
    if( slot >= count_ ) {
        return false;
    }
    return heap_.empty() ? ( ( bits_ >> slot ) & 1 ) != 0 : static_cast<bool>( heap_[slot] );
}

auto json_visited_marks::all() const -> bool
{
    if( !heap_.empty() ) {
        return std::ranges::all_of( heap_, std::identity() );
    }
    return count_ == 64 ? bits_ == ~uint64_t{ 0 } :
           bits_ == ( uint64_t{ 1 } << count_ ) - 1;
}

/* class JsonObject
 * represents a JSON object,
 * providing access to the underlying data.
 */
JsonObject::JsonObject( JsonIn &j )
{
    jsin = &j;
    start = jsin->tell();
    if( j.is_dom() ) {
        json_dom_access::read_object( *this );
    } else {
        // cache the position of the value for each member
        jsin->start_object();
        while( !jsin->end_object() ) {
            auto n = jsin->get_member_name();
            const auto p = jsin->tell();
            const auto iter = std::ranges::lower_bound( positions, n, std::less<>(),
                              &json_member_position::name );
            if( iter != positions.end() && iter->name == n ) {
                j.error( "duplicate entry in json object" );
            }
            positions.insert( iter, json_member_position{ .name = std::move( n ), .offset = p } );
            jsin->skip_value();
        }
        for( size_t i = 0; i < positions.size(); ++i ) {
            positions[i].slot = i;
        }
        member_count = positions.size();
    }
#ifndef CATA_IN_TOOL
    visited_members = json_visited_marks( member_count, j.is_dom() && json_dom_stage3().object );
#endif
    end_ = jsin->tell();
    final_separator = jsin->get_ate_separator();
}

auto JsonObject::find_member( const std::string &name ) const -> std::optional<json_member_ref>
{
    if( !positions_ready || dom_members != nullptr ) {
        return json_dom_access::find_member( *this, name );
    }
    const auto iter = std::ranges::lower_bound( positions, name, std::less<>(),
                      &json_member_position::name );
    if( iter != positions.end() && iter->name == name ) {
        return json_member_ref{ .offset = iter->offset, .slot = iter->slot };
    }
    return std::nullopt;
}

auto JsonObject::sorted_positions() const -> const std::vector<json_member_position> & // *NOPAD*
{
    if( !positions_ready ) {
        json_dom_access::fill_positions( *this );
    }
    return positions;
}

void JsonObject::mark_visited_at( const size_t index ) const
{
#ifndef CATA_IN_TOOL
    visited_members.set( index );
#else
    static_cast<void>( index );
#endif
}

void JsonObject::mark_visited( const std::string &name ) const
{
    if( const auto member = find_member( name ) ) {
        mark_visited_at( member->slot );
    }
}

void JsonObject::report_unvisited() const
{
#ifndef CATA_IN_TOOL
    if(
        json_report_strict
        && report_unvisited_members
        && !reported_unvisited_members
        && !std::uncaught_exceptions()
    ) {
        reported_unvisited_members = true;
        if( visited_members.all() ) {
            return;
        }
        for( const auto &member : sorted_positions() ) {
            const auto &name = member.name;
            if( !visited_members.test( member.slot ) && !name.starts_with( "//" ) ) {
                try {
                    throw_error( string_format( "Invalid or misplaced field name \"%s\" in JSON data", name ), name );
                } catch( const JsonError &e ) {
                    debugmsg( "(json-error)\n%s", e.what() );
                }
            }
        }
    }
#endif
}

void JsonObject::finish()
{
    report_unvisited();
    if( jsin && jsin->good() ) {
        jsin->seek( end_ );
        jsin->set_ate_separator( final_separator );
    }
}

size_t JsonObject::size() const
{
    return member_count;
}
bool JsonObject::empty() const
{
    return member_count == 0;
}

void JsonObject::allow_omitted_members() const
{
#ifndef CATA_IN_TOOL
    report_unvisited_members = false;
#endif
}

int JsonObject::verify_position( const std::string &name,
                                 const bool throw_exception ) const
{
    if( !jsin ) {
        if( throw_exception ) {
            throw JsonError( std::string( "member lookup on empty object: " ) + name );
        }
        // 0 is always the opening brace,
        // so it will never indicate a valid member position
        return 0;
    }
    const auto member = find_member( name );
    if( !member ) {
        if( throw_exception ) {
            jsin->seek( start );
            jsin->error( "member not found: " + name );
        }
        // 0 is always the opening brace,
        // so it will never indicate a valid member position
        return 0;
    }
    return member->offset;
}

auto JsonObject::visit_member( const std::string &name ) const -> int
{
    if( dom_members == nullptr ) {
        // Text mode and DOM mode without the member index: a lookup for the position and another
        // one for the visited mark.
        const auto pos = verify_position( name, false );
        if( pos != 0 ) {
            mark_visited( name );
        }
        return pos;
    }
    const auto member = find_member( name );
    if( !member ) {
        return 0;
    }
    mark_visited_at( member->slot );
    return member->offset;
}

bool JsonObject::has_member( const std::string &name ) const
{
    return find_member( name ).has_value();
}

std::string JsonObject::line_number() const
{
    jsin->seek( start );
    return jsin->line_number();
}

std::string JsonObject::str() const
{
    // If we're getting the string form, we might be re-parsing later, so don't
    // complain about unvisited members.
    allow_omitted_members();

    // DOM positions do not grow with the byte offset: the end of a last member is the closing
    // bracket of its parent, which has a smaller index. `end_` is -1 only at the end of the file.
    if( jsin && jsin->is_dom() && end_ >= 0 ) {
        return json_dom_access::text_between( *jsin, start, end_ );
    } else if( jsin && !jsin->is_dom() && end_ >= start ) {
        return jsin->substr( start, end_ - start );
    } else {
        return "{}";
    }
}

void JsonObject::throw_error( const std::string &err, const std::string &name ) const
{
    if( !jsin ) {
        throw JsonError( err );
    }
    jsin->seek( verify_position( name, false ) );
    jsin->error( err );
}

void JsonArray::string_error( const std::string &err, int idx, int offset )
{
    if( jsin && idx >= 0 && static_cast<size_t>( idx ) < element_count ) {
        jsin->seek( position( idx ) );
        jsin->string_error( err, offset );
    } else {
        throw_error( err );
    }
}

void JsonArray::throw_error( const std::string &err )
{
    if( !jsin ) {
        throw JsonError( err );
    }
    jsin->error( err );
}

void JsonArray::throw_error( const std::string &err, int idx )
{
    if( !jsin ) {
        throw JsonError( err );
    }
    if( idx >= 0 && size_t( idx ) < element_count ) {
        jsin->seek( position( idx ) );
    }
    jsin->error( err );
}

void JsonObject::throw_error( const std::string &err ) const
{
    if( !jsin ) {
        throw JsonError( err );
    }
    jsin->error( err );
}

void JsonObject::show_warning( const std::string &err, bool debug ) const
{
#ifndef CATA_IN_TOOL
    try {
        throw_error( err );
    } catch( const std::exception &e ) {
        debugmsg_of( debug ? DL::Debug : DL::Error, "%s", e.what() );
    }
#else
    ( void )err;
    ( void )debug;
#endif // CATA_IN_TOOL
}

void JsonObject::show_warning( const std::string &err, const std::string &name,
                               const bool debug ) const
{
#ifndef CATA_IN_TOOL
    try {
        throw_error( err, name );
    } catch( const std::exception &e ) {
        debugmsg_of( debug ? DL::Debug : DL::Error, "%s", e.what() );
    }
#else
    ( void )err;
    ( void )name;
    ( void )debug;
#endif // CATA_IN_TOOL
}

void JsonArray::show_warning( const std::string &err, const bool debug )
{
#ifndef CATA_IN_TOOL
    try {
        throw_error( err );
    } catch( const std::exception &e ) {
        debugmsg_of( debug ? DL::Debug : DL::Error, "%s", e.what() );
    }
#else
    ( void )err;
    ( void )debug;
#endif // CATA_IN_TOOL
}

void JsonArray::show_warning( const std::string &err, int idx, const bool debug )
{
#ifndef CATA_IN_TOOL
    try {
        throw_error( err, idx );
    } catch( const std::exception &e ) {
        debugmsg_of( debug ? DL::Debug : DL::Error, "%s", e.what() );
    }
#else
    ( void )err;
    ( void )idx;
    ( void )debug;
#endif // CATA_IN_TOOL
}

void JsonValue::show_warning( const std::string &err, const bool debug ) const
{
#ifndef CATA_IN_TOOL
    try {
        throw_error( err );
    } catch( const std::exception &e ) {
        debugmsg_of( debug ? DL::Debug : DL::Error, "%s", e.what() );
    }
#else
    ( void )err;
    ( void )debug;
#endif // CATA_IN_TOOL
}

JsonIn *JsonObject::get_raw( const std::string &name ) const
{
    const auto visited = visit_member( name );
    const auto pos = visited ? visited : verify_position( name );
    jsin->seek( pos );
    return jsin;
}

auto JsonObject::get_member_source_location( const std::string &name ) const -> json_source_location
{
    const auto visited = visit_member( name );
    const auto pos = visited ? visited : verify_position( name );
    auto loc = json_source_location{ .path = jsin->get_path(), .offset = pos, .dom = jsin->is_dom() };
    if( !loc.path ) {
        jsin->seek( pos );
        jsin->error( "JsonObject::get_member_source_location called but the path is unknown" );
    }
    return loc;
}

json_source_location JsonObject::get_source_location() const
{
    if( !jsin ) {
        throw JsonError( "JsonObject::get_source_location called when stream is null" );
    }
    json_source_location loc;
    loc.path = jsin->get_path();
    loc.dom = jsin->is_dom();
    if( !loc.path ) {
        jsin->seek( start );
        jsin->error( "JsonObject::get_source_location called but the path is unknown" );
    }
    loc.offset = start;
    return loc;
}

/* returning values by name */

bool JsonObject::get_bool( const std::string &name ) const
{
    return get_member( name ).get_bool();
}

bool JsonObject::get_bool( const std::string &name, const bool fallback ) const
{
    const auto pos = visit_member( name );
    if( !pos ) {
        return fallback;
    }
    jsin->seek( pos );
    return jsin->get_bool();
}

int JsonObject::get_int( const std::string &name ) const
{
    return get_member( name ).get_int();
}

int JsonObject::get_int( const std::string &name, const int fallback ) const
{
    const auto pos = visit_member( name );
    if( !pos ) {
        return fallback;
    }
    jsin->seek( pos );
    return jsin->get_int();
}

double JsonObject::get_float( const std::string &name ) const
{
    return get_member( name ).get_float();
}

double JsonObject::get_float( const std::string &name, const double fallback ) const
{
    const auto pos = visit_member( name );
    if( !pos ) {
        return fallback;
    }
    jsin->seek( pos );
    return jsin->get_float();
}

std::string JsonObject::get_string( const std::string &name ) const
{
    return get_member( name ).get_string();
}

std::string JsonObject::get_string( const std::string &name, const std::string &fallback ) const
{
    const auto pos = visit_member( name );
    if( !pos ) {
        return fallback;
    }
    jsin->seek( pos );
    return jsin->get_string();
}

/* returning containers by name */

JsonArray JsonObject::get_array( const std::string &name ) const
{
    const auto pos = visit_member( name );
    if( !pos ) {
        return JsonArray();
    }
    jsin->seek( pos );
    return JsonArray( *jsin );
}

std::vector<int> JsonObject::get_int_array( const std::string &name ) const
{
    std::vector<int> ret;
    for( const int entry : get_array( name ) ) {
        ret.push_back( entry );
    }
    return ret;
}

std::vector<std::string> JsonObject::get_string_array( const std::string &name ) const
{
    std::vector<std::string> ret;
    for( const std::string entry : get_array( name ) ) {
        ret.push_back( entry );
    }
    return ret;
}

JsonObject JsonObject::get_object( const std::string &name ) const
{
    const auto pos = visit_member( name );
    if( !pos ) {
        return JsonObject();
    }
    jsin->seek( pos );
    return jsin->get_object();
}

/* non-fatal member existence and type testing */

bool JsonObject::has_null( const std::string &name ) const
{
    const auto pos = visit_member( name );
    if( !pos ) {
        return false;
    }
    jsin->seek( pos );
    return jsin->test_null();
}

bool JsonObject::has_bool( const std::string &name ) const
{
    int pos = verify_position( name, false );
    if( !pos ) {
        return false;
    }
    jsin->seek( pos );
    return jsin->test_bool();
}

bool JsonObject::has_number( const std::string &name ) const
{
    int pos = verify_position( name, false );
    if( !pos ) {
        return false;
    }
    jsin->seek( pos );
    return jsin->test_number();
}

bool JsonObject::has_string( const std::string &name ) const
{
    int pos = verify_position( name, false );
    if( !pos ) {
        return false;
    }
    jsin->seek( pos );
    return jsin->test_string();
}

bool JsonObject::has_array( const std::string &name ) const
{
    int pos = verify_position( name, false );
    if( !pos ) {
        return false;
    }
    jsin->seek( pos );
    return jsin->test_array();
}

bool JsonObject::has_object( const std::string &name ) const
{
    int pos = verify_position( name, false );
    if( !pos ) {
        return false;
    }
    jsin->seek( pos );
    return jsin->test_object();
}

/* class JsonArray
 * represents a JSON array,
 * providing access to the underlying data.
 */
JsonArray::JsonArray( JsonIn &j )
{
    jsin = &j;
    start = jsin->tell();
    index = 0;
    if( j.is_dom() ) {
        json_dom_access::read_array( *this );
    } else {
        // cache the position of each element
        jsin->start_array();
        while( !jsin->end_array() ) {
            positions.push_back( jsin->tell() );
            jsin->skip_value();
        }
        element_count = positions.size();
    }
    end_ = jsin->tell();
    final_separator = jsin->get_ate_separator();
}

JsonArray::JsonArray( const JsonArray &ja )
{
    jsin = ja.jsin;
    start = ja.start;
    index = 0;
    positions = ja.positions;
    element_count = ja.element_count;
    dom_first = ja.dom_first;
    dom_cursor = ja.dom_cursor;
    dom_cursor_value = ja.dom_cursor_value;
    end_ = ja.end_;
    final_separator = ja.final_separator;
}

JsonArray &JsonArray::operator=( const JsonArray &ja )
{
    jsin = ja.jsin;
    start = ja.start;
    index = 0;
    positions = ja.positions;
    element_count = ja.element_count;
    dom_first = ja.dom_first;
    dom_cursor = ja.dom_cursor;
    dom_cursor_value = ja.dom_cursor_value;
    end_ = ja.end_;
    final_separator = ja.final_separator;

    return *this;
}

void JsonArray::finish()
{
    if( jsin && jsin->good() ) {
        jsin->seek( end_ );
        jsin->set_ate_separator( final_separator );
    }
}

bool JsonArray::has_more() const
{
    return index < element_count;
}
size_t JsonArray::size() const
{
    return element_count;
}
bool JsonArray::empty()
{
    return element_count == 0;
}

auto JsonArray::position( const size_t i ) const -> int
{
    if( !jsin->is_dom() ) {
        return static_cast<int>( positions[i] );
    }
    return json_dom_access::array_position( *this, i );
}

std::string JsonArray::str()
{
    if( jsin && jsin->is_dom() ) {
        return json_dom_access::text_between( *jsin, start, end_ );
    } else if( jsin ) {
        return jsin->substr( start, end_ - start );
    } else {
        return "[]";
    }
}

void JsonArray::verify_index( const size_t i ) const
{
    if( !jsin ) {
        throw JsonError( "tried to access empty array." );
    } else if( i >= element_count ) {
        jsin->seek( start );
        std::stringstream err;
        err << "bad index value: " << i;
        jsin->error( err.str() );
    }
}

/* iterative access */

JsonValue JsonArray::next()
{
    verify_index( index );
    return JsonValue( *jsin, position( index++ ) );
}

bool JsonArray::next_bool()
{
    verify_index( index );
    jsin->seek( position( index++ ) );
    return jsin->get_bool();
}

int JsonArray::next_int()
{
    verify_index( index );
    jsin->seek( position( index++ ) );
    return jsin->get_int();
}

double JsonArray::next_float()
{
    verify_index( index );
    jsin->seek( position( index++ ) );
    return jsin->get_float();
}

std::string JsonArray::next_string()
{
    verify_index( index );
    jsin->seek( position( index++ ) );
    return jsin->get_string();
}

JsonArray JsonArray::next_array()
{
    verify_index( index );
    jsin->seek( position( index++ ) );
    return jsin->get_array();
}

JsonObject JsonArray::next_object()
{
    verify_index( index );
    jsin->seek( position( index++ ) );
    return jsin->get_object();
}

void JsonArray::skip_value()
{
    verify_index( index );
    ++index;
}

/* static access */

bool JsonArray::get_bool( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->get_bool();
}

int JsonArray::get_int( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->get_int();
}

double JsonArray::get_float( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->get_float();
}

std::string JsonArray::get_string( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->get_string();
}

JsonArray JsonArray::get_array( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->get_array();
}

JsonObject JsonArray::get_object( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->get_object();
}

/* iterative type checking */

bool JsonArray::test_null() const
{
    if( !has_more() ) {
        return false;
    }
    jsin->seek( position( index ) );
    return jsin->test_null();
}

bool JsonArray::test_bool() const
{
    if( !has_more() ) {
        return false;
    }
    jsin->seek( position( index ) );
    return jsin->test_bool();
}

bool JsonArray::test_number() const
{
    if( !has_more() ) {
        return false;
    }
    jsin->seek( position( index ) );
    return jsin->test_number();
}

bool JsonArray::test_string() const
{
    if( !has_more() ) {
        return false;
    }
    jsin->seek( position( index ) );
    return jsin->test_string();
}

bool JsonArray::test_bitset() const
{
    if( !has_more() ) {
        return false;
    }
    jsin->seek( position( index ) );
    return jsin->test_bitset();
}

bool JsonArray::test_array() const
{
    if( !has_more() ) {
        return false;
    }
    jsin->seek( position( index ) );
    return jsin->test_array();
}

bool JsonArray::test_object() const
{
    if( !has_more() ) {
        return false;
    }
    jsin->seek( position( index ) );
    return jsin->test_object();
}

/* random-access type checking */

bool JsonArray::has_null( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->test_null();
}

bool JsonArray::has_bool( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->test_bool();
}

bool JsonArray::has_number( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->test_number();
}

bool JsonArray::has_string( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->test_string();
}

bool JsonArray::has_array( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->test_array();
}

bool JsonArray::has_object( const size_t i ) const
{
    verify_index( i );
    jsin->seek( position( i ) );
    return jsin->test_object();
}

void add_array_to_set( std::unordered_set<std::string> &s, const JsonObject &json,
                       const std::string &name )
{
    for( const std::string line : json.get_array( name ) ) {
        s.insert( line );
    }
}

int JsonIn::tell()
{
    if( dom ) {
        return json_dom_access::tell( *this );
    }
    if( stream->good() ) {
        return static_cast<int>( stream->rdbuf()->pubseekoff( 0, std::ios_base::cur, std::ios_base::in ) );
    }
    return stream->tellg();
}
char JsonIn::peek()
{
    if( dom ) {
        return json_dom_access::peek( *this );
    }
    if( stream->good() ) {
        const auto c = stream->rdbuf()->sgetc();
        if( c != std::char_traits<char>::eof() ) {
            return static_cast<char>( c );
        }
    }
    return static_cast<char>( stream->peek() );
}
bool JsonIn::good()
{
    if( dom ) {
        return !dom_eof && !dom_fail;
    }
    return stream->good();
}

void JsonIn::seek( int pos )
{
    if( dom ) {
        json_dom_access::seek( *this, pos );
        return;
    }
    stream->clear();
    stream->seekg( pos );
    ate_separator = false;
}

void JsonIn::eat_whitespace()
{
    if( dom ) {
        json_dom_access::eat_whitespace( *this );
        return;
    }
    if( auto *const mem = stream->good() ? memory_buffer( *stream ) : nullptr ) {
        // The '\0' after the unread bytes stops this scan, so it needs no bounds check.
        const auto *const begin = mem->unread().data();
        const auto *next = begin;
        while( is_whitespace( *next ) ) {
            ++next;
        }
        mem->advance( next - begin );
        if( *next == '/' ) {
            skip_comments( *this, *mem );
            return;
        }
        if( *next != '\0' ) {
            return;
        }
    } else if( stream->good() ) {
        auto *const buf = stream->rdbuf();
        for( auto c = buf->sgetc(); c != std::char_traits<char>::eof(); c = buf->sgetc() ) {
            if( !is_whitespace( static_cast<char>( c ) ) ) {
                if( c != '/' ) {
                    return;
                }
                break;
            }
            buf->sbumpc();
        }
    }
    while( is_whitespace( peek() ) ) {
        consume_char( *stream );
    }
    if( peek() == '/' ) {
        skip_comments( *this, *stream );
    }
}

void JsonIn::uneat_whitespace()
{
    if( dom ) {
        json_dom_access::uneat_whitespace( *this );
        return;
    }
    while( tell() > 0 ) {
        stream->seekg( -1, std::istream::cur );
        if( !is_whitespace( peek() ) ) {
            break;
        }
    }
}

void JsonIn::end_value()
{
    ate_separator = false;
    skip_separator();
}

void JsonIn::skip_member()
{
    if( dom ) {
        json_dom_access::skip_member( *this );
        return;
    }
    skip_string();
    skip_pair_separator();
    skip_value();
}

void JsonIn::skip_separator()
{
    eat_whitespace();
    signed char ch = peek();
    if( ch == ',' ) {
        if( ate_separator ) {
            error( "duplicate comma" );
        }
        consume_char( *stream );
        ate_separator = true;
    } else if( ch == ']' || ch == '}' || ch == ':' ) {
        // okay
        if( ate_separator ) {
            std::stringstream err;
            err << "comma should not be found before '" << ch << "'";
            uneat_whitespace();
            error( err.str() );
        }
        ate_separator = false;
    } else if( ch == EOF ) {
        // that's okay too... probably
        if( ate_separator ) {
            uneat_whitespace();
            error( "comma at end of file not allowed" );
        }
        ate_separator = false;
    } else {
        // not okay >:(
        uneat_whitespace();
        error( "missing comma", 1 );
    }
}

void JsonIn::skip_pair_separator()
{
    char ch;
    eat_whitespace();
    read_char( *stream, ch );
    if( ch != ':' ) {
        std::stringstream err;
        err << "expected pair separator ':', not '" << ch << "'";
        error( err.str(), -1 );
    } else if( ate_separator ) {
        error( "duplicate pair separator ':' not allowed", -1 );
    }
    ate_separator = true;
}

void JsonIn::skip_string()
{
    if( dom ) {
        json_dom_access::skip_if( *this, unsafe_yyjson_is_str, []( JsonIn & twin ) {
            twin.skip_string();
        } );
        return;
    }
    char ch;
    eat_whitespace();
    read_char( *stream, ch );
    if( ch != '"' ) {
        std::stringstream err;
        err << "expecting string but found '" << ch << "'";
        error( err.str(), -1 );
    }
    if( auto *const mem = stream->good() ? memory_buffer( *stream ) : nullptr ) {
        // Fast path: skip plain characters in one scan.
        mem->advance( run_length( mem->unread(), []( const char c ) {
            return c != '\\' && c != '"' && c != '\r' && c != '\n';
        } ) );
    } else if( stream->good() ) {
        // Fast path: consume plain characters directly from the buffer.
        auto *const buf = stream->rdbuf();
        for( auto c = buf->sgetc(); c != std::char_traits<char>::eof(); c = buf->sgetc() ) {
            if( c == '\\' || c == '"' || c == '\r' || c == '\n' ) {
                break;
            }
            buf->sbumpc();
        }
    }
    while( stream->good() ) {
        read_char( *stream, ch );
        if( ch == '\\' ) {
            read_char( *stream, ch );
            continue;
        } else if( ch == '"' ) {
            break;
        } else if( ch == '\r' || ch == '\n' ) {
            error( "string not closed before end of line", -1 );
        }
    }
    end_value();
}

void JsonIn::skip_value()
{
    if( dom ) {
        json_dom_access::skip_if( *this, json_dom_access::any_value, []( JsonIn & twin ) {
            twin.skip_value();
        } );
        return;
    }
    eat_whitespace();
    char ch = peek();
    if( ( ch == '{' || ch == '[' ) && stream->good() ) {
        const auto skip_remembered = [&]( auto & remembered ) {
            using remembered_value = typename std::remove_reference_t<decltype( remembered )>::mapped_type;
            const auto start = tell();
            if( const auto found = remembered.find( start ); found != remembered.end() ) {
                seek( found->second.end );
                ate_separator = found->second.ate_separator;
                return;
            }
            if( ch == '{' ) {
                skip_object();
            } else {
                skip_array();
            }
            // Small values are cheaper to rescan than to remember.
            constexpr auto min_remembered_size = 64;
            if( stream->good() ) {
                const auto end = tell();
                if( end - start >= min_remembered_size ) {
                    remembered.emplace( start, remembered_value{ .end = end, .ate_separator = ate_separator } );
                }
            }
        };
        // Memory buffers keep what was skipped across JsonIn instances, e.g. from loading to finalizing.
        if( auto *const mem = memory_buffer( *stream ) ) {
            skip_remembered( mem->skipped_json_values() );
        } else {
            skip_remembered( skipped_values );
        }
        return;
    }
    // it's either a string '"'
    if( ch == '"' ) {
        skip_string();
        // or an object '{'
    } else if( ch == '{' ) {
        skip_object();
        // or an array '['
    } else if( ch == '[' ) {
        skip_array();
        // or a number (-0123456789)
    } else if( ch == '-' || ( ch >= '0' && ch <= '9' ) ) {
        skip_number();
        // or "true", "false" or "null"
    } else if( ch == 't' ) {
        skip_true();
    } else if( ch == 'f' ) {
        skip_false();
    } else if( ch == 'n' ) {
        skip_null();
        // or an error.
    } else {
        std::stringstream err;
        err << "expected JSON value but got '" << ch << "'";
        error( err.str() );
    }
    // skip_* end value automatically
}

void JsonIn::skip_object()
{
    if( dom ) {
        json_dom_access::skip_if( *this, unsafe_yyjson_is_obj, []( JsonIn & twin ) {
            twin.skip_object();
        } );
        return;
    }
    start_object();
    while( !end_object() ) {
        skip_member();
    }
    // end_value called by end_object
}

void JsonIn::skip_array()
{
    if( dom ) {
        json_dom_access::skip_if( *this, unsafe_yyjson_is_arr, []( JsonIn & twin ) {
            twin.skip_array();
        } );
        return;
    }
    start_array();
    while( !end_array() ) {
        skip_value();
    }
    // end_value called by end_array
}

void JsonIn::skip_true()
{
    if( dom ) {
        json_dom_access::skip_if( *this, unsafe_yyjson_is_true, []( JsonIn & twin ) {
            twin.skip_true();
        } );
        return;
    }
    char text[5];
    eat_whitespace();
    stream->get( text, 5 );
    if( strcmp( text, "true" ) != 0 ) {
        std::stringstream err;
        err << R"(expected "true", but found ")" << text << "\"";
        error( err.str(), -4 );
    }
    end_value();
}

void JsonIn::skip_false()
{
    if( dom ) {
        json_dom_access::skip_if( *this, unsafe_yyjson_is_false, []( JsonIn & twin ) {
            twin.skip_false();
        } );
        return;
    }
    char text[6];
    eat_whitespace();
    stream->get( text, 6 );
    if( strcmp( text, "false" ) != 0 ) {
        std::stringstream err;
        err << R"(expected "false", but found ")" << text << "\"";
        error( err.str(), -5 );
    }
    end_value();
}

void JsonIn::skip_null()
{
    if( dom ) {
        json_dom_access::skip_if( *this, unsafe_yyjson_is_null, []( JsonIn & twin ) {
            twin.skip_null();
        } );
        return;
    }
    char text[5];
    eat_whitespace();
    stream->get( text, 5 );
    if( strcmp( text, "null" ) != 0 ) {
        std::stringstream err;
        err << R"(expected "null", but found ")" << text << "\"";
        error( err.str(), -4 );
    }
    end_value();
}

void JsonIn::skip_number()
{
    if( dom ) {
        json_dom_access::skip_if( *this, unsafe_yyjson_is_raw, []( JsonIn & twin ) {
            twin.skip_number();
        } );
        return;
    }
    eat_whitespace();
    // skip all of (+-0123456789.eE)
    const auto is_number_char = []( const int c ) {
        return c == '+' || c == '-' || ( c >= '0' && c <= '9' ) || c == 'e' || c == 'E' || c == '.';
    };
    if( stream->good() ) {
        auto *const buf = stream->rdbuf();
        auto c = buf->sgetc();
        for( ; is_number_char( c ); c = buf->sgetc() ) {
            buf->sbumpc();
        }
        if( c == std::char_traits<char>::eof() ) {
            stream->setstate( std::ios_base::eofbit | std::ios_base::failbit );
        }
    }
    end_value();
}

std::string JsonIn::get_member_name()
{
    if( dom ) {
        return json_dom_access::get_member_name( *this );
    }
    std::string s = get_string();
    skip_pair_separator();
    return s;
}

static bool get_escaped_or_unicode( std::istream &stream, std::string &s, std::string &err )
{
    if( !stream.good() ) {
        err = "stream not good";
        return false;
    }
    char ch;
    stream.get( ch );
    if( !stream.good() ) {
        err = "read operation failed";
        return false;
    }
    if( ch == '\\' ) {
        // converting \", \\, \/, \b, \f, \n, \r, \t and \uxxxx according to JSON spec.
        stream.get( ch );
        if( !stream.good() ) {
            err = "read operation failed";
            return false;
        }
        switch( ch ) {
            case '\\':
                s += '\\';
                break;
            case '"':
                s += '"';
                break;
            case '/':
                s += '/';
                break;
            case 'b':
                s += '\b';
                break;
            case 'f':
                s += '\f';
                break;
            case 'n':
                s += '\n';
                break;
            case 'r':
                s += '\r';
                break;
            case 't':
                s += '\t';
                break;
            case 'u': {
                    uint32_t u = 0;
                    for( int i = 0; i < 4; ++i ) {
                        stream.get( ch );
                        if( !stream.good() ) {
                            err = "read operation failed";
                            return false;
                        }
                        if( ch >= '0' && ch <= '9' ) {
                            u = ( u << 4 ) | ( ch - '0' );
                        } else if( ch >= 'a' && ch <= 'f' ) {
                            u = ( u << 4 ) | ( ch - 'a' + 10 );
                        } else if( ch >= 'A' && ch <= 'F' ) {
                            u = ( u << 4 ) | ( ch - 'A' + 10 );
                        } else {
                            err = "expected hex digit";
                            return false;
                        }
                    }
                    try {
                        s += utf16_to_utf8( u );
                    } catch( const std::exception &e ) {
                        err = e.what();
                        return false;
                    }
                }
                break;
            default:
                err = "invalid escape sequence";
                return false;
        }
    } else if( ch == '\r' || ch == '\n' ) {
        err = "reached end of line without closing string";
        return false;
    } else if( ch == '"' ) {
        // the caller is supposed to handle the ending quote
        err = "unexpected ending quote";
        return false;
    } else if( static_cast<unsigned char>( ch ) < 0x20 ) {
        err = "invalid character inside string";
        return false;
    } else {
        unsigned char uc = static_cast<unsigned char>( ch );
        uint32_t unicode = 0;
        int n = 0;
        if( uc >= 0xFC ) {
            unicode = uc & 0x01;
            n = 5;
        } else if( uc >= 0xF8 ) {
            unicode = uc & 0x03;
            n = 4;
        } else if( uc >= 0xF0 ) {
            unicode = uc & 0x07;
            n = 3;
        } else if( uc >= 0xE0 ) {
            unicode = uc & 0x0f;
            n = 2;
        } else if( uc >= 0xC0 ) {
            unicode = uc & 0x1f;
            n = 1;
        } else if( uc >= 0x80 ) {
            err = "invalid utf8 sequence";
            return false;
        } else {
            unicode = uc;
            n = 0;
        }
        s += ch;
        for( ; n > 0; --n ) {
            stream.get( ch );
            if( !stream.good() ) {
                err = "read operation failed";
                return false;
            }
            uc = static_cast<unsigned char>( ch );
            if( uc < 0x80 || uc >= 0xC0 ) {
                err = "invalid utf8 sequence";
                return false;
            }
            unicode = ( unicode << 6 ) | ( uc & 0x3f );
            s += ch;
        }
        if( unicode > 0x10FFFF ) {
            err = "invalid unicode codepoint";
            return false;
        }
    }
    return true;
}

std::string JsonIn::get_string()
{
    if( dom ) {
        return json_dom_access::get_string( *this );
    }
    eat_whitespace();
    std::string s;
    char ch;
    std::string err;
    bool success = false;
    do {
        // the first character had better be a '"'
        read_char( *stream, ch );
        if( !stream->good() ) {
            err = "read operation failed";
            break;
        }
        if( ch != '"' ) {
            err = "expected string but got '" + std::string( 1, ch ) + "'";
            break;
        }
        // add chars to the string, one at a time
        do {
            if( auto *const mem = stream->good() ? memory_buffer( *stream ) : nullptr ) {
                // Fast path: append runs of printable ASCII and valid UTF-8 at once.
                while( true ) {
                    const auto unread = mem->unread();
                    auto length = run_length( unread, []( const char c ) {
                        return c >= 0x20 && c < 0x7f && c != '"' && c != '\\';
                    } );
                    while( length < unread.size() && static_cast<unsigned char>( unread[length] ) >= 0x80 ) {
                        const auto sequence = utf8_sequence_length( unread.substr( length ) );
                        if( sequence == 0 ) {
                            break;
                        }
                        length += sequence;
                    }
                    s.append( unread.data(), length );
                    mem->advance( length );
                    if( length == 0 ) {
                        break;
                    }
                }
            } else if( stream->good() ) {
                // Fast path: append printable ASCII directly from the buffer.
                auto *const buf = stream->rdbuf();
                for( auto c = buf->sgetc(); c >= 0x20 && c < 0x7f && c != '"' && c != '\\'; c = buf->sgetc() ) {
                    s += static_cast<char>( c );
                    buf->sbumpc();
                }
            }
            ch = stream->peek();
            if( !stream->good() ) {
                err = "read operation failed";
                break;
            }
            if( ch == '"' ) {
                stream->ignore();
                success = true;
                break;
            }
            if( !get_escaped_or_unicode( *stream, s, err ) ) {
                break;
            }
        } while( stream->good() );
    } while( false );
    if( success ) {
        end_value();
        return s;
    }
    if( stream->eof() ) {
        error( "couldn't find end of string, reached EOF." );
    } else if( stream->fail() ) {
        error( "stream failure while reading string." );
    } else {
        error( err, -1 );
    }
}

// These functions get -INT_MIN and -INT64_MIN while very carefully avoiding any overflow.
constexpr static uint64_t neg_INT_MIN()
{
    static_assert( sizeof( int ) <= sizeof( int64_t ),
                   "neg_INT_MIN() assumed sizeof( int ) <= sizeof( int64_t )" );
    constexpr int x = std::numeric_limits<int>::min() + std::numeric_limits<int>::max();
    static_assert( x >= 0 || x + std::numeric_limits<int>::max() >= 0,
                   "neg_INT_MIN assumed INT_MIN + INT_MAX >= -INT_MAX" );
    if( x < 0 ) {
        return static_cast<uint64_t>( std::numeric_limits<int>::max() ) + static_cast<uint64_t>( -x );
    } else {
        return static_cast<uint64_t>( std::numeric_limits<int>::max() ) - static_cast<uint64_t>( x );
    }
}
constexpr static uint64_t neg_INT64_MIN()
{
    constexpr int64_t x = std::numeric_limits<int64_t>::min() + std::numeric_limits<int64_t>::max();
    static_assert( x >= 0 || x + std::numeric_limits<int64_t>::max() >= 0,
                   "neg_INT64_MIN assumed INT64_MIN + INT64_MAX >= -INT64_MAX" );
    if( x < 0 ) {
        return static_cast<uint64_t>( std::numeric_limits<int64_t>::max() ) + static_cast<uint64_t>( -x );
    } else {
        return static_cast<uint64_t>( std::numeric_limits<int64_t>::max() ) - static_cast<uint64_t>( x );
    }
}

constexpr static bool overflow_add( const uint64_t lhs, const uint64_t rhs, uint64_t &result )
{
    const uint64_t r = lhs + rhs;
    if( r < lhs ) {
        return true;
    }
    result = r;
    return false;
}

constexpr static bool overflow_mul( const uint64_t lhs, const uint64_t rhs, uint64_t &result )
{
    if( lhs > std::numeric_limits<uint64_t>::max() / rhs ) {
        return true;
    }
    result = lhs * rhs;
    return false;
}

number_sci_notation JsonIn::get_any_int()
{
    number_sci_notation n = get_any_number();
    // Manually apply scientific notation, since std::pow converts to double under the hood.
    if( n.fract_exp < 0 ) {
        for( /* */; n.fract_exp < 0; ++n.fract_exp ) {
            n.fract /= 10ULL;
        }
    } else {
        for( /* */; n.fract_exp > 0; --n.fract_exp ) {
            if( overflow_mul( n.fract, 10, n.fract ) ) {
                error( "Specified order of magnitude too large -- encountered overflow applying it." );
            }
        }
    }

    if( n.integral_exp < 0 ) {
        for( /* */; n.integral_exp < 0; ++n.integral_exp ) {
            n.integral /= 10ULL;
        }
    } else {
        for( /* */; n.integral_exp > 0; --n.integral_exp ) {
            if( overflow_mul( n.integral, 10, n.integral ) ) {
                error( "Specified order of magnitude too large -- encountered overflow applying it." );
            }
            n.integral *= 10ULL;
        }
    }

    if( overflow_add( n.integral, n.fract, n.integral ) ) {
        error( "Specified order of magnitude too large -- encountered overflow applying it." ); // Overflow detected
    }
    n.fract = 0;

    return n;
}

int JsonIn::get_int()
{
    static_assert( sizeof( int ) <= sizeof( int64_t ),
                   "JsonIn::get_int() assumed sizeof( int ) <= sizeof( int64_t )" );
    number_sci_notation n = get_any_int();
    if( !n.negative && n.integral > static_cast<uint64_t>( std::numeric_limits<int>::max() ) ) {
        error( "Found a number greater than " + std::to_string( std::numeric_limits<int>::max() ) +
               " which is unsupported in this context." );
    } else if( n.negative && n.integral > neg_INT_MIN() ) {
        error( "Found a number less than " + std::to_string( std::numeric_limits<int>::min() ) +
               " which is unsupported in this context." );
    }
    if( n.negative ) {
        static_assert( neg_INT_MIN() <= static_cast<uint64_t>( std::numeric_limits<int>::max() )
                       || neg_INT_MIN() - static_cast<uint64_t>( std::numeric_limits<int>::max() )
                       <= static_cast<uint64_t>( std::numeric_limits<int>::max() ),
                       "JsonIn::get_int() assumed -INT_MIN - INT_MAX <= INT_MAX" );
        if( n.integral > static_cast<uint64_t>( std::numeric_limits<int>::max() ) ) {
            const uint64_t x = n.integral - static_cast<uint64_t>( std::numeric_limits<int>::max() );
            return -std::numeric_limits<int>::max() - static_cast<int>( x );
        } else {
            return -static_cast<int>( n.integral );
        }
    } else {
        return static_cast<int>( n.integral );
    }
}

unsigned int JsonIn::get_uint()
{
    number_sci_notation n = get_any_int();
    if( n.integral > std::numeric_limits<unsigned int>::max() ) {
        error( "Found a number greater than " +
               std::to_string( std::numeric_limits<unsigned int>::max() ) +
               " which is unsupported in this context." );
    }
    if( n.negative ) {
        error( "Unsigned integers cannot have a negative sign." );
    }
    return static_cast<unsigned int>( n.integral );
}

int64_t JsonIn::get_int64()
{
    number_sci_notation n = get_any_int();
    if( !n.negative && n.integral > static_cast<uint64_t>( std::numeric_limits<int64_t>::max() ) ) {
        error( "Signed integers greater than " +
               std::to_string( std::numeric_limits<int64_t>::max() ) + " not supported." );
    } else if( n.negative && n.integral > neg_INT64_MIN() ) {
        error( "Integers less than "
               + std::to_string( std::numeric_limits<int64_t>::min() ) + " not supported." );
    }
    if( n.negative ) {
        static_assert( neg_INT64_MIN() <= static_cast<uint64_t>( std::numeric_limits<int64_t>::max() )
                       || neg_INT64_MIN() - static_cast<uint64_t>( std::numeric_limits<int64_t>::max() )
                       <= static_cast<uint64_t>( std::numeric_limits<int64_t>::max() ),
                       "JsonIn::get_int64() assumed -INT64_MIN - INT64_MAX <= INT64_MAX" );
        if( n.integral > static_cast<uint64_t>( std::numeric_limits<int64_t>::max() ) ) {
            const uint64_t x = n.integral - static_cast<uint64_t>( std::numeric_limits<int64_t>::max() );
            return -std::numeric_limits<int64_t>::max() - static_cast<int64_t>( x );
        } else {
            return -static_cast<int64_t>( n.integral );
        }
    } else {
        return static_cast<int64_t>( n.integral );
    }
}

uint64_t JsonIn::get_uint64()
{
    number_sci_notation n = get_any_int();
    if( n.negative ) {
        error( "Unsigned integers cannot have a negative sign." );
    }
    return n.integral;
}

double JsonIn::get_float()
{
    number_sci_notation n = get_any_number();

    double int_part = n.integral * std::pow( 10.0f, n.integral_exp );
    double fract_part = n.fract * std::pow( 10.0f, n.fract_exp );
    double sum = fract_part + int_part;
    return n.negative ? -sum : sum;
}

number_sci_notation JsonIn::get_any_number()
{
    if( dom ) {
        return json_dom_access::get_any_number( *this );
    }
    // this could maybe be prettier?
    number_sci_notation ret;
    if( !stream ) {
        return ret;
    }

    char ch;
    int mod_e = 0;
    eat_whitespace();
    if( !read_char_ok( *stream, ch ) ) {
        error( "unexpected end of input", 0 );
    }
    ret.negative = ch == '-';
    if( ret.negative ) {
        if( !read_char_ok( *stream, ch ) ) {
            error( "unexpected end of input", 0 );
        }
    } else if( ch != '.' && ( ch < '0' || ch > '9' ) ) {
        // not a valid float
        std::stringstream err;
        err << "expecting number but found '" << ch << "'";
        error( err.str(), -1 );
    }
    if( ch == '0' ) {
        // allow a single leading zero in front of a '.' or 'e'/'E'
        if( read_char_ok( *stream, ch ) && ch >= '0' && ch <= '9' ) {
            error( "leading zeros not allowed", -1 );
        }
    }
    while( ch >= '0' && ch <= '9' ) {
        ret.integral *= 10;
        ret.integral += ( ch - '0' );
        if( !read_char_ok( *stream, ch ) ) {
            break;
        }
    }
    if( ch == '.' ) {
        while( read_char_ok( *stream, ch ) && ch >= '0' && ch <= '9' ) {
            ret.fract *= 10;
            ret.fract += ( ch - '0' );
            mod_e -= 1;
        }
    }
    if( *stream && ( ch == 'e' || ch == 'E' ) ) {
        if( !read_char_ok( *stream, ch ) ) {
            error( "unexpected end of input", 0 );
        }
        const bool neg = ch == '-';
        if( neg || ch == '+' ) {
            if( !read_char_ok( *stream, ch ) ) {
                error( "unexpected end of input", 0 );
            }
        }
        while( ch >= '0' && ch <= '9' ) {
            ret.integral_exp *= 10;
            ret.integral_exp += ( ch - '0' );
            if( !read_char_ok( *stream, ch ) ) {
                break;
            }
        }
        if( neg ) {
            ret.integral_exp *= -1;
        }
    }
    // unget the final non-number character (probably a separator)
    if( *stream && !stream->eof() &&
        stream->rdbuf()->sungetc() == std::char_traits<char>::eof() ) {
        stream->setstate( std::ios_base::badbit );
    }
    end_value();
    ret.fract_exp += ret.integral_exp + mod_e;
    return ret;
}

bool JsonIn::get_bool()
{
    if( dom ) {
        return json_dom_access::get_bool( *this );
    }
    char ch;
    char text[5];
    std::stringstream err;
    eat_whitespace();
    stream->get( ch );
    if( ch == 't' ) {
        stream->get( text, 4 );
        if( strcmp( text, "rue" ) == 0 ) {
            end_value();
            return true;
        } else {
            err << R"(not a boolean.  expected "true", but got ")";
            err << ch << text << "\"";
            error( err.str(), -4 );
        }
    } else if( ch == 'f' ) {
        stream->get( text, 5 );
        if( strcmp( text, "alse" ) == 0 ) {
            end_value();
            return false;
        } else {
            err << R"(not a boolean.  expected "false", but got ")";
            err << ch << text << "\"";
            error( err.str(), -5 );
        }
    }
    err << "not a boolean value!  expected 't' or 'f' but got '" << ch << "'";
    error( err.str(), -1 );
    throw JsonError( "warnings are silly" );
}

JsonObject JsonIn::get_object()
{
    return JsonObject( *this );
}
JsonArray JsonIn::get_array()
{
    return JsonArray( *this );
}

void JsonIn::start_array()
{
    if( dom ) {
        if( !json_dom_access::start_container( *this, false ) ) {
            json_dom_access::replay( *this, []( JsonIn & twin ) {
                twin.start_array();
            } );
        }
        return;
    }
    eat_whitespace();
    if( peek() == '[' ) {
        consume_char( *stream );
        ate_separator = false;
        return;
    } else {
        // expecting an array, so this is an error
        std::stringstream err;
        err << "tried to start array, but found '";
        err << peek() << "', not '['";
        error( err.str() );
    }
}

bool JsonIn::end_array()
{
    if( dom ) {
        return json_dom_access::end_container( *this, false );
    }
    eat_whitespace();
    if( peek() == ']' ) {
        consume_char( *stream );
        end_value();
        return true;
    } else {
        // not the end yet, so just return false?
        return false;
    }
}

void JsonIn::start_object()
{
    if( dom ) {
        if( !json_dom_access::start_container( *this, true ) ) {
            json_dom_access::replay( *this, []( JsonIn & twin ) {
                twin.start_object();
            } );
        }
        return;
    }
    eat_whitespace();
    if( peek() == '{' ) {
        consume_char( *stream );
        ate_separator = false; // not that we want to
        return;
    } else {
        // expecting an object, so fail loudly
        std::stringstream err;
        err << "tried to start object, but found '";
        err << peek() << "', not '{'";
        error( err.str() );
    }
}

bool JsonIn::end_object()
{
    if( dom ) {
        return json_dom_access::end_container( *this, true );
    }
    eat_whitespace();
    if( peek() == '}' ) {
        consume_char( *stream );
        end_value();
        return true;
    } else {
        // not the end yet, so just return false?
        return false;
    }
}

bool JsonIn::test_null()
{
    if( dom ) {
        return json_dom_access::test( *this, unsafe_yyjson_is_null );
    }
    eat_whitespace();
    return peek() == 'n';
}

bool JsonIn::test_bool()
{
    if( dom ) {
        return json_dom_access::test( *this, unsafe_yyjson_is_bool );
    }
    eat_whitespace();
    const char ch = peek();
    return ch == 't' || ch == 'f';
}

bool JsonIn::test_number()
{
    if( dom ) {
        return json_dom_access::test( *this, unsafe_yyjson_is_raw );
    }
    eat_whitespace();
    const char ch = peek();
    return ch == '-' || ch == '+' || ch == '.' || ( ch >= '0' && ch <= '9' );
}

bool JsonIn::test_string()
{
    if( dom ) {
        return json_dom_access::test( *this, unsafe_yyjson_is_str );
    }
    eat_whitespace();
    return peek() == '"';
}

bool JsonIn::test_bitset()
{
    if( dom ) {
        return json_dom_access::test( *this, unsafe_yyjson_is_str );
    }
    eat_whitespace();
    return peek() == '"';
}

bool JsonIn::test_array()
{
    if( dom ) {
        return json_dom_access::test( *this, unsafe_yyjson_is_arr );
    }
    eat_whitespace();
    return peek() == '[';
}

bool JsonIn::test_object()
{
    if( dom ) {
        return json_dom_access::test( *this, unsafe_yyjson_is_obj );
    }
    eat_whitespace();
    return peek() == '{';
}

/* non-fatal value setting by reference */

bool JsonIn::read_null( bool throw_on_error )
{
    if( !test_null() ) {
        return error_or_false( throw_on_error, "Expected null" );
    }
    if( dom ) {
        skip_null();
        return true;
    }
    char text[5];
    if( !stream->get( text, 5 ) ) {
        error( "Unexpected end of stream reading null", 0 );
    }
    if( 0 != strcmp( text, "null" ) ) {
        error( std::string( "Expected 'null', got '" ) + text + "'", -4 );
    }
    end_value();
    return true;
}

bool JsonIn::read( bool &b, bool throw_on_error )
{
    if( !test_bool() ) {
        return error_or_false( throw_on_error, "Expected bool" );
    }
    b = get_bool();
    return true;
}

bool JsonIn::read( char &c, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    c = get_int();
    return true;
}

bool JsonIn::read( signed char &c, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    // TODO: test for overflow
    c = get_int();
    return true;
}

bool JsonIn::read( unsigned char &c, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    // TODO: test for overflow
    c = get_int();
    return true;
}

bool JsonIn::read( short unsigned int &s, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    // TODO: test for overflow
    s = get_int();
    return true;
}

bool JsonIn::read( short int &s, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    // TODO: test for overflow
    s = get_int();
    return true;
}

bool JsonIn::read( int &i, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    i = get_int();
    return true;
}

bool JsonIn::read( std::int64_t &i, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    i = get_int64();
    return true;
}

bool JsonIn::read( std::uint64_t &i, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    i = get_uint64();
    return true;
}

bool JsonIn::read( unsigned int &u, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    u = get_uint();
    return true;
}

bool JsonIn::read( float &f, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    f = get_float();
    return true;
}

bool JsonIn::read( double &d, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    d = get_float();
    return true;
}

bool JsonIn::read( std::string &s, bool throw_on_error )
{
    if( !test_string() ) {
        return error_or_false( throw_on_error, "Expected string" );
    }
    s = get_string();
    return true;
}

template<size_t N>
bool JsonIn::read( std::bitset<N> &b, bool throw_on_error )
{
    if( !test_bitset() ) {
        return error_or_false( throw_on_error, "Expected bitset" );
    }
    std::string tmp_string = get_string();
    if( tmp_string.length() > N ) {
        // If the loaded string contains more bits than expected, skip the most significant bits
        tmp_string.erase( 0, tmp_string.length() - N );
    }
    b = std::bitset<N> ( tmp_string );
    return true;
}

bool JsonIn::read( JsonDeserializer &j, bool throw_on_error )
{
    // can't know what type of json object it will deserialize from,
    // so just try to deserialize, catching any error.
    // TODO: non-verbose flag for JsonIn errors so try/catch is faster here
    try {
        j.deserialize( *this );
        return true;
    } catch( const JsonError & ) {
        if( throw_on_error ) {
            throw;
        }
        return false;
    }
}

#if defined(_MSC_VER)
bool JsonIn::read( long &i, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    i = static_cast<long>( get_int64() );
    return true;
}

bool JsonIn::read( unsigned long &u, bool throw_on_error )
{
    if( !test_number() ) {
        return error_or_false( throw_on_error, "Expected number" );
    }
    u = static_cast<unsigned long>( get_uint64() );
    return true;
}
#endif

/**
 * Get the normal form of a relative path. Does not work on absolute paths.
 * Slash and backslash are both treated as path separators and replaced with
 * slash. Trailing slashes are always removed.
 * TODO: figure out how to use std::filesystem on android ndk
 */
static std::string normalize_relative_path( const std::string &path )
{
    if( path.empty() ) {
        // normal form of an empty path is an empty path
        return path;
    }
    std::vector<std::string> names;
    for( size_t name_start = 0; name_start < path.size(); ) {
        const size_t name_end = std::min( path.find_first_of( "\\/", name_start ),
                                          path.size() );
        if( name_start < name_end ) {
            const std::string name = path.substr( name_start, name_end - name_start );
            if( name == "." ) {
                // do nothing
            } else if( name == ".." ) {
                if( names.empty() || names.back() == ".." ) {
                    names.emplace_back( name );
                } else {
                    names.pop_back();
                }
            } else {
                names.emplace_back( name );
            }
        }
        name_start = std::min( path.find_first_not_of( "\\/", name_end ),
                               path.size() );
    }
    if( names.empty() ) {
        return ".";
    } else {
        std::string normpath;
        for( auto it = names.begin(); it != names.end(); ++it ) {
            if( it != names.begin() ) {
                normpath += "/";
            }
            normpath += *it;
        }
        return normpath;
    }
}

/**
 * Escape special chars in github action command properties.
 * See https://github.com/actions/toolkit/blob/main/packages/core/src/command.ts
 */
static std::string escape_property( std::string str )
{
    switch( error_log_format ) {
        case error_log_format_t::human_readable:
            break;
        case error_log_format_t::github_action:
            replace_all( str, "%", "%25" );
            // NOLINTNEXTLINE(cata-text-style)
            replace_all( str, "\r", "%0D" );
            replace_all( str, "\n", "%0A" );
            replace_all( str, ":", "%3A" );
            replace_all( str, ",", "%2C" );
            break;
    }
    return str;
}

/**
 * Escape special chars in github action command messages.
 * See https://github.com/actions/toolkit/blob/main/packages/core/src/command.ts
 */
static std::string escape_data( std::string str )
{
    switch( error_log_format ) {
        case error_log_format_t::human_readable:
            break;
        case error_log_format_t::github_action:
            replace_all( str, "%", "%25" );
            // NOLINTNEXTLINE(cata-text-style)
            replace_all( str, "\r", "%0D" );
            replace_all( str, "\n", "%0A" );
            break;
    }
    return str;
}

/* error display */

// WARNING: for occasional use only.
std::string JsonIn::line_number( int offset_modifier )
{
    if( dom ) {
        return json_dom_access::line_number( *this, offset_modifier );
    }
    const std::string &name = escape_property( path ? normalize_relative_path( *path )
                              : "<unknown source file>" );
    if( stream && stream->eof() ) {
        switch( error_log_format ) {
            case error_log_format_t::human_readable:
                return name + ":EOF";
            case error_log_format_t::github_action:
                return "file=" + name + ",line=EOF";
        }
    } else if( !stream || stream->fail() ) {
        switch( error_log_format ) {
            case error_log_format_t::human_readable:
                return name + ":???";
            case error_log_format_t::github_action:
                return "file=" + name + ",line=???";
        }
    } // else stream is fine
    int pos = tell();
    int line = 1;
    int offset = 1;
    char ch;
    seek( 0 );
    for( int i = 0; i < pos + offset_modifier; ++i ) {
        stream->get( ch );
        if( !stream->good() ) {
            break;
        }
        if( ch == '\r' ) {
            offset = 1;
            ++line;
            if( peek() == '\n' ) {
                stream->get();
                ++i;
            }
        } else if( ch == '\n' ) {
            offset = 1;
            ++line;
        } else {
            ++offset;
        }
    }
    seek( pos );
    std::stringstream ret;
    switch( error_log_format ) {
        case error_log_format_t::human_readable:
            ret << name << ":" << line << ":" << offset;
            break;
        case error_log_format_t::github_action:
            ret.imbue( std::locale::classic() );
            ret << "file=" << name << ",line=" << line << ",col=" << offset;
            break;
    }
    return ret.str();
}

void JsonIn::warn( const std::string &message, int offset, bool debug )
{
#ifndef CATA_IN_TOOL
    try {
        error( message, offset );
    } catch( const JsonError &e ) {
        debugmsg_of( debug ? DL::Debug : DL::Error, "%s", e.what() );
    }
#else
    ( void )message;
    ( void )offset;
    ( void )debug;
#endif // CATA_IN_TOOL
}

void JsonIn::error( const std::string &message, int offset )
{
    if( dom ) {
        json_dom_access::replay( *this, [&]( JsonIn & twin ) {
            twin.error( message, offset );
        } );
    }
    std::ostringstream err_header;
    switch( error_log_format ) {
        case error_log_format_t::human_readable:
            err_header << "Json error: " << line_number( offset ) << ": ";
            break;
        case error_log_format_t::github_action:
            err_header << "::error " << line_number( offset ) << "::";
            break;
    }
    // if we can't get more info from the stream don't try
    if( !stream->good() ) {
        throw JsonError( err_header.str() + escape_data( message ) );
    }
    // Seek to eof after throwing to avoid continue reading from the incorrect
    // location. The calling code of json error methods is supposed to restore
    // the stream location if it wishes to recover from the error.
    on_out_of_scope seek_to_eof( [this]() {
        stream->seekg( 0, std::istream::end );
    } );
    std::ostringstream err;
    err << message;
    // also print surrounding few lines of context, if not too large
    err << "\n\n";
    stream->seekg( offset, std::istream::cur );
    size_t pos = tell();
    rewind( 3, 240 );
    size_t startpos = tell();
    std::string buffer( pos - startpos, '\0' );
    stream->read( buffer.data(), pos - startpos );
    auto it = buffer.begin();
    for( ; it < buffer.end() && ( *it == '\r' || *it == '\n' ); ++it ) {
        // skip starting newlines
    }
    for( ; it < buffer.end(); ++it ) {
        if( *it == '\r' ) {
            err << '\n';
            if( it + 1 < buffer.end() && *( it + 1 ) == '\n' ) {
                ++it;
            }
        } else {
            err << *it;
        }
    }
    if( !is_whitespace( peek() ) ) {
        err << peek();
    }
    // display a pointer to the position
    rewind( 1, 240 );
    startpos = tell();
    err << '\n';
    if( pos > startpos ) {
        err << std::string( pos - startpos, ' ' );
    }
    err << "^\n";
    seek( pos );
    // if that wasn't the end of the line, continue underneath pointer
    char ch = stream->get();
    if( ch == '\r' ) {
        if( peek() == '\n' ) {
            stream->get();
        }
    } else if( ch == '\n' ) {
        // pass
    } else if( peek() != '\r' && peek() != '\n' && !stream->eof() ) {
        for( size_t i = 0; i < pos - startpos + 1; ++i ) {
            err << ' ';
        }
    }
    // print the next couple lines as well
    int line_count = 0;
    for( int i = 0; line_count < 3 && stream->good() && i < 240; ++i ) {
        stream->get( ch );
        if( !stream->good() ) {
            break;
        }
        if( ch == '\r' ) {
            ch = '\n';
            ++line_count;
            if( stream->peek() == '\n' ) {
                stream->get( ch );
            }
        } else if( ch == '\n' ) {
            ++line_count;
        }
        err << ch;
    }
    std::string msg = err.str();
    if( !msg.empty() && msg.back() != '\n' ) {
        msg.push_back( '\n' );
    }
    throw JsonError( err_header.str() + escape_data( msg ) );
}

void JsonIn::string_error( const std::string &message, const int offset )
{
    if( dom ) {
        json_dom_access::replay( *this, [&]( JsonIn & twin ) {
            twin.string_error( message, offset );
        } );
    }
    if( test_string() ) {
        // skip quote mark
        stream->ignore();
        std::string s;
        std::string err;
        for( int i = 0; i < offset; ++i ) {
            if( !get_escaped_or_unicode( *stream, s, err ) ) {
                break;
            }
        }
    }
    error( message, -1 );
}

bool JsonIn::error_or_false( bool throw_, const std::string &message, int offset )
{
    if( throw_ ) {
        error( message, offset );
    }
    return false;
}

void JsonIn::rewind( int max_lines, int max_chars )
{
    if( dom ) {
        if( max_lines < 0 && max_chars < 0 ) {
            seek( 0 );
        }
        return;
    }
    if( max_lines < 0 && max_chars < 0 ) {
        // just rewind to the beginning i guess
        seek( 0 );
        return;
    }
    if( tell() == 0 ) {
        return;
    }
    int lines_found = 0;
    stream->seekg( -1, std::istream::cur );
    for( int i = 0; i < max_chars; ++i ) {
        size_t tellpos = tell();
        if( peek() == '\n' ) {
            ++lines_found;
            if( tellpos > 0 ) {
                stream->seekg( -1, std::istream::cur );
                if( peek() != '\r' ) {
                    stream->seekg( 1, std::istream::cur );
                } else {
                    --tellpos;
                }
            }
        } else if( peek() == '\r' ) {
            ++lines_found;
        }
        if( lines_found == max_lines ) {
            // don't include the last \n or \r
            if( peek() == '\n' ) {
                stream->seekg( 1, std::istream::cur );
            } else if( peek() == '\r' ) {
                stream->seekg( 1, std::istream::cur );
                if( peek() == '\n' ) {
                    stream->seekg( 1, std::istream::cur );
                }
            }
            break;
        } else if( tellpos == 0 ) {
            break;
        }
        stream->seekg( -1, std::istream::cur );
    }
}

std::string JsonIn::substr( size_t pos, size_t len )
{
    if( dom ) {
        return json_dom_access::substr( *this, pos, len );
    }
    std::string ret;
    if( len == std::string::npos ) {
        stream->seekg( 0, std::istream::end );
        size_t end = tell();
        len = end - pos;
    }
    ret.resize( len );
    stream->seekg( pos );
    stream->read( ret.data(), len );
    return ret;
}

JsonOut::JsonOut( std::ostream &s, bool pretty, int depth ) :
    stream( &s ), pretty_print( pretty ), indent_level( depth )
{
    // ensure consistent and locale-independent formatting of numerals
    stream->imbue( std::locale::classic() );
    stream->setf( std::ios_base::showpoint );
    stream->setf( std::ios_base::dec, std::ostream::basefield );

    /*
     * commented out to stop it from writing doubles/floats it can't parse back
     * like 54696394524485867741542555987381396439624664800566192243134814355318004424435928931463872556597877428236578712370545239603438011686357686626341989342609988250274471275461834399704797104579286662369597085437097735427176009798232582855542740026820932997238901947368886937780653608615767489758455266771331973120
     * aka 5.469639452448587e+307
     * fixed / scientific is now handled when writing the value
     * if it would be larger than 15 digits, it's written as scientific
     */
    // stream->setf( std::ios_base::fixed, std::ostream::floatfield );

    // automatically stringify bool to "true" or "false"
    stream->setf( std::ios_base::boolalpha );
}

int JsonOut::tell()
{
    return stream->tellp();
}

void JsonOut::seek( int pos )
{
    stream->clear();
    stream->seekp( pos );
    need_separator = false;
}

void JsonOut::write_indent()
{
    std::fill_n( std::ostream_iterator<char>( *stream ), indent_level * 2, ' ' );
}

void JsonOut::write_separator()
{
    if( !need_separator ) {
        return;
    }
    stream->put( ',' );
    if( pretty_print ) {
        // Wrap after seperator between objects and between members of top-level objects.
        if( indent_level < 2 || need_wrap.back() ) {
            stream->put( '\n' );
            write_indent();
        } else {
            // Otherwise pad after commas.
            stream->put( ' ' );
        }
    }
    need_separator = false;
}

void JsonOut::write_member_separator()
{
    if( pretty_print ) {
        stream->write( ": ", 2 );
    } else {
        stream->put( ':' );
    }
    need_separator = false;
}

void JsonOut::start_pretty()
{
    if( pretty_print ) {
        indent_level += 1;
        // Wrap after top level object and array opening.
        if( indent_level < 2 || need_wrap.back() ) {
            stream->put( '\n' );
            write_indent();
        } else {
            // Otherwise pad after opening.
            stream->put( ' ' );
        }
    }
}

void JsonOut::end_pretty()
{
    if( pretty_print ) {
        indent_level -= 1;
        // Wrap after ending top level array and object.
        // Also wrap in the special case of exiting an array containing an object.
        if( indent_level < 1 || need_wrap.back() ) {
            stream->put( '\n' );
            write_indent();
        } else {
            // Otherwise pad after ending.
            stream->put( ' ' );
        }
    }
}

void JsonOut::start_object( bool wrap )
{
    if( need_separator ) {
        write_separator();
    }
    stream->put( '{' );
    need_wrap.push_back( wrap );
    start_pretty();
    need_separator = false;
}

void JsonOut::end_object()
{
    end_pretty();
    need_wrap.pop_back();
    stream->put( '}' );
    need_separator = true;
}

void JsonOut::start_array( bool wrap )
{
    if( need_separator ) {
        write_separator();
    }
    stream->put( '[' );
    need_wrap.push_back( wrap );
    start_pretty();
    need_separator = false;
}

void JsonOut::end_array()
{
    end_pretty();
    need_wrap.pop_back();
    stream->put( ']' );
    need_separator = true;
}

void JsonOut::write_null()
{
    if( need_separator ) {
        write_separator();
    }
    stream->write( "null", 4 );
    need_separator = true;
}

void JsonOut::write( const std::string &val )
{
    if( need_separator ) {
        write_separator();
    }
    stream->put( '"' );
    for( const auto &i : val ) {
        unsigned char ch = i;
        if( ch == '"' ) {
            stream->write( "\\\"", 2 );
        } else if( ch == '\\' ) {
            stream->write( "\\\\", 2 );
        } else if( ch == '/' ) {
            // don't technically need to escape this
            stream->put( '/' );
        } else if( ch == '\b' ) {
            stream->write( "\\b", 2 );
        } else if( ch == '\f' ) {
            stream->write( "\\f", 2 );
        } else if( ch == '\n' ) {
            stream->write( "\\n", 2 );
        } else if( ch == '\r' ) {
            stream->write( "\\r", 2 );
        } else if( ch == '\t' ) {
            stream->write( "\\t", 2 );
        } else if( ch < 0x20 ) {
            // convert to "\uxxxx" unicode escape
            stream->write( "\\u00", 4 );
            stream->put( ( ch < 0x10 ) ? '0' : '1' );
            char remainder = ch & 0x0F;
            if( remainder < 0x0A ) {
                stream->put( '0' + remainder );
            } else {
                stream->put( 'A' + ( remainder - 0x0A ) );
            }
        } else {
            stream->put( ch );
        }
    }
    stream->put( '"' );
    need_separator = true;
}

template<size_t N>
void JsonOut::write( const std::bitset<N> &b )
{
    if( need_separator ) {
        write_separator();
    }
    std::string converted = b.to_string();
    stream->put( '"' );
    for( auto &i : converted ) {
        unsigned char ch = i;
        stream->put( ch );
    }
    stream->put( '"' );
    need_separator = true;
}

void JsonOut::write( const JsonSerializer &thing )
{
    if( need_separator ) {
        write_separator();
    }
    thing.serialize( *this );
    need_separator = true;
}

void JsonOut::member( const std::string &name )
{
    write( name );
    write_member_separator();
}

void JsonOut::null_member( const std::string &name )
{
    member( name );
    write_null();
}

JsonError::JsonError( const std::string &msg )
    : std::runtime_error( msg )
{
}

std::ostream &operator<<( std::ostream &stream, const JsonError &err )
{
    return stream << err.what();
}

// Need to instantiate those template to make them available for other compilation units.
// Currently only bitsets of size 12 are loaded / stored, if you need other sizes, either explicitly
// instantiate them here, or move the templated read/write functions into the header.
template void JsonOut::write<12>( const std::bitset<12> & );
template bool JsonIn::read<12>( std::bitset<12> &, bool throw_on_error );

JsonIn &JsonValue::seek() const
{
    jsin_.seek( pos_ );
    return jsin_;
}

JsonValue JsonObject::get_member( const std::string &name ) const
{
    const auto member = find_member( name );
    if( !jsin || !member ) {
        throw_error( "missing required field \"" + name + "\" in object: " + str() );
    }
    mark_visited_at( member->slot );
    return JsonValue( *jsin, member->offset );
}
