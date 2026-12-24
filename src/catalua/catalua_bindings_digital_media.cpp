#include "catalua/lua_options.h"
#include "catalua_bindings.h"
#include "catalua_bindings_utils.h"
#include "catalua_luna.h"
#include "catalua_luna_doc.h"
#include "character.h"
#include "flag.h"
#include "item.h"
#include "item/book_scanning.h"
#include "item/digital_media.h"
#include "item/digital_recipes.h"
#include "itype.h"
#include "mtype.h"
#include "player.h"
#include "recipe.h"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace {

/// Copies files from storage media to a reader, from the options of digital_media.download.
auto lua_download(item& reader, const sol::table& opts) -> int {
    static constexpr auto known = std::to_array<std::string_view>(
        {"from", "who", "only_reading_material"});
    cata::reject_unknown_options("digital_media.download", opts, known);
    auto& media = opts.get<item&>("from");
    auto& who = opts.get<Character&>("who");
    return opts.get_or("only_reading_material", false)
             ? download_digital_reading_material(reader, media, who)
             : download_digital_files(reader, media, who);
}

/// Copies files from a reader to storage media, from the options of digital_media.upload.
auto lua_upload(item& reader, const sol::table& opts) -> int {
    static constexpr auto known = std::to_array<std::string_view>({"to", "who", "file"});
    cata::reject_unknown_options("digital_media.upload", opts, known);
    return upload_digital_files(
        opts.get<const Character&>("who"),
        {.source = reader,
         .destination = opts.get<item&>("to"),
         .file = opts.get_or<item*>("file", nullptr)});
}

} // namespace

