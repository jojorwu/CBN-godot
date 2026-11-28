// CBN's sound API (sdlsound.h and the sfx:: functions src/sdlsound.cpp defines) on Godot audio.
// Soundpack loading, effect lookup and volume math are those of sdlsound.cpp; instead of SDL_mixer
// tracks, playback requests go through cbn_bridge to CbnAudio (cbn_audio.cpp). Game thread only.

#include "cbn_bridge.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "cached_options.h"
#include "debug.h"
#include "init.h"
#include "json.h"
#include "mod_manager.h"
#include "messages.h"
#include "options.h"
#include "path_info.h"
#include "rng.h"
#include "sdlsound.h"
#include "sounds.h"
#include "units_angle.h"
#include "world.h"
#include "worldfactory.h"

#define dbg(x) DebugLogFL((x),DC::SDL)

bool sounds::sound_enabled = false;

namespace
{

using steady = std::chrono::steady_clock; // not "clock": ::clock() from <ctime> would make it ambiguous
using id_and_variant = std::pair<std::string, std::string>;
using cbn_bridge::sound_cmd;

constexpr auto channel_count = static_cast<int>( sfx::channel::MAX_CHANNEL );
static_assert( channel_count <= std::tuple_size_v<decltype( cbn_bridge::state::sound_channels )> );

struct sound_effect {
    int volume = 100;
    std::string path; // absolute
    bool from_folder = false; // found in a mod's sound/ folder, see cbn_sound_load_mod_folders()
};

struct music_playlist {
    std::vector<std::pair<std::string, int>> entries; // absolute path, volume
    bool shuffle = false;
};

struct ambient_parameters {
    std::string id;
    std::string variant;
    int volume = 0;
    sfx::channel channel = sfx::channel::any;
    int fade_in_duration = 0;
    double pitch = -1;
    int loops = -1;
};

bool sound_init_success = false;
std::string current_soundpack_path;
std::map<id_and_variant, std::vector<sound_effect>> sound_effects;
std::vector<id_and_variant> sfx_preload;
std::map<std::string, music_playlist> playlists;
std::string current_playlist;
ambient_parameters current_ambient;
std::map<std::string, steady::time_point> played_sound_time_map;
// Per reserved channel: volume as SDL_mixer gain * 128, and when the last requested fade ends.
std::array<int, channel_count> channel_volume{};
std::array<steady::time_point, channel_count> channel_fade_end{};
std::uint64_t last_seq = 0;

auto check_sound( const int volume = 1 ) -> bool
{
    return sound_init_success && sounds::sound_enabled && volume > 0;
}

auto volume_to_gain( const int volume ) -> float
{
    return static_cast<float>( volume ) / 128.0f;
}

void send( sound_cmd cmd )
{
    auto &st = cbn_bridge::get();
    const auto lock = std::lock_guard( st.mtx );
    st.sound_cmds.push_back( std::move( cmd ) );
}

/// ch -1 = every SFX voice (SDL_mixer's TAG_ALL_SFX). An instant stop ends the channel for CBN at once,
/// like MIX_StopTrack( t, 0 ); a fading one keeps it playing until Godot reports the fade done.
void stop_channel( const int ch, const int fade_ms )
{
    auto &st = cbn_bridge::get();
    const auto lock = std::lock_guard( st.mtx );
    st.sound_cmds.push_back( { .what = sound_cmd::op::stop, .channel = ch, .fade_ms = fade_ms } );
    const auto first = ch < 0 ? 0 : ch;
    const auto last = ch < 0 ? channel_count : ch + 1;
    for( auto i = first; i < last; i++ ) {
        channel_fade_end[i] = steady::now() + std::chrono::milliseconds( std::max( fade_ms, 0 ) );
        if( fade_ms <= 0 ) {
            st.sound_channels[i].playing = false;
        }
    }
}

auto find_random_effect( const id_and_variant &key ) -> const sound_effect *
{
    const auto iter = sound_effects.find( key );
    if( iter == sound_effects.end() ) {
        return nullptr;
    }
    return &random_entry_ref( iter->second );
}

auto find_random_effect( const std::string &id, const std::string &variant ) -> const sound_effect *
{
    if( const auto *eff = find_random_effect( id_and_variant( id, variant ) ) ) {
        return eff;
    }
    return find_random_effect( id_and_variant( id, "default" ) );
}

/// Don't restart a non-stacking sound before its last play ended. The length is known once Godot
/// loaded the file; until then (first play) nothing is held back.
auto valid_last_time_played( const std::string &path, const std::string &key ) -> bool
{
    auto duration = 0.0;
    {
        auto &st = cbn_bridge::get();
        const auto lock = std::lock_guard( st.mtx );
        if( const auto it = st.sound_lengths.find( path ); it != st.sound_lengths.end() ) {
            duration = it->second;
        }
    }
    const auto now = steady::now();
    if( const auto it = played_sound_time_map.find( key ); it != played_sound_time_map.end() &&
        std::chrono::duration<double>( now - it->second ).count() < duration ) {
        return false;
    }
    played_sound_time_map[key] = now;
    return true;
}

void play_one_shot( const sound_effect &eff, const int volume )
{
    const int vol = eff.volume * get_option<int>( "SOUND_EFFECT_VOLUME" ) * volume / ( 100 * 100 );
    send( { .what = sound_cmd::op::play, .path = eff.path, .gain = volume_to_gain( vol ) } );
}

auto u8( const std::filesystem::path &p ) -> std::string
{
    const auto s = p.generic_u8string(); // char8_t since C++20
    return std::string( s.begin(), s.end() );
}

/// Absolute path of a sound file named in JSON. Soundpack files are relative to the soundpack root, as in
/// sdlsound.cpp. A mod's sound_effect/playlist JSON names files relative to its own folder or to the mod
/// folder (the one with modinfo.json), so mods ship sounds without a soundpack and without rebuilding.
auto sound_file_path( const JsonObject &jo, const std::string &file ) -> std::string
{
    namespace fs = std::filesystem;
    auto in_pack = current_soundpack_path + "/" + file;
    auto ec = std::error_code();
    if( fs::exists( fs::u8path( in_pack ), ec ) ) {
        return in_pack;
    }
    try {
        const auto loc = jo.get_source_location();
        for( auto dir = fs::u8path( *loc.path ).parent_path(); !dir.empty(); dir = dir.parent_path() ) {
            if( const auto p = dir / fs::u8path( file ); fs::exists( p, ec ) ) {
                return u8( p );
            }
            if( fs::exists( dir / "modinfo.json", ec ) || dir == dir.parent_path() ) {
                break; // reached the mod root (or the drive root) without finding it
            }
        }
    } catch( const std::exception & ) {
        // JSON without a file (e.g. from Lua): only the soundpack applies
    }
    dbg( DL::Warn ) << "sound file not found: " << file << " (looked in the soundpack and next to the JSON)";
    return in_pack;
}


} // namespace

