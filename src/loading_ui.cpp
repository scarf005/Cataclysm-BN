#include "loading_ui.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "utils/algo.h"
#include "cached_options.h"
#include "color.h"
#include "debug.h"
#include "filesystem.h"
#include "input.h"
#include "game_client/loading_ui_client.h"
#include "utils/path_info.h"
#include "options.h"
#include "mod_manager.h"
#include "output.h"
#include "math/point.h"
#include "math/rng_scope.h"
#include "utils/string_utils.h"
#include "translations.h"
#include "ui.h"
#include "ui_manager.h"
#include "worldfactory.h"

namespace
{

auto log_loading_image( const std::string &message ) -> void
{
    static auto logged_messages = std::unordered_set<std::string> {};
    if( logged_messages.insert( message ).second ) {
        DebugLog( DL::Info, DC::Main ) << "[loading_images] " << message;
    }
}

auto get_loading_image_search_roots( const MOD_INFORMATION &mod ) -> std::unordered_set<std::string>
{
    using namespace std::views;

    const auto modinfo_root = mod.path_full.empty() ? std::string{} :
                              std::filesystem::path( mod.path_full ).parent_path().generic_string();

    const auto root_paths = std::array<std::string, 2> { mod.path, modinfo_root };
    return root_paths
    | filter( []( const std::string & root_path ) { return !root_path.empty(); } )
    | transform( []( const std::string & root_path ) { return std::filesystem::path( root_path ).lexically_normal().generic_string(); } )
    | std::ranges::to<std::unordered_set>();
}

auto path_is_inside_root( const std::filesystem::path &root_path,
                          const std::filesystem::path &candidate_path ) -> bool
{
    const auto normalized_root = root_path.lexically_normal();
    const auto normalized_candidate = candidate_path.lexically_normal();
    const auto mismatch = std::mismatch( normalized_root.begin(), normalized_root.end(),
                                         normalized_candidate.begin(), normalized_candidate.end() );
    return mismatch.first == normalized_root.end();
}

auto can_choose_loading_image_path() -> bool { return world_generator != nullptr && world_generator->active_world; }

auto get_loading_image_author( const std::string &loading_image_path ) -> std::optional<std::string>
{
    const auto image_stem = std::filesystem::path( loading_image_path ).stem().generic_string();
    const auto author_parts = string_split( image_stem, '_' );

    if( author_parts.size() < 2 || author_parts.front().empty() ) { return {}; }
    return author_parts.front();
}

struct loading_image_match_options {
    const MOD_INFORMATION &mod;
    const std::string &image_name;
};

auto has_loading_image_extension( const std::string &path ) -> bool
{
    static const auto exts = std::unordered_set<std::string> { ".png", ".jpg", ".jpeg", ".bmp", ".gif", ".webp" };
    auto ext = std::filesystem::path( path ).extension().generic_string();
    std::ranges::transform( ext, ext.begin(), []( const unsigned char ch ) { return static_cast<char>( std::tolower( ch ) ); } );

    return exts.contains( ext );
}

auto get_loading_images_from_directory( const std::string &directory_path ) ->
std::vector<std::string>
{
    using namespace std::views;

    return get_files_from_path( "", directory_path, true )
    | filter( []( const std::string & path ) { return file_exist( path ) && has_loading_image_extension( path ); } )
    | std::ranges::to<std::vector>();
}

auto get_loading_image_matches_at_root( const std::string &image_name,
                                        const std::string &root_path ) -> std::vector<std::string>
{
    using namespace std::views;

    const auto normalized_root = std::filesystem::path( root_path ).lexically_normal();
    const auto direct_path = ( normalized_root / image_name ).lexically_normal();
    if( !path_is_inside_root( normalized_root, direct_path ) ) {
        log_loading_image( string_format( "mod loading image '%s' escapes root '%s'",
                                          image_name, root_path ) );
        return {};
    }

    const auto normalized_direct_path = direct_path.generic_string();
    if( file_exist( normalized_direct_path ) &&
        has_loading_image_extension( normalized_direct_path ) ) {
        return { normalized_direct_path };
    }
    if( dir_exist( normalized_direct_path ) ) {
        return get_loading_images_from_directory( normalized_direct_path );
    }

    const auto image_filename = std::filesystem::path( image_name ).filename().generic_string();
    if( image_filename.empty() ) {
        return {};
    }

    const auto author_prefixed_filename = "_" + image_filename;

    return get_files_from_path( image_filename, root_path, true, true )
           | filter( [&normalized_root, &image_filename,
                      &author_prefixed_filename]( const std::string & path ) {
        const auto normalized_path = std::filesystem::path( path ).lexically_normal();
        const auto filename = normalized_path.filename().generic_string();
        return path_is_inside_root( normalized_root, normalized_path )
               && file_exist( path )
               && has_loading_image_extension( path )
               && ( filename == image_filename || filename.ends_with( author_prefixed_filename ) );
    } )
    | std::ranges::to<std::vector>();
}

auto get_loading_image_matches( const loading_image_match_options &opts ) ->
std::vector<std::string>
{
    using namespace cata::ranges;

    return get_loading_image_search_roots( opts.mod )
    | flat_map( [&]( const std::string & root_path ) { return get_loading_image_matches_at_root( opts.image_name, root_path ); } )
    | std::ranges::to<std::vector>();
}

auto get_loading_image_matches_for_mod( const MOD_INFORMATION *mod ) -> std::vector<std::string>
{
    using namespace cata::ranges;

    return mod->loading_images
    | flat_map( [mod]( const std::string & image_name ) { return get_loading_image_matches( loading_image_match_options{ .mod = *mod, .image_name = image_name } ); } )
    | std::ranges::to<std::vector>();
}

auto get_loading_image_paths( const std::vector<mod_id> &mods ) -> std::unordered_set<std::string>
{
    using namespace cata::ranges;
    using namespace std::views;

    const auto paths = mods
    | filter( []( const mod_id & mod ) { return mod.is_valid(); } )
    | transform( []( const mod_id & mod ) { return &*mod; } )
    | filter( []( const MOD_INFORMATION * mod ) { return !mod->loading_images.empty(); } )
    | flat_map( get_loading_image_matches_for_mod )
    | std::ranges::to<std::vector>();
    return std::unordered_set<std::string>( paths.begin(), paths.end() );
}

auto choose_loading_image_paths() -> std::vector<std::string>
{
    if( !can_choose_loading_image_path() ) { return {}; }

    const auto &world_info = *world_generator->active_world->info;
    const auto candidate_set = get_loading_image_paths( world_info.active_mod_order );
    auto candidates = std::vector<std::string>( candidate_set.begin(), candidate_set.end() );
    std::shuffle( candidates.begin(), candidates.end(), rng_gfx_engine() );
    return candidates;
}
} // namespace

