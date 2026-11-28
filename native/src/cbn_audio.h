#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include <godot_cpp/classes/audio_stream.hpp>
#include <godot_cpp/classes/audio_stream_player.hpp>
#include <godot_cpp/classes/node.hpp>

#include "cbn_bridge.h"

namespace godot
{

/// Plays CBN's sound requests (cbn_bridge::sound_cmd, from cbn_sound.cpp) on AudioStreamPlayer
/// children of the owner node. Main thread only; call process() every frame.
class CbnAudio
{
    public:
        explicit CbnAudio( Node *owner ) : owner( owner ) {}
        void process( double delta );

    private:
        struct voice {
            AudioStreamPlayer *player = nullptr;
            bool active = false;
            float gain = 1;      // linear, from CBN
            float fade = 1;      // 0..1, multiplies gain
            float fade_rate = 0; // fade change per second; < 0 stops the voice at 0
            int loops = 0;       // extra repeats left, -1 = forever (looped stream)
            std::uint64_t seq = 0;
        };

        void apply( const cbn_bridge::sound_cmd &cmd );
        void play( voice &v, const cbn_bridge::sound_cmd &cmd );
        void stop( voice &v, int fade_ms );
        void update( voice &v, float dt );
        void next_song();
        auto stream( const std::string &path, bool looped ) -> Ref<AudioStream>;
        auto free_one_shot() -> voice *;

        Node *owner;
        std::unordered_map<std::string, Ref<AudioStream>> streams; // path -> stream, null = failed to load
        std::unordered_map<std::string, Ref<AudioStream>> looped;  // path -> copy that loops seamlessly
        std::vector<voice> channels;                               // by sfx::channel
        std::vector<voice> one_shots;
        voice music;
        std::vector<std::pair<std::string, float>> playlist;
        std::size_t song = 0;
        float music_gain = 1;
};

} // namespace godot