auto cata::detail::reg_digital_media(sol::state& lua) -> void {
    DOC("Files on readers, cameras and storage media. A file is an item inside the device.");
    auto lib = luna::begin_lib(lua, "digital_media");

    DOC("Whether an item is a file.");
    luna::set_fx(lib, "is_file", &is_digital_file);
    DOC("Whether a file is a book or holds a text to read.");
    luna::set_fx(lib, "is_reading_material", &is_digital_reading_material);
    DOC("Whether an item holds a saved text, other than what its type says.");
    luna::set_fx(lib, "has_saved_text", [](const item& file) -> bool {
        return !file.snip_id.is_null() || !file.type->snippet_category.empty()
            || file.has_var("description");
    });
    DOC("Whether an item is removable storage, such as a memory card. A reader is not.");
    luna::set_fx(lib, "is_storage", &is_digital_storage_media);
    DOC("Whether files can be written to an item: it is removable storage and not encrypted.");
    luna::set_fx(lib, "is_writable_storage", &is_writable_digital_media);
    DOC("Whether a reader can scan this book or text.");
    luna::set_fx(lib, "is_scannable", &is_scannable_text);
    DOC("Whether a reader has a port that the storage fits.");
    luna::set_fx(lib, "can_access", &digital_reader_can_access_storage);

    DOC("Rolls what a device holds when it is used for the first time, and brings files of old saves up to date.");
    luna::set_fx(lib, "initialize", &initialize_digital_media);
    DOC("Brings files of old saves up to date.");
    luna::set_fx(lib, "migrate", &migrate_legacy_digital_media);
    DOC("Copies the files of `from` that the reader does not have yet. Returns how many.");
    DOC_PARAMS("reader: Item",
               "opts: { from: Item, who: Character, only_reading_material: boolean? }");
    luna::set_fx(lib, "download", &lua_download);
    DOC("Copies the files of a reader, or only `file`, that `to` does not have yet. Returns how many.");
    DOC_PARAMS("reader: Item", "opts: { to: Item, who: Character, file: Item? }");
    luna::set_fx(lib, "upload", &lua_upload);
    DOC("Encrypts or decrypts removable storage. Returns whether the item is that.");
    luna::set_fx(lib, "set_encrypted", &set_digital_media_encryption);
    DOC("Erases all files and saved data. Returns whether the item can hold any.");
    luna::set_fx(lib, "wipe", &wipe_digital_storage);
    DOC("Starts to scan a book or text into a reader. Returns whether it started.");
    DOC_PARAMS("who: Character", "opts: { reader: Item, book: Item }");
    luna::set_fx(lib, "start_scan", [](Character& who, const sol::table& opts) -> bool {
        static constexpr auto known = std::to_array<std::string_view>({"reader", "book"});
        cata::reject_unknown_options("digital_media.start_scan", opts, known);
        return start_book_scan(who, opts.get<item&>("reader"), opts.get<item&>("book"));
    });

    DOC("The character learns the monsters of the genome samples in a device.");
    luna::set_fx(lib, "record_genome_samples", &record_digital_genome_samples);
    DOC("The genome samples that a character carries, except in encrypted storage.");
    DOC_RETURNS("Item[]");
    luna::set_fx(lib, "get_genomes", &digital_genome_samples);
    DOC("The storage media that a character carries and that can take a genome sample.");
    DOC_RETURNS("Item[]");
    luna::set_fx(lib, "get_genome_storage", &digital_genome_storage);
    DOC("Monsters with a photo or a genome sample in a device, in the order of their ids. `quality` is 0 to 5, or -1 for only a sample.");
    DOC_RETURNS("{ type: MonsterTypeId, quality: integer }[]");
    luna::set_fx(
        lib, "get_monster_photos", [](const item& reader, sol::this_state state) -> sol::table {
            auto lua = sol::state_view(state);
            auto out = lua.create_table();
            for (const auto& [type, quality] : digital_monster_photos(reader)) {
                out.add(lua.create_table_with("type", type, "quality", quality));
            }
            return out;
        });
    DOC("The file that a camera saves its photos in. Creates it if there is none.");
    luna::set_fx(lib, "get_album", &camera_photo_collection);
    DOC("The file that a camera saves its photos in, or nil.");
    DOC_RETURNS("Item?");
    luna::set_fx(lib, "find_album", [](item& camera) -> sol::optional<item&> {
        const auto album = find_camera_photo_collection(camera);
        return album ? sol::optional<item&>(album->get()) : sol::nullopt;
    });
    DOC("Tells that a camera saved a photo: `count` is how many its file holds now. Storage that has an older copy takes the file again.");
    luna::set_fx(lib, "update_album", &update_camera_photo_collection);
    DOC("The recipes in a file.");
    DOC_RETURNS("RecipeId[]");
    luna::set_fx(lib, "get_recipes", [](const item& file) -> std::vector<recipe_id> {
        auto out = std::vector<recipe_id>{};
        for (const auto& entry : digital_file_recipes(file)) { out.push_back(entry.recipe); }
        return out;
    });

    DOC("The music that a reader has selected: how many `songs` it has, and `morale_cap`, the most morale that it gives.");
    DOC_RETURNS("{ songs: integer, morale_cap: integer }");
    luna::set_fx(
        lib, "get_selected_music", [](const item& reader, sol::this_state lua) -> sol::table {
            const auto music = digital_music_playing(reader);
            return sol::state_view(lua)
                .create_table_with("songs", music.songs, "morale_cap", music.morale_cap);
        });
    DOC("Selects music that the character has not heard too recently. If there is none, says so and returns false.");
    luna::set_fx(lib, "select_music", &digital_music_ready);
    DOC("How long until the character enjoys a music file again.");
    luna::set_fx(lib, "get_music_cooldown", &digital_music_cooldown_remaining);
    DOC("Plays a music file on the reader that holds it. Returns whether it plays.");
    DOC_PARAMS("who: Character", "opts: { reader: Item, file: Item }");
    luna::set_fx(lib, "listen", [](Character& who, const sol::table& opts) -> bool {
        static constexpr auto known = std::to_array<std::string_view>({"reader", "file"});
        cata::reject_unknown_options("digital_media.listen", opts, known);
        return listen_to_digital_music(
            *who.as_player(), opts.get<item&>("reader"), opts.get<item&>("file"));
    });
    DOC("Ends the selected music, so that the character has to wait before hearing it again.");
    luna::set_fx(lib, "finish_music", &finish_digital_music);

    luna::finalize_lib(lib);
}
