#pragma once

#include <functional>
#include <cstdint>
#include <memory>
#include <nlohmann/json_fwd.hpp>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include "json.h"
#include "options.h"
#include "type_id.h"
#include "coordinates.h"
#include "fstream_utils.h"

namespace calculation
{
struct world_answer;
} // namespace calculation

class avatar;

class save_t
{
    private:
        std::string name;

        save_t( const std::string &name );

    public:
        std::string decoded_name() const;
        std::string base_path() const;

        static save_t from_save_id( const std::string &save_id );
        static save_t from_base_path( const std::string &base_path );

        bool operator==( const save_t &rhs ) const {
            return name == rhs.name;
        }
        bool operator!=( const save_t &rhs ) const {
            return !operator==( rhs );
        }
        save_t( const save_t & ) = default;
        save_t &operator=( const save_t & ) = default;
};

enum save_format : int {
    /** Legacy save layout; uncompressed JSON as loose files */
    V1 = 0,

    /** Current save format - compressed tuples in SQLite3 */
    V2_COMPRESSED_SQLITE3 = 1,
};

/// The save has the document, but nothing can read it. The server keeps a copy when it is replaced.
struct damaged_document : std::runtime_error {
    using std::runtime_error::runtime_error;
};

/**
 * Structure containing metadata about a world. No actual world data is processed here.
 *
 * The actual instances are owned by the worldfactory class. All other classes should
 * only have a pointer to one of these owned instances.
 */
struct WORLDINFO {
    public:
        /**
         * @returns A path to a folder in the file system that should contain
         * all the world specific files. It depends on @ref world_name,
         * changing that will also change the result of this function.
         */
        std::string folder_path() const;

        std::string world_name;
        options_manager::options_container WORLD_OPTIONS;
        std::vector<save_t> world_saves;
        save_format world_save_format;

        /**
         * A (possibly empty) list of (idents of) mods that
         * should be loaded for this world.
         */
        std::vector<mod_id> active_mod_order;

        WORLDINFO();
        /// Use the saved name without drawing a random name during world discovery.
        explicit WORLDINFO( const std::string &name );
        void COPY_WORLD( const WORLDINFO *world_to_copy );

        bool save_exists( const save_t &name ) const;
        void add_save( const save_t &name );

        bool save( bool is_conversion = false ) const;

        void load_options( JsonIn &jsin );
        bool load_options();
};

/// Finish or undo conversions that ended early in a folder of worlds.
auto recover_worlds( const std::string &saves ) -> void;
/// Give a V1 world the current format, and keep the old one in the requested backup folder if it fits. Returns its actual name.
auto convert_world( const std::string &folder, const std::string &backup ) -> std::string;

/// The save folder of a game. exp-server alone reads and writes it, and has one world open at a time.
class world
{
    public:
        /// Throws if the server cannot open the world, for example while another game has it.
        world( WORLDINFO *info );
        ~world();

        WORLDINFO *info;

        /// The game is new or completely loaded. The server refuses every write before that, so that a
        /// failed load cannot replace a save.
        auto allow_saves() -> void;
        /// Go back to the last save before a load. No writes work until allow_saves(), also if this throws.
        auto reopen() -> void;

        /// The writes between start and commit reach the save folder together or not at all. Other
        /// writes reach it at once.
        /**@{*/
        void start_save_tx();
        int64_t commit_save_tx();
        auto rollback_save_tx() -> void;
        auto is_save_tx_active() const -> bool { return save_tx_start_ts != 0; }
        /// Let go of the files of the character, so that they can be moved.
        void release_player_db();
        /// The character gets another save id and keeps what it knows of the map.
        auto rename_player( const std::string &from, const std::string &to ) -> bool;
        /**@}*/

        /*
         * Targeted/domain-specific file operations. Different save formats may choose to
         * lay out files differently, so centralize file placement logic here rather than
         * scattering it throughout the codebase.
         */
        // Dimension-aware overloads.
        // dim_id == "" is the main world.
        // Obtain dim_id from the owning buffer, not global state.

        bool read_map_omt( const std::string &dim_id, const tripoint_abs_omt &omt_addr,
                           file_read_json_fn reader ) const;
        bool write_map_omt( const std::string &dim_id, const tripoint_abs_omt &omt_addr,
                            file_write_fn writer ) const;

        /// Saved squares of an overmap as hex bits, excluding unsaved submaps in memory.
        auto made_map_omts( const std::string &dim_id,
                            const point_abs_om &om_addr ) const -> std::string;

        /// Borrow a square. The server does not lend it again before it is given back. Returns false if
        /// nobody has made it yet: it belongs to the caller then.
        auto borrow_map_omt( const std::string &dim_id, const tripoint_abs_omt &omt_addr,
                             file_read_json_fn reader ) const -> bool;
        /// Without a writer the square is as the server saw it last: when it lent the square, or when
        /// the last save put it.
        auto give_back_map_omt( const std::string &dim_id, const tripoint_abs_omt &omt_addr,
                                file_write_fn writer ) const -> void;
        /// All squares of a dimension are gone from memory, and changes since the last save do not count.
        auto forget_map_omts( const std::string &dim_id ) const -> void;

