#pragma once
// Shared state between the CBN game thread and the Godot main thread.
// Must not include CBN or godot-cpp headers: both sides include it.

#include <array>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cbn_bridge
{

enum class special_key : int {
    none, up, down, left, right, home, end, page_up, page_down,
    enter, backspace, tab, back_tab, escape, del,
    f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11, f12,
    // mouse: x/y are pixels in the game frame
    mouse_move, mouse_left, mouse_right, wheel_up, wheel_down,
    numpad,     // keypad digit without text (NumLock off): ch = 0..9 -> CBN NUMPAD_n
    joy_button, // gamepad button (not the d-pad, that is state::joy_hat): ch = button index
    text_edit,  // IME composition string in text, empty when it ends
};

struct key_event {
    special_key special = special_key::none;
    std::uint32_t ch = 0; // unicode codepoint or ctrl code when special == none
    int x = 0;
    int y = 0;
    bool shift = false; // for special keys: CBN's diagonal-move modes read Shift/Ctrl + arrow
    bool ctrl = false;
    bool echo = false; // OS key repeat, dropped when the key is released before CBN took it
    std::string text;
    std::string target; // mouse events: the Godot UI element under the mouse ("row:3"; ui/view.gd), or ""
};

/// One SDL draw call, already in target pixels (viewport, render scale and clip applied).
struct draw_cmd {
    enum class kind : std::uint8_t { texture, fill };
    enum class blend : std::uint8_t { none, mix, add, mul };
    kind k = kind::fill;
    blend mode = blend::mix;
    bool linear = false;   // texture filtering
    bool clip = false;
    bool flip_h = false;
    bool flip_v = false;
    int tex = 0;           // texture mirror id (kind::texture)
    float src[4] = {};     // x, y, w, h in texture pixels
    float dst[4] = {};     // x, y, w, h in target pixels
    float angle = 0;       // degrees, clockwise, around dst origin + center
    float center[2] = {};
    std::uint8_t rgba[4] = { 255, 255, 255, 255 }; // fill color, or texture color/alpha mod
    int clip_rect[4] = {}; // x, y, w, h in target pixels
};

/// Pixels of an SDL texture Godot needs a copy of. RGBA8.
struct texture_upload {
    int id = 0;
    int w = 0;
    int h = 0;
    std::vector<std::uint8_t> rgba;
};

/// Everything between two SDL_RenderPresent calls. The screen target is persistent (sdltiles only
/// redraws dirty windows), so Godot must draw every batch in order on top of the previous ones.
struct frame_batch {
    int screen_id = 0; // mirror id of the texture sdltiles shows (display_buffer), 0 = none yet
    int screen_w = 0;
    int screen_h = 0;
    std::vector<texture_upload> uploads; // apply before cmds
    std::vector<draw_cmd> cmds;          // draws into the screen texture
    std::vector<int> freed;              // apply after cmds
};

/// One request from CBN's sound code (cbn_sound.cpp, game thread), played by CbnAudio (Godot thread).
struct sound_cmd {
    enum class op : std::uint8_t { play, stop, gain, music, music_stop, music_gain, preload };
    op what = op::play;
    int channel = -1;      // play/stop/gain: reserved sfx::channel; -1 = play: a free one-shot voice, stop: all SFX
    std::uint64_t seq = 0; // play on a reserved channel: the sound_channel::seq it sets
    std::string path;      // play/preload: absolute file path
    float gain = 1;        // play/gain: linear; music/music_gain: MUSIC_VOLUME / 100
    int loops = 0;         // play: extra repeats, -1 = forever
    int fade_ms = 0;       // play: fade in; stop: fade out
    std::vector<std::pair<std::string, float>> playlist; // music: path and gain in play order, repeats
};

/// Reserved channel as CBN sees it: the game thread sets playing when it requests a play, Godot clears it
/// when that play (same seq) ends, so is_channel_playing() is right before Godot gets the request.
struct sound_channel {
    std::uint64_t seq = 0;
    bool playing = false;
};

struct state {
    std::mutex mtx;
    std::condition_variable input_cv;
    std::vector<frame_batch> batches; // presented, not yet taken by Godot
    std::deque<key_event> keys;
    int want_w = 0; // resize in pixels requested by Godot, 0 = none
    int want_h = 0;
    int req_w = 0; // the last size Godot asked for, to tell CBN's own resizes from the echo of those
    int req_h = 0;
    bool started = false;
    std::deque<std::function<void()>> calls; // run on the game thread while it waits for input
    std::deque<std::string> log_lines; // CBN debug log, drained into the Godot console
    bool finished = false;             // game thread has returned; exit_status is valid
    int exit_status = 0;
    // Screen readback (CBN screenshot): the game thread sets want_shot and waits on input_cv;
    // Godot puts the screen viewport pixels in shot (empty = failed) and sets shot_ready.
    bool want_shot = false;
    bool shot_ready = false;
    texture_upload shot;
    // Gamepad, written by Godot: d-pad/left stick as SDL hat bits (up 1, right 2, down 4, left 8),
    // and whether a joypad existed when the game started (CBN opens "the" joystick once, at init).
    int joy_hat = 0;
    bool joypad_connected = false;
    bool cursor_hidden = false; // CBN's HIDE_CURSOR option, applied by Godot
    // CBN's FULLSCREEN ("no", "maximized", "fullscreen", "windowedbl") and VSYNC options, copied on every
    // present and applied to Godot's window (stock CBN applies them to its own window at start only).
    std::string screen_mode;
    bool vsync = true;
    // CBN resized its own window (its TERMINAL_X/Y options, temp fullscreen exit): the Godot window follows.
    int cbn_win_w = 0;
    int cbn_win_h = 0;
    std::vector<sound_cmd> sound_cmds;
    std::array<sound_channel, 32> sound_channels;           // by sfx::channel, size checked in cbn_sound.cpp
    std::unordered_map<std::string, double> sound_lengths; // path -> seconds, set by Godot when loaded
    // Godot UI (godot_sdl.cpp publish_views): the views Godot shows, a JSON array bottom first, and whether the
    // HUD shows; updated on every present and view change. view_seq is bumped when views_json changes.
    std::uint64_t view_seq = 0;
    std::string views_json = "[]";
    bool hud_on_top = false;
    std::uint64_t top_seq = 0; // bumped when CBN's top window changes (a new screen or popup)
};

auto get() -> state &; // *NOPAD*

struct start_options {
    std::string base_path; // CBN install dir (contains data/), absolute
    std::string user_dir;  // save/, config/, memorial/ go here, absolute
    std::vector<std::string> args; // CBN command-line arguments (Godot's user args, after "--")
};

/// Starts the game on its own thread. Second call is a no-op, even after the game finished:
/// CBN keeps global state, a second run in the same process is not supported.
void start( const start_options &opts );

void push_key( const key_event &ev );
void request_resize( int width, int height );

/// Queues fn to run on the game thread next time it waits for input (game state is consistent there).
void post_call( std::function<void()> fn );

struct body_part_info {
    std::string id;
    int hp_cur = 0;
    int hp_max = 0;
};

struct player_info {
    std::string name;
    int x = 0; // absolute map square
    int y = 0;
    int z = 0;
    std::vector<body_part_info> parts;
};

/// Game thread only. False when no game is running (main menu).
auto query_player_info( player_info &out ) -> bool; // *NOPAD*

/// Game thread only. True while a game is loaded (between the main menu and quitting back to it).
auto game_running() -> bool;

/// The Godot HUD's data (CBN option GODOT_UI). Filled by query_hud().
struct hud_state {
    std::string json; // enabled, in_game, lang; in a game also the HUD values (cbn_ui_data.cpp)
    int minimap_size = 0;              // tiles per side, 0 = none
    std::vector<std::uint8_t> minimap; // RGB8, north up, the avatar in the middle
};

/// Game thread only. Also turns CBN's own sidebar panels off while GODOT_UI is on (the map gets their
/// width), back on when it is off. "messages" is only in json when the log changed since the last call.
void query_hud( hud_state &out, std::size_t max_messages );

/// Game thread only. Sets the Godot view of a CBN window (owner: its ui_adaptor): json is a JSON object with
/// "kind" (loading, construction, crafting, inventory, uilist, popup). Godot shows it while only windows it
/// draws are above owner. One view per owner; the patched ui_adaptor destructor clears it.
void set_view( std::string json, const void *owner );
/// Game thread only. Removes owner's view.
void clear_view( const void *owner );

} // namespace cbn_bridge
