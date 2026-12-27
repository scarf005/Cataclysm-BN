#pragma once

#include "color.h"
#include "data_vars_cvt.h"
#include "hash_utils.h"
#include "json.h"
#include "math/line.h"
#include <concepts>
#include <cstdint>
#include <unordered_map>

struct SDL_Color;

struct RGBColor {
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;

    constexpr RGBColor() = default;
    constexpr RGBColor( const uint8_t r, const uint8_t g, const uint8_t b, const uint8_t a ) : r{r}, g{g},
        b{b}, a{a} {}
    /// Templates, so only tiles code that has the full SDL_Color instantiates them.
    template<std::same_as<SDL_Color> C>
    constexpr RGBColor( const C &c ) : r( c.r ), g( c.g ), b( c.b ), a( c.a ) {}
    template<std::same_as<SDL_Color> C>
    constexpr operator C() const { return C{ r, g, b, a }; }
    void serialize( JsonOut & ) const;
    void deserialize( JsonIn & );

    static std::optional<RGBColor> try_parse( const std::string &str );
    static std::pair<RGBColor, std::string> random_named( std::string fuzzy_match = "" );
    static std::unordered_map<RGBColor, std::string> get_all_named_colors();

    static void load_named_color( const JsonObject &jo, const std::string &src );
    static void unload_names();

    std::string friendly_name() const;

    bool operator==( const RGBColor &other ) const {
        return r == other.r && g == other.g && b == other.b && a == other.a;
    }
};

struct RGBColorPair {
    RGBColor bg;
    RGBColor fg;
    void serialize( JsonOut & ) const;
    void deserialize( JsonIn & );
};

//auto rgb_from_hex_string( std::string str ) -> RGBColor;
auto curses_color_to_RGB( const nc_color &color ) -> RGBColor;

template<> struct std::hash<RGBColor> {
    std::size_t operator()( const RGBColor &color ) const noexcept {
        std::size_t hash = 0;
        cata::hash_combine( hash, color.r );
        cata::hash_combine( hash, color.g );
        cata::hash_combine( hash, color.b );
        cata::hash_combine( hash, color.a );
        return hash;
    }
};

namespace detail
{
struct RGBColorConverter {
    using value_type = RGBColor;
    bool operator()( const std::string &str, RGBColor &col ) const;
    bool operator()( const RGBColor &col, std::string &str ) const;
    static bool should_cache( const std::string &s, const RGBColor &c );
};
} // namespace detail

template<>
struct data_vars::type_converter<RGBColor> {
    using type = cached_converter<::detail::RGBColorConverter, 512>;
};