        bool overmap_exists( const std::string &dim_id, const point_abs_om &p ) const;
        bool read_overmap( const std::string &dim_id, const point_abs_om &p,
                           file_read_fn reader ) const;
        bool read_overmap_player_visibility( const std::string &dim_id, const point_abs_om &p,
                                             file_read_fn reader );
        bool write_overmap( const std::string &dim_id, const point_abs_om &p,
                            file_write_fn writer ) const;
        bool write_overmap_player_visibility( const std::string &dim_id, const point_abs_om &p,
                                              file_write_fn writer );

        bool read_player_mm_omt( const std::string &dim_id, const tripoint_abs_mmr &p,
                                 file_read_json_fn reader );
        bool write_player_mm_omt( const std::string &dim_id, const tripoint_abs_mmr &p,
                                  file_write_fn writer );

        // Legacy overloads without dim_id — do not call from background threads.

        /** @deprecated Use overmap_exists(dim_id, ...) */ // NOLINT(cata-text-style)
        bool overmap_exists( const point_abs_om &p ) const;
        /** @deprecated Use read_player_mm_omt(dim_id, ...) */ // NOLINT(cata-text-style)
        bool read_player_mm_omt( const tripoint_abs_mmr &p, file_read_json_fn reader );
        /** @deprecated Use write_player_mm_omt(dim_id, ...) */ // NOLINT(cata-text-style)
        bool write_player_mm_omt( const tripoint_abs_mmr &p, file_write_fn writer );

        /*
         * Player-specific file operations. Paths will be prefixed with the player's save ID.
         */
        bool player_file_exist( const std::string &path );
        bool write_to_player_file( const std::string &path, file_write_fn writer,
                                   const char *fail_message = nullptr );
        bool read_from_player_file( const std::string &path, file_read_fn reader,
                                    bool optional = true );
        bool read_from_player_file_json( const std::string &path, file_read_json_fn reader,
                                         bool optional = true );

        /*
         * Generic file operations, acting as a catch-all for miscellaneous save files
         * living in the root of the world directory.
         */
        bool file_exist( const std::string &path ) const;

        /**
         * If fail_message is provided, this method will eat any exceptions and display a popup with the
         * exception detail and the message. If fail_message is not provided, the exception will be
         * propagated.
         *
         * To eat any exceptions and not display a popup, pass the empty string as fail_message.
         *
         * @param path The path to write to.
         * @param writer The function that writes to the file.
         * @param fail_message The message to display if the write fails.
         * @return True if the write was successful, false otherwise.
         */
        bool write_to_file( const std::string &path, file_write_fn writer,
                            const char *fail_message = nullptr ) const;
        bool read_from_file( const std::string &path, file_read_fn reader,
                             bool optional = true ) const;
        bool read_from_file_json( const std::string &path, file_read_json_fn reader,
                                  bool optional = true ) const;
        /// The next save keeps a copy of this file, whose damage showed only after it was read.
        auto keep_unreadable( const std::string &path ) const -> void;
        /// Whether a game can load every file of the world and of this character, if there is one. Call
        /// it before anything changes for the load. Tells the player what is wrong with which file.
        auto ready_to_load( const std::string &save_id = {} ) const -> bool;
        /// Whether every file was read since the world was opened. One can be lost after ready_to_load()
        /// too. Call it before allow_saves(). Tells the player if not.
        auto loaded_whole() const -> bool;
        auto has_dimension_data( const std::string &dim_id ) -> bool;
        auto delete_dimension_data( const std::string &dim_id ) -> bool;

        /// Send a request about this world, which is opened first if another one is. Throws what the
        /// server refused.
        auto request( const std::string &method, nlohmann::json params,
                      std::optional<std::string_view> document = std::nullopt ) const
        -> calculation::world_answer;

    private:
        /** If non-zero, indicates we're in the middle of a save event */
        int64_t save_tx_start_ts = 0;
        /// The open save on the server.
        uint64_t save_number = 0;
        bool saves_allowed = false;
        /// What the load could not read and must not go on without, and why.
        mutable std::string lost_file;

        /// Open the world if another one is open, or in any case `again`. Returns its number.
        auto open( bool again ) const -> uint64_t;
        auto exists( const nlohmann::json &name ) const -> bool;
        auto read( const nlohmann::json &name, file_read_fn reader ) const -> bool;
        /// Read what the server had under this name. Tells the server if that is damaged.
        auto parse( const nlohmann::json &name, calculation::world_answer answer,
                    file_read_fn reader ) const -> bool;
        auto read_json( const nlohmann::json &name, file_read_json_fn reader ) const -> bool;
        auto write( const nlohmann::json &name, file_write_fn writer ) const -> bool;
};