auto advance_loading_image( loading_image_selection_state &state ) -> bool
{
    if( state.paths.empty() ) {
        state.current_path.clear();
        state.current_author.reset();
        return false;
    }
    if( state.next_path >= state.paths.size() ) {
        state.next_path = 0;
    }

    state.current_path = state.paths[state.next_path++];
    state.current_author = get_loading_image_author( state.current_path );
    return true;
}

loading_image_splash::loading_image_splash()
{
    ui_background = std::make_unique<background_pane>();
}

loading_image_splash::~loading_image_splash() = default;

loading_ui::loading_ui( bool display )
{
    if( display && !test_mode ) {
        menu = std::make_unique<uilist>();
        menu->settext( _( "Loading" ) );
    }
}

namespace
{
auto loading_observer = game_client::loading_observer {};
// Only the game thread may write to the client, and it is the one that sets the observer.
auto observer_thread = std::thread::id {};

auto observed() -> bool
{
    return loading_observer != nullptr && std::this_thread::get_id() == observer_thread;
}
} // namespace

auto game_client::set_loading_observer( const loading_observer observer ) -> void
{
    ::loading_observer = observer;
    observer_thread = std::this_thread::get_id();
}

game_client::waiting_notice::~waiting_notice()
{
    if( shown_ && observed() ) { ::loading_observer( { .done = true } ); }
}

auto game_client::waiting_notice::refresh() -> void
{
    const auto now = std::chrono::steady_clock::now();
    if( !observed() || now < next_ ) { return; }
    // Repeated, so that a client can tell a long wait from an engine that hangs.
    next_ = now + std::chrono::seconds( 2 );
    shown_ = true;
    ::loading_observer( { .title = _( "Please wait…" ) } );
}