// ── Initialization / Shutdown ────────────────────────────────────────────────

auto init_sound() -> bool
{
    if( !sound_init_success ) {
        DebugLog( DL::Info, DC::Main ) << "Sound: Godot audio";
        sound_init_success = true;
    }
    return true;
}

void shutdown_sound()
{
    sound_effects.clear();
    playlists.clear();
    if( !sound_init_success ) {
        return;
    }
    sound_init_success = false;
    stop_music();
    stop_channel( -1, 0 );
}

// ── Music ────────────────────────────────────────────────────────────────────

void play_music( const std::string &playlist )
{
    if( test_mode || !check_sound() ) {
        return; // unlike sdlsound.cpp, current_playlist stays unset so update_volumes() can start it later
    }
    const auto iter = playlists.find( playlist );
    if( iter == playlists.end() || iter->second.entries.empty() || playlist == current_playlist ) {
        return;
    }
    const auto &list = iter->second;
    auto order = std::vector<std::size_t>( list.entries.size() );
    for( auto i = std::size_t{ 0 }; i < order.size(); i++ ) {
        order[i] = i;
    }
    if( list.shuffle ) {
        // NOLINTNEXTLINE(cata-determinism)
        static auto eng = cata_default_random_engine(
                              std::chrono::system_clock::now().time_since_epoch().count() );
        std::shuffle( order.begin(), order.end(), eng );
    }
    auto cmd = sound_cmd{ .what = sound_cmd::op::music, .gain = get_option<int>( "MUSIC_VOLUME" ) / 100.0f };
    for( const auto i : order ) {
        cmd.playlist.emplace_back( list.entries[i].first, volume_to_gain( list.entries[i].second ) );
    }
    current_playlist = playlist;
    send( std::move( cmd ) );
}

