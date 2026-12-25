#include "preload_config.h"

#include "fstream_utils.h"
#include "json.h"
#include "utils/path_info.h"

#include <optional>
#include <string>
#include <string_view>

namespace preload_config
{

namespace
{

struct state_t {
    compute_accel accel{ compute_accel::auto_select };
    std::optional<compute_accel> accel_override;
    std::string gpu_backend;
    std::optional<std::string> gpu_backend_override;
};

state_t s_state;

} // namespace

auto load() -> void
{
    read_from_file_json(
        PATH_INFO::preload(),
    [&]( JsonIn & jsin ) {
        const auto jObj = jsin.get_object();
        // Files written by the tiles frontend also hold its settings.
        jObj.allow_omitted_members();

        s_state.accel = compute_accel_from_string(
                            jObj.get_string( "compute_acceleration", "auto" ) //
                        );

        s_state.gpu_backend = jObj.get_string( "gpu_backend", "" );
    },
    true );
}

auto save() -> void
{
    write_to_file( PATH_INFO::preload(), [&]( std::ostream & fout ) {
        JsonOut jout( fout, true );
        jout.start_object();
        jout.member( "compute_acceleration",
                     std::string{ compute_accel_to_string( s_state.accel ) } );
        if( !s_state.gpu_backend.empty() ) {
            jout.member( "gpu_backend", s_state.gpu_backend );
        }
        jout.end_object();
    }, "preload config" );
}

auto get_compute_accel() -> compute_accel { return s_state.accel_override.value_or( s_state.accel ); }
auto set_compute_accel( compute_accel val ) -> void               { s_state.accel = val; }
auto override_compute_accel( std::optional<compute_accel> val ) -> void { s_state.accel_override = val; }

auto get_gpu_backend_override() -> std::string_view
{
    return s_state.gpu_backend_override ? *s_state.gpu_backend_override : s_state.gpu_backend;
}
auto set_gpu_backend_override( const std::optional<std::string_view> s ) -> void
{
    s_state.gpu_backend_override = s ? std::optional( std::string( *s ) ) : std::nullopt;
}

auto compute_accel_from_string( std::string_view s ) -> compute_accel
{
    if( s == "off" || s == "cpu" || s == "cpu_compute" ) { return compute_accel::cpu; }
    if( s == "force" || s == "gpu" || s == "hardware" ) { return compute_accel::gpu; }
    if( s == "software" || s == "gpu_software" ) { return compute_accel::gpu_software; }
    return compute_accel::auto_select;
}

auto compute_accel_to_string( compute_accel val ) -> std::string_view
{
    switch( val ) {
        case compute_accel::cpu:
            return "cpu";
        case compute_accel::gpu:
            return "gpu";
        case compute_accel::gpu_software:
            return "gpu_software";
        default:
            return "auto";
    }
}

} // namespace preload_config
