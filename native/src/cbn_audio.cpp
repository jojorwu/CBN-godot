#include "cbn_audio.h"

#include <algorithm>
#include <mutex>

#include <godot_cpp/classes/audio_stream_mp3.hpp>
#include <godot_cpp/classes/audio_stream_ogg_vorbis.hpp>
#include <godot_cpp/classes/audio_stream_wav.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

namespace godot
{

namespace
{

constexpr auto max_one_shots = std::size_t{ 64 }; // sdlsound.cpp's TEMP_TRACK_POOL_SIZE

auto load_stream( const String &path ) -> Ref<AudioStream>
{
    const auto ext = path.get_extension().to_lower();
    if( ext == "ogg" ) {
        return AudioStreamOggVorbis::load_from_file( path );
    }
    if( ext == "wav" ) {
        return AudioStreamWAV::load_from_file( path );
    }
    if( ext == "mp3" ) {
        return AudioStreamMP3::load_from_file( path );
    }
    return {}; // shortcut: Godot loads only these; SDL_mixer also took flac/opus, convert such soundpacks
}

/// Copy of s that repeats without the one-frame gap a restart from process() would leave.
auto make_looped( const Ref<AudioStream> &s ) -> Ref<AudioStream>
{
    const Ref<AudioStream> copy = s->duplicate();
    if( auto *ogg = Object::cast_to<AudioStreamOggVorbis>( copy.ptr() ) ) {
        ogg->set_loop( true );
    } else if( auto *mp3 = Object::cast_to<AudioStreamMP3>( copy.ptr() ) ) {
        mp3->set_loop( true );
    } else if( auto *wav = Object::cast_to<AudioStreamWAV>( copy.ptr() ) ) {
        wav->set_loop_mode( AudioStreamWAV::LOOP_FORWARD );
        wav->set_loop_begin( 0 );
        wav->set_loop_end( int32_t( wav->get_length() * wav->get_mix_rate() ) );
    }
    return copy;
}

} // namespace

void CbnAudio::process( double delta )
{
    auto &st = cbn_bridge::get();
    auto cmds = std::vector<cbn_bridge::sound_cmd> {};
    {
        const auto lock = std::lock_guard( st.mtx );
        cmds.swap( st.sound_cmds );
    }
    for( const auto &c : cmds ) {
        apply( c );
    }
    const auto dt = float( delta );
    for( auto &v : channels ) {
        update( v, dt );
    }
    for( auto &v : one_shots ) {
        update( v, dt );
    }
    if( music.active ) {
        update( music, dt );
        if( !music.active ) {
            next_song();
        }
    }
    // A reserved channel whose latest play has ended (or failed to load) is free again for CBN.
    const auto lock = std::lock_guard( st.mtx );
    for( auto i = std::size_t{ 0 }; i < channels.size(); i++ ) {
        auto &ch = st.sound_channels[i];
        if( !channels[i].active && ch.playing && ch.seq == channels[i].seq ) {
            ch.playing = false;
        }
    }
}

void CbnAudio::apply( const cbn_bridge::sound_cmd &cmd )
{
    using op = cbn_bridge::sound_cmd::op;
    switch( cmd.what ) {
        case op::play:
            if( cmd.channel >= 0 ) {
                channels.resize( std::max( channels.size(), std::size_t( cmd.channel ) + 1 ) );
                play( channels[cmd.channel], cmd );
            } else if( auto *v = free_one_shot() ) {
                play( *v, cmd );
            }
            break;
        case op::stop:
            if( cmd.channel >= 0 ) {
                if( std::size_t( cmd.channel ) < channels.size() ) {
                    stop( channels[cmd.channel], cmd.fade_ms );
                }
                break;
            }
            for( auto &v : channels ) {
                stop( v, cmd.fade_ms );
            }
            for( auto &v : one_shots ) {
                stop( v, cmd.fade_ms );
            }
            break;
        case op::gain:
            if( std::size_t( cmd.channel ) < channels.size() ) {
                auto &v = channels[cmd.channel];
                v.gain = cmd.gain;
                if( v.active ) {
                    v.player->set_volume_linear( v.gain * v.fade );
                }
            }
            break;
        case op::music:
            stop( music, 0 );
            playlist = cmd.playlist;
            music_gain = cmd.gain;
            song = playlist.size() - 1; // next_song() starts at the first entry
            next_song();
            break;
        case op::music_stop:
            playlist.clear();
            stop( music, 0 );
            break;
        case op::music_gain:
            music_gain = cmd.gain;
            if( music.active && song < playlist.size() ) {
                music.gain = playlist[song].second * music_gain;
                music.player->set_volume_linear( music.gain * music.fade );
            }
            break;
        case op::preload:
            stream( cmd.path, false );
            break;
    }
}

void CbnAudio::play( voice &v, const cbn_bridge::sound_cmd &cmd )
{
    if( v.player == nullptr ) {
        v.player = memnew( AudioStreamPlayer );
        owner->add_child( v.player );
    }
    v.seq = cmd.seq;
    const auto s = stream( cmd.path, cmd.loops < 0 );
    if( s.is_null() ) {
        v.player->stop();
        v.active = false;
        return;
    }
    v.gain = cmd.gain;
    v.loops = cmd.loops;
    v.fade = cmd.fade_ms > 0 ? 0.0f : 1.0f;
    v.fade_rate = cmd.fade_ms > 0 ? 1000.0f / float( cmd.fade_ms ) : 0.0f;
    v.player->set_stream( s );
    v.player->set_volume_linear( v.gain * v.fade );
    v.player->play();
    v.active = true;
}

void CbnAudio::stop( voice &v, int fade_ms )
{
    if( !v.active ) {
        return;
    }
    if( fade_ms > 0 ) {
        v.fade_rate = -1000.0f / float( fade_ms );
        return;
    }
    v.player->stop();
    v.active = false;
}

void CbnAudio::update( voice &v, float dt )
{
    if( !v.active ) {
        return;
    }
    if( v.fade_rate != 0 ) {
        v.fade = std::clamp( v.fade + v.fade_rate * dt, 0.0f, 1.0f );
        if( v.fade_rate < 0 && v.fade <= 0 ) {
            v.player->stop();
            v.active = false;
            return;
        }
        if( v.fade_rate > 0 && v.fade >= 1 ) {
            v.fade_rate = 0;
        }
        v.player->set_volume_linear( v.gain * v.fade );
    }
    if( v.player->is_playing() ) {
        return;
    }
    if( v.loops > 0 ) {
        v.loops--;
        v.player->play();
        return;
    }
    v.active = false;
}

void CbnAudio::next_song()
{
    // Like sdlsound.cpp's musicFinished(): the playlist repeats; skip entries that fail to load.
    for( auto tries = std::size_t{ 0 }; tries < playlist.size(); tries++ ) {
        song = ( song + 1 ) % playlist.size();
        auto cmd = cbn_bridge::sound_cmd{};
        cmd.path = playlist[song].first;
        cmd.gain = playlist[song].second * music_gain;
        play( music, cmd );
        if( music.active ) {
            return;
        }
    }
    playlist.clear();
}

auto CbnAudio::stream( const std::string &path, bool loop ) -> Ref<AudioStream>
{
    auto it = streams.find( path );
    if( it == streams.end() ) {
        const auto p = String::utf8( path.c_str() );
        auto s = load_stream( p );
        if( s.is_null() ) {
            UtilityFunctions::push_error( "CBN sound: failed to load ", p );
        } else {
            auto &st = cbn_bridge::get();
            const auto lock = std::lock_guard( st.mtx );
            st.sound_lengths[path] = s->get_length();
        }
        it = streams.emplace( path, s ).first;
    }
    if( !loop || it->second.is_null() ) {
        return it->second;
    }
    auto &l = looped[path];
    if( l.is_null() ) {
        l = make_looped( it->second );
    }
    return l;
}

auto CbnAudio::free_one_shot() -> voice *
{
    for( auto &v : one_shots ) {
        if( !v.active ) {
            return &v;
        }
    }
    if( one_shots.size() < max_one_shots ) {
        return &one_shots.emplace_back();
    }
    return nullptr; // all busy, like sdlsound.cpp's get_free_temp_track()
}

} // namespace godot