void stop_music()
{
    if( test_mode ) {
        return;
    }
    send( { .what = sound_cmd::op::music_stop } );
    current_playlist.clear();
}

void update_volumes()
{
    if( test_mode ) {
        return;
    }
    if( !sounds::sound_enabled ) {
        stop_music();
        return;
    }
    send( { .what = sound_cmd::op::music_gain, .gain = get_option<int>( "MUSIC_VOLUME" ) / 100.0f } );
    play_music( "title" );

    if( !current_ambient.id.empty() ) {
        for( auto i = 0; i < channel_count; ++i ) {
            if( sfx::is_channel_playing( static_cast<sfx::channel>( i ) ) ) {
                stop_channel( i, 0 );
            }
        }
        sfx::play_ambient_variant_sound( current_ambient.id, current_ambient.variant,
                                         current_ambient.volume, current_ambient.channel,
                                         current_ambient.fade_in_duration,
                                         current_ambient.pitch, current_ambient.loops );
    }
}

// ── sfx:: JSON loading ───────────────────────────────────────────────────────

void sfx::load_sound_effects( const JsonObject &jsobj )
{
    if( !sound_init_success ) {
        return;
    }
    const id_and_variant key( jsobj.get_string( "id" ), jsobj.get_string( "variant", "default" ) );
    const int volume = jsobj.get_int( "volume", 100 );
    auto &effects = sound_effects[key];
    for( const std::string file : jsobj.get_array( "files" ) ) {
        effects.push_back( { .volume = volume, .path = sound_file_path( jsobj, file ) } );
    }
}

void sfx::load_sound_effect_preload( const JsonObject &jsobj )
{
    if( !sound_init_success ) {
        return;
    }
    for( JsonObject aobj : jsobj.get_array( "preload" ) ) {
        sfx_preload.emplace_back( aobj.get_string( "id" ), aobj.get_string( "variant", "default" ) );
    }
}

void sfx::load_playlist( const JsonObject &jsobj )
{
    if( !sound_init_success ) {
        return;
    }
    for( JsonObject playlist : jsobj.get_array( "playlists" ) ) {
        const std::string playlist_id = playlist.get_string( "id" );
        music_playlist playlist_to_load;
        playlist_to_load.shuffle = playlist.get_bool( "shuffle", false );
        for( JsonObject entry : playlist.get_array( "files" ) ) {
            playlist_to_load.entries.emplace_back( sound_file_path( jsobj, entry.get_string( "file" ) ),
                                                   entry.get_int( "volume" ) );
        }
        playlists[playlist_id] = std::move( playlist_to_load );
    }
}

auto sfx::has_variant_sound( const std::string &id, const std::string &variant ) -> bool
{
    return find_random_effect( id, variant ) != nullptr;
}

// ── Playback ─────────────────────────────────────────────────────────────────

void sfx::play_variant_sound( const std::string &id, const std::string &variant, const int volume,
                              const bool stacks )
{
    if( test_mode ) {
        return;
    }
    add_msg( m_debug, "sound id: %s, variant: %s, volume: %d ", id, variant, volume );
    if( !check_sound( volume ) ) {
        return;
    }
    const auto *eff = find_random_effect( id, variant );
    if( eff == nullptr || ( !stacks && !valid_last_time_played( eff->path, id + "_" + variant ) ) ) {
        return;
    }
    play_one_shot( *eff, volume );
}

// shortcut: angle (stereo position) and pitch are ignored, sounds play centered at natural pitch.
// sdlsound.cpp ignores pitch too; add panning via AudioStreamPlayer2D or a panner bus if wanted.
void sfx::play_variant_sound( const std::string &id, const std::string &variant, const int volume,
                              const units::angle, double, double, const bool stacks )
{
    sfx::play_variant_sound( id, variant, volume, stacks );
}