void loading_ui::report()
{
    if( menu == nullptr || !observed() ) { return; }
    reported = true;
    auto &selection = loading_image_selection;
    if( get_option<bool>( "LOADING_SCREEN_IMAGES" ) ) {
        if( !selection.lookup_attempted && can_choose_loading_image_path() ) {
            selection.paths = choose_loading_image_paths();
            selection.next_path = 0;
            selection.lookup_attempted = true;
        }
        if( !loading_image_selected && selection.lookup_attempted ) {
            loading_image_selected = true;
            advance_loading_image( selection );
        }
    }
    auto progress = game_client::loading_progress{ .title = menu->text };
    for( const auto &entry : menu->entries ) {
        progress.entries.push_back( remove_color_tags( entry.txt ) );
    }
    progress.index = static_cast<std::size_t>( std::max( menu->selected, 0 ) );
    if( !selection.current_path.empty() ) {
        // The client knows the base path, not the working directory this path was found from.
        const auto path = std::filesystem::path( selection.current_path ).lexically_normal();
        const auto relative = path.lexically_relative( std::filesystem::path(
                                  PATH_INFO::base_path() ).lexically_normal() );
        progress.image = {
            .path = ( relative.empty() || *relative.begin() == ".." ? path : relative ).generic_string(),
            .author = selection.current_author
        };
    }
    loading_observer( progress );
}

loading_ui::~loading_ui()
{
    if( reported && observed() ) { loading_observer( { .done = true } ); }
}

void loading_ui::add_entry( const std::string &description )
{
    if( menu != nullptr ) {
        menu->addentry( menu->entries.size(), true, 0, description );
    }
}

void loading_ui::new_context( const std::string &desc )
{
    if( menu != nullptr ) {
        menu->reset();
        menu->settext( desc );
        loading_image_selected = false;
        ui = nullptr;
        ui_splash = nullptr;
    }
}

void loading_ui::init()
{
    if( menu != nullptr && ui == nullptr ) {
        ui_splash = std::make_unique<loading_image_splash>();

        ui = std::make_unique<ui_adaptor>();
        ui->on_screen_resize( [this]( ui_adaptor & ui ) { menu->reposition( ui ); } );
        menu->reposition( *ui );
        ui->on_redraw( [this]( ui_adaptor & ui ) {
            if( !get_option<bool>( "LOADING_PROGRESS_COMPACT" ) || menu->entries.empty() ) {
                menu->show( ui );
                return;
            }

            const int last = static_cast<int>( menu->entries.size() ) - 1;
            const int sel = std::clamp( menu->selected, 0, last );
            const int width = std::min( TERMX, 40 );
            const int row_width = width - 2;
            const double frac = last > 0 ? static_cast<double>( sel ) / last : 1.0;
            const int filled = std::clamp( static_cast<int>( std::lround( frac * row_width ) ), 0, row_width );

            catacurses::window w = catacurses::newwin( 4, width, point( ( TERMX - width ) / 2, TERMY - 4 ) );
            werase( w );
            draw_border( w, c_magenta );

            trim_and_print( w, point( 1, 1 ), row_width, c_white, menu->text );
            std::string row = utf8_truncate( remove_color_tags( menu->entries[sel].txt ), row_width );
            row += std::string( row_width - utf8_width( row, true ), ' ' );

            const utf8_wrapper row_wrapper( row );
            int col = 0;
            for( size_t i = 0; i < row_wrapper.length(); ++i ) {
                const std::string ch = row_wrapper.substr( i, 1 ).str();
                mvwprintz( w, point( 1 + col, 2 ), col < filled ? h_white : c_light_gray, "%s", ch );
                col += utf8_width( ch, true );
            }

            wnoutrefresh( w );
        } );
    }
}

void loading_ui::proceed()
{
    init();

    if( menu != nullptr && !menu->entries.empty() ) {
        if( menu->selected >= 0 && menu->selected < static_cast<int>( menu->entries.size() ) ) {
            // TODO: Color it red if it errored hard, yellow on warnings
            menu->entries[menu->selected].text_color = c_green;
        }

        if( menu->selected + 1 < static_cast<int>( menu->entries.size() ) ) {
            menu->scrollby( 1 );
        }
    }

    show();
}

void loading_ui::show()
{
    const auto new_context = ui == nullptr;
    init();

    // Presenting a frame is slow, more so when it waits for the display with VSync on, while
    // most entries take far less than a frame. So only a new context is always drawn.
    static auto last_redraw = std::chrono::steady_clock::time_point{};
    const auto now = std::chrono::steady_clock::now();
    if( menu != nullptr && ( new_context || now - last_redraw >= std::chrono::milliseconds( 100 ) ) ) {
        last_redraw = now;
        ui_manager::redraw();
        refresh_display();
        inp_mngr.pump_events();
        report();
    }
}
