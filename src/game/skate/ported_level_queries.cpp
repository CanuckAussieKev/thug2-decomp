// NOT ORIGINAL (round PORTGAP) - the ported levels' engine tests: ported_level_queries.h has what each answers and why.
#include "game/skate/ported_level_queries.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>

#include "base/core/checksums.h"
#include "engine/audio/music_api.h"
#include "engine/audio/music_player.h"
#include "engine/gfx/engine_parts.h"
#include "engine/script/cscript.h"
#include "engine/script/load.h"
#include "engine/script/names.h"
#include "engine/script/param_struct.h"
#include "game/save_cards/memcard_cfuncs.h"

namespace ported_career::level_queries {

namespace {

const uint32_t kTrackArtist = checksums::hash_from_text("trackartist");
const uint32_t kTrackTitle = checksums::hash_from_text("tracktitle");
constexpr const char* kBandSeparator = ": "; // (the music's titles: "band: track title" - LoadPermSongs' "%b: %t")

} // namespace

bool cfunc_script_is_running(script::Struct* params, script::Context /*context*/)
{
    uint32_t name = 0;
    if (!params->read_hash_value(0U, &name, 0) || name == 0U) {
        return false;
    }
    for (const script::Script* s = script::newest_script(); s; s = s->following()) {
        if ((s->spawn_flags() & script::kScriptFlagSpawned) != 0 && s->has_attached_script() &&
            script::script_refers_to(s, name)) {
            return true;
        }
    }
    return false;
}

bool cfunc_is_loading_screen_active(script::Struct* /*params*/, script::Context /*context*/)
{
    return render::engine_parts().loading_screen_up();
}

bool cfunc_mc_has_active_folder(script::Struct* params, script::Context context)
{
    return save_cards::card_is_in_slot(params, context);
}

bool cfunc_get_now_playing_track_info(script::Struct* /*params*/, script::Context context)
{
    const int track = audio::get_current_track();
    if (!audio::is_track_playing(0, track)) {
        return false;
    }
    const char* title = audio::track_title_at(track);
    if (title == nullptr) {
        return false;
    }
    const std::string text(title);
    const size_t split = text.find(kBandSeparator);
    const std::string band = split == std::string::npos ? std::string() : text.substr(0, split);
    const std::string song = split == std::string::npos ? text : text.substr(split + std::strlen(kBandSeparator));
    context.args()->append_word(kTrackArtist, band.c_str());
    context.args()->append_word(kTrackTitle, song.c_str());
    return true;
}

void register_script_functions()
{
    static const auto kFunctions = std::to_array<script::NativeCommand>({
        {.name = "ScriptIsRunning", .function = &cfunc_script_is_running},
        {.name = "IsLoadingScreenActive", .function = &cfunc_is_loading_screen_active},
        {.name = "MC_HasActiveFolder", .function = &cfunc_mc_has_active_folder},
        {.name = "GetNowPlayingTrackInfo", .function = &cfunc_get_now_playing_track_info},
    });
    script::install_script_functions(kFunctions);
}

} // namespace ported_career::level_queries