void sfx::play_ambient_variant_sound( const std::string &id, const std::string &variant,
                                      const int volume, const channel channel,
                                      const int fade_in_duration, const double pitch, const int loops )
{
    if( test_mode || !check_sound( volume ) ) {
        return;
    }
    const int ch = static_cast<int>( channel );
    if( ch < 0 || ch >= channel_count || is_channel_playing( channel ) ) {
        return;
    }
    const auto *eff = find_random_effect( id, variant );
    if( eff == nullptr || !valid_last_time_played( eff->path, id + "_" + variant ) ) {
        return;
    }
    const int vol = eff->volume * get_option<int>( "AMBIENT_SOUND_VOLUME" ) * volume / ( 100 * 100 );
    {
        auto &st = cbn_bridge::get();
        const auto lock = std::lock_guard( st.mtx );
        const auto seq = ++last_seq;
        st.sound_channels[ch] = { .seq = seq, .playing = true };
        st.sound_cmds.push_back( { .what = sound_cmd::op::play, .channel = ch, .seq = seq, .path = eff->path,
                                   .gain = volume_to_gain( vol ), .loops = loops, .fade_ms = fade_in_duration } );
    }
    channel_volume[ch] = vol;
    channel_fade_end[ch] = steady::now() + std::chrono::milliseconds( std::max( fade_in_duration, 0 ) );
    current_ambient = { .id = id, .variant = variant, .volume = volume, .channel = channel,
                        .fade_in_duration = fade_in_duration, .pitch = pitch, .loops = loops };
}

// ── sfx:: channel management ─────────────────────────────────────────────────

void sfx::fade_audio_group( const group group, const int duration )
{
    if( test_mode ) {
        return;
    }
    using ch = channel;
    // The channel groups of sdlsound.cpp's init_sound().
    auto members = std::vector<ch> {};
    switch( group ) {
        case group::time_of_day:
            members = { ch::daytime_outdoors_env, ch::nighttime_outdoors_env };
            break;
        case group::weather:
            members = { ch::underground_env, ch::indoors_env, ch::indoors_rain_env, ch::outdoors_snow_env,
                        ch::outdoors_flurry_env, ch::outdoors_thunderstorm_env, ch::outdoors_rain_env,
                        ch::outdoors_drizzle_env, ch::outdoor_blizzard
                      };
            break;
        case group::context_themes:
            members = { ch::danger_extreme_theme, ch::danger_high_theme, ch::danger_medium_theme, ch::danger_low_theme };
            break;
        case group::fatigue:
            members = { ch::stamina_75, ch::stamina_50, ch::stamina_35 };
            break;
    }
    for( const auto c : members ) {
        stop_channel( static_cast<int>( c ), duration );
    }
}

void sfx::fade_audio_channel( const channel channel, const int duration )
{
    if( test_mode ) {
        return;
    }
    stop_channel( channel == channel::any ? -1 : static_cast<int>( channel ), duration );
}

auto sfx::is_channel_playing( const channel channel ) -> bool
{
    if( test_mode || channel == channel::any ) {
        return false;
    }
    auto &st = cbn_bridge::get();
    const auto lock = std::lock_guard( st.mtx );
    return st.sound_channels[static_cast<int>( channel )].playing;
}

void sfx::stop_sound_effect_fade( const channel channel, const int duration )
{
    sfx::fade_audio_channel( channel, duration );
}

void sfx::stop_sound_effect_timed( const channel channel, const int time )
{
    if( test_mode || channel == channel::any ) {
        return;
    }
    stop_channel( static_cast<int>( channel ), time ); // as in sdlsound.cpp: the time becomes a fade-out
}

auto sfx::set_channel_volume( const channel channel, const int volume ) -> int
{
    if( test_mode ) {
        return 0;
    }
    if( channel == channel::any || !is_channel_playing( channel ) ) {
        return -1;
    }
    const int ch = static_cast<int>( channel );
    if( steady::now() < channel_fade_end[ch] ) {
        return -1; // fading, like MIX_GetTrackFadeFrames() != 0
    }
    const int old_vol = channel_volume[ch];
    channel_volume[ch] = volume;
    send( { .what = sound_cmd::op::gain, .channel = ch, .gain = volume_to_gain( volume ) } );
    return old_vol;
}

void sfx::set_channel_3d_position( const channel, const units::angle, int )
{
    // shortcut: no stereo position, see play_variant_sound above.
}

auto sfx::get_channel_volume( const channel channel ) -> int
{
    if( !sound_init_success || channel == channel::any ) {
        return 0;
    }
    return channel_volume[static_cast<int>( channel )];
}

// ── Soundset loading ─────────────────────────────────────────────────────────

