#pragma once

#include <array>
#include <string>
#include <unordered_map>
#include <vector>

#include <godot_cpp/classes/control.hpp>
#include <godot_cpp/classes/image_texture.hpp>
#include <godot_cpp/classes/input_event.hpp>
#include <godot_cpp/classes/shader_material.hpp>

#include "cbn_audio.h"
#include "cbn_bridge.h"

namespace godot
{

/// Replays CBN's draw calls on the GPU and feeds keyboard/mouse input to the game thread.
class CbnTerminal : public Control
{
        GDCLASS( CbnTerminal, Control )

    public:
        void _ready() override;
        void _process( double delta ) override;
        void _draw() override;
        void _input( const Ref<InputEvent> &event ) override;

        void set_base_path( const String &p ) { base_path = p; }
        String get_base_path() const { return base_path; }
        void set_user_dir( const String &p ) { user_dir = p; }
        String get_user_dir() const { return user_dir; }
        /// hit( pos: Vector2 ) -> String: the Godot UI element under the mouse, sent with mouse events.
        void set_mouse_hit( const Callable &hit ) { mouse_hit = hit; }
        /// CBN's frame (texture of display_buffer, its size), for Godot UI that shows parts of it.
        RID get_screen_texture() const;

    protected:
        static void _bind_methods();
        void _notification( int what );

    private:
        String base_path = "res://cbn"; // data/ and gfx/ copied from the CBN checkout
        String user_dir = "user://";
        bool exited = false;
        Callable mouse_hit;
        std::string ime_text; // last IME composition sent to CBN
        std::string screen_mode; // CBN FULLSCREEN option last applied to the window
        int vsync = -1;          // CBN VSYNC option last applied, -1 = not yet
        CbnAudio audio{ this };

        void drain_log();
        void apply( cbn_bridge::frame_batch &batch );
        void replay( const std::vector<cbn_bridge::draw_cmd> &cmds );
        void free_screen();
        void answer_screenshot();
        void apply_display_options( const std::string &mode, int want_vsync );

        std::unordered_map<int, Ref<ImageTexture>> textures; // CBN texture mirror id -> copy
        std::vector<Ref<ImageTexture>> retired;              // freed by CBN, kept until drawn
        std::vector<RID> items;                              // canvas items of the last replay
        std::array<Ref<ShaderMaterial>, 4> blend_materials;  // by draw_cmd::blend; mix = none
        // display_buffer: never cleared, CBN only redraws what changed.
        int screen_id = 0;
        Vector2i screen_size;
        RID screen_vp;
        RID screen_canvas;
};

} // namespace godot