void load_soundset()
{
    const std::string default_path = PATH_INFO::defaultsounddir();
    const std::string default_soundpack = "basic";
    std::string current_soundpack = get_option<std::string>( "SOUNDPACKS" );
    std::string soundpack_path;

    if( current_soundpack.empty() ) {
        dbg( DL::Error ) << "Soundpack not set in options or empty.";
        soundpack_path = default_path;
        current_soundpack = default_soundpack;
    } else {
        dbg( DL::Info ) << "Current soundpack is: " << current_soundpack;
        soundpack_path = SOUNDPACKS[current_soundpack];
    }

    if( soundpack_path.empty() ) {
        dbg( DL::Error ) << "Soundpack with name " << current_soundpack << " can't be found or empty string";
        soundpack_path = default_path;
        current_soundpack = default_soundpack;
    } else {
        dbg( DL::Info ) << '"' << current_soundpack << '"' << " soundpack: found path: " << soundpack_path;
    }

    current_soundpack_path = soundpack_path;
    try {
        init::load_soundpack_files( soundpack_path );
    } catch( const std::exception &err ) {
        dbg( DL::Error ) << "failed to load sounds: " << err.what();
    }

    const auto preload = []( const std::vector<sound_effect> &effects ) {
        for( const auto &e : effects ) {
            send( { .what = sound_cmd::op::preload, .path = e.path } );
        }
    };
    for( const auto &key : sfx_preload ) {
        if( key.second == "all" ) {
            for( const auto &[k, effects] : sound_effects ) {
                if( k.first == key.first ) {
                    preload( effects );
                }
            }
        } else if( const auto it = sound_effects.find( key ); it != sound_effects.end() ) {
            preload( it->second );
        }
    }
    sfx_preload.clear();
}

/// Registers the sound files in the active world's mods without any JSON:
///   <mod>/sound/<id>.ogg                    -> id, variant "default"
///   <mod>/sound/<id>/<variant>.ogg          -> id, variant
///   <mod>/sound/<id>/<variant>/<any>.ogg    -> id, variant; several files = one picked at random
/// .ogg, .wav and .mp3 (what Godot decodes). An id/variant that already has sound_effect JSON (soundpack
/// or mod) keeps only that. Game thread; godot_sdl.cpp calls it each time a world has been loaded.
void cbn_sound_load_mod_folders()
{
    namespace fs = std::filesystem;
    for( auto &[key, effects] : sound_effects ) { // drop the previous world's
        std::erase_if( effects, []( const sound_effect & e ) {
            return e.from_folder;
        } );
    }
    std::erase_if( sound_effects, []( const auto & kv ) {
        return kv.second.empty();
    } );
    if( !sound_init_success || world_generator == nullptr || world_generator->active_world == nullptr ) {
        return;
    }
    auto found = std::map<id_and_variant, std::vector<sound_effect>> {};
    for( const mod_id &mod : world_generator->active_world->info->active_mod_order ) {
        if( !mod.is_valid() ) {
            continue;
        }
        const auto root = fs::u8path( mod->path_full ).parent_path() / "sound"; // next to modinfo.json
        auto ec = std::error_code();
        if( !fs::is_directory( root, ec ) ) {
            continue;
        }
        for( auto it = fs::recursive_directory_iterator( root, ec ); !ec && it != fs::recursive_directory_iterator();
             it.increment( ec ) ) {
            auto ext = u8( it->path().extension() );
            std::transform( ext.begin(), ext.end(), ext.begin(), []( unsigned char c ) {
                return static_cast<char>( std::tolower( c ) );
            } );
            if( ( ext != ".ogg" && ext != ".wav" && ext != ".mp3" ) || !it->is_regular_file( ec ) ) {
                continue;
            }
            auto parts = std::vector<fs::path>( );
            for( const auto &part : it->path().lexically_relative( root ) ) {
                parts.push_back( part );
            }
            auto key = id_and_variant();
            if( parts.size() == 1 ) {
                key = { u8( parts[0].stem() ), "default" };
            } else if( parts.size() == 2 ) {
                key = { u8( parts[0] ), u8( parts[1].stem() ) };
            } else if( parts.size() == 3 ) {
                key = { u8( parts[0] ), u8( parts[1] ) };
            } else {
                continue;
            }
            found[key].push_back( { .volume = 100, .path = u8( it->path() ), .from_folder = true } );
        }
    }
    auto added = 0;
    for( auto &[key, effects] : found ) {
        if( sound_effects.contains( key ) ) {
            continue; // JSON wins
        }
        added += static_cast<int>( effects.size() );
        sound_effects[key] = std::move( effects );
    }
    if( added > 0 ) {
        DebugLog( DL::Info, DC::Main ) << "Sound: " << added << " file(s) from mod sound/ folders";
    }
}
