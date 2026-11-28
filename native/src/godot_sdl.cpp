// Godot frontend for CBN, TILES build. src/sdltiles.cpp runs unmodified on a hidden offscreen SDL
// window; sdl_godot_shim.h (force-included there) routes its events, idle waits and frames here.
// Compiled together with the CBN sources (CBN headers only, no godot-cpp).

#include "cbn_bridge.h"
#include "cbn_godot_ui.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <iostream>
#include <memory>
#include <streambuf>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include <SDL3/SDL.h>

#include "avatar.h"
#include "bodypart.h"
#include "catacharset.h"
#include "catalua.h"
#include "cursesdef.h"
#include "debug.h"
#include "filesystem.h"
#include "game.h"
#include "game_ui.h"
#include "init.h"
#include "input.h"
#include "language.h"
#include "main_menu.h"
#include "mapsharing.h"
#include "options.h"
#include "output.h"
#include "path_info.h"
#include "platform_win.h"
#include "preload_config.h"
#include "rng.h"
#include "runtime_handlers.h"
#include "sdltiles.h"
#include "string_formatter.h"
#include "thread_pool.h"
#include "crash.h"
#include "ui_manager.h"
#include "sdl_godot_shim.h"

#undef SDL_PollEvent // this file implements the shim, it needs the real functions
#undef SDL_Delay
#undef SDL_RenderPresent
#undef SDL_GetMouseState
#undef SDL_CreateRenderer
#undef SDL_RenderTexture
#undef SDL_RenderTextureRotated
#undef SDL_RenderFillRect
#undef SDL_RenderRect
#undef SDL_RenderPoint
#undef SDL_RenderClear
#undef SDL_RenderReadPixels
#undef SDL_UpdateTexture
#undef SDL_UnlockTexture
#undef SDL_DestroyTexture
#undef SDL_CreateTextureFromSurface
#undef SDL_GetJoysticks
#undef SDL_OpenJoystick
#undef SDL_CloseJoystick
#undef SDL_GetJoystickHat
#undef SDL_HideCursor
#undef SDL_ShowCursor
#undef SDL_CursorVisible

void cbn_profile_start( const std::string &user_dir ); // cbn_profile.cpp
void cbn_profile_idle( bool idle );
void cbn_profile_in_game( bool playing );
void cbn_sound_load_mod_folders(); // cbn_sound.cpp
auto cbn_top_ui() -> const ui_adaptor *; // cbn_patched/ui_manager.cpp
auto cbn_ui_stack() -> std::vector<const ui_adaptor *>;
auto cbn_ui_rect( const ui_adaptor &a ) -> rectangle<point>;

namespace
{

bool in_game = false;           // game thread only
const ui_adaptor *main_ui = nullptr; // game thread only: the game screen's adaptor while in a game
struct view_entry {
    const void *owner = nullptr; // the CBN window (ui_adaptor) the view stands for
    std::string json;
};
std::vector<view_entry> views; // game thread only: cbn_bridge::set_view, in no particular order

/// Game thread. Godot shows the views of CBN's windows, down to the game screen (the HUD, while GODOT_UI is
/// on). A CBN window Godot doesn't draw keeps its curses look: above a view Godot shows that part of CBN's
/// frame over the view ("curses"); below the lowest view it is just the frame under Godot's views.
void publish_views()
{
    const auto hud_enabled = in_game && main_ui != nullptr && get_options().has_option( "GODOT_UI" ) &&
                             get_option<bool>( "GODOT_UI" );
    const auto screen = get_sdl_display_buffer_size();
    auto shown = std::vector<std::string> {};   // top first
    auto pending = std::vector<std::string> {}; // CBN windows below the last view found so far
    auto hud = false;
    for( const auto *a : cbn_ui_stack() ) {
        const auto it = std::ranges::find( views, static_cast<const void *>( a ), &view_entry::owner );
        if( it != views.end() ) {
            // CBN windows above a view: Godot shows CBN's frame there ("curses"), over the view.
            std::ranges::move( pending, std::back_inserter( shown ) );
            pending.clear();
            shown.push_back( it->json );
            continue;
        }
        if( a == main_ui ) {
            hud = hud_enabled && pending.empty();
            break;
        }
        // shortcut: ui_adaptor sizes ignore SCALING_FACTOR > 1 in the same way CBN's own invalidation does.
        const auto r = cbn_ui_rect( *a );
        pending.push_back( string_format( R"({"kind":"curses","rect":[%d,%d,%d,%d],"screen":[%d,%d]})", r.p_min.x,
                                          r.p_min.y, r.p_max.x - r.p_min.x, r.p_max.y - r.p_min.y, screen.x, screen.y ) );
    }
    // Windows below the lowest view need nothing: the curses frame under Godot's views shows them.
    auto out = std::string( "[" );
    for( auto it = shown.rbegin(); it != shown.rend(); ++it ) { // bottom first: Godot draws in this order
        out += ( out.size() > 1 ? "," : "" ) + *it;
    }
    out += "]";
    const auto *top = cbn_top_ui();
    static const ui_adaptor *last_top = nullptr;
    auto &st = cbn_bridge::get();
    const auto lock = std::lock_guard( st.mtx );
    if( st.views_json != out ) {
        st.views_json = std::move( out );
        st.view_seq++;
    }
    st.hud_on_top = hud;
    if( top != last_top ) {
        last_top = top;
        st.top_seq++;
    }
}
std::string mouse_target;       // game thread only: cbn_bridge::key_event::target of the last mouse input
bool input_delivered = false;   // game thread only: one input per CheckMessages() pass
float mouse_x = 0;              // game thread only
float mouse_y = 0;

/// std::cerr replacement: CBN's debug log goes to debug.log as before and, line by line, to Godot.
class tee_log_buf : public std::streambuf
{
    public:
        explicit tee_log_buf( const std::string &path ) : file( path, std::ios::out | std::ios::app ) {}

    protected:
        auto overflow( int_type c ) -> int_type override {
            if( c != traits_type::eof() ) {
                const auto ch = static_cast<char>( c );
                xsputn( &ch, 1 );
            }
            return c;
        }
        auto xsputn( const char *s, std::streamsize n ) -> std::streamsize override {
            const auto lock = std::lock_guard( mtx ); // CBN worker threads log too
            file.write( s, n );
            for( auto i = std::streamsize{ 0 }; i < n; i++ ) {
                if( s[i] != '\n' ) {
                    line += s[i];
                    continue;
                }
                auto &st = cbn_bridge::get();
                const auto bridge_lock = std::lock_guard( st.mtx );
                st.log_lines.push_back( std::move( line ) );
                line.clear();
            }
            return n;
        }
        auto sync() -> int override {
            const auto lock = std::lock_guard( mtx );
            file.flush();
            return 0;
        }

    private:
        std::mutex mtx;
        std::ofstream file;
        std::string line;
};

/// exit_handler() without the exit(): Godot owns the process.
void shutdown()
{
    DynamicDataLoader::get_instance().unload_data();
    deinitDebug();
    g.reset();
    catacurses::endwin();
}

/// Game thread, no lock held. Runs calls queued by post_call().
void run_pending_calls()
{
    auto &st = cbn_bridge::get();
    auto calls = std::deque<std::function<void()>> {};
    {
        const auto lock = std::lock_guard( st.mtx );
        calls.swap( st.calls );
    }
    for( auto &fn : calls ) {
        try {
            fn();
        } catch( const std::exception &err ) {
            DebugLog( DL::Error, DC::Main ) << "cbn_bridge call failed: " << err.what();
        }
    }
}

auto to_sdl_key( cbn_bridge::special_key k ) -> SDL_Keycode
{
    using sk = cbn_bridge::special_key;
    switch( k ) {
        case sk::up: return SDLK_UP;
        case sk::down: return SDLK_DOWN;
        case sk::left: return SDLK_LEFT;
        case sk::right: return SDLK_RIGHT;
        case sk::home: return SDLK_HOME;
        case sk::end: return SDLK_END;
        case sk::page_up: return SDLK_PAGEUP;
        case sk::page_down: return SDLK_PAGEDOWN;
        case sk::enter: return SDLK_RETURN;
        case sk::backspace: return SDLK_BACKSPACE;
        case sk::tab:
        case sk::back_tab: return SDLK_TAB;
        case sk::escape: return SDLK_ESCAPE;
        case sk::del: return SDLK_DELETE;
        default: return SDLK_F1 + ( static_cast<int>( k ) - static_cast<int>( sk::f1 ) );
    }
}

/// Builds the SDL event sdltiles would get from a real window.
void to_sdl_event( const cbn_bridge::key_event &k, SDL_Event &ev )
{
    using sk = cbn_bridge::special_key;
    static char text[8]; // SDL_TextInputEvent points here; consumed before the next poll
    static std::string edit; // same for SDL_TextEditingEvent
    ev = SDL_Event{};
    switch( k.special ) {
        case sk::numpad:
            ev.type = SDL_EVENT_KEY_DOWN;
            ev.key.key = k.ch == 0 ? SDLK_KP_0 : SDLK_KP_1 + ( k.ch - 1 ); // SDLK_KP_1..9 then KP_0
            ev.key.down = true;
            return;
        case sk::joy_button:
            ev.type = SDL_EVENT_JOYSTICK_BUTTON_DOWN;
            ev.jbutton.button = static_cast<Uint8>( k.ch );
            ev.jbutton.down = true;
            return;
        case sk::text_edit:
            edit = k.text;
            ev.type = SDL_EVENT_TEXT_EDITING;
            ev.edit.text = edit.c_str();
            ev.edit.start = 0;
            ev.edit.length = 0;
            return;
        case sk::none:
            if( k.ch < 32 ) { // ctrl code from Godot: Ctrl+letter
                ev.type = SDL_EVENT_KEY_DOWN;
                ev.key.key = SDLK_A + ( k.ch - 1 );
                ev.key.mod = SDL_KMOD_LCTRL;
                ev.key.down = true;
            } else {
                const auto s = utf32_to_utf8( k.ch );
                std::strncpy( text, s.c_str(), sizeof( text ) - 1 );
                ev.type = SDL_EVENT_TEXT_INPUT;
                ev.text.text = text;
            }
            return;
        case sk::mouse_move:
            ev.type = SDL_EVENT_MOUSE_MOTION;
            ev.motion.x = mouse_x;
            ev.motion.y = mouse_y;
            return;
        case sk::mouse_left:
        case sk::mouse_right:
            ev.type = SDL_EVENT_MOUSE_BUTTON_UP;
            ev.button.button = k.special == sk::mouse_left ? SDL_BUTTON_LEFT : SDL_BUTTON_RIGHT;
            ev.button.x = mouse_x;
            ev.button.y = mouse_y;
            return;
        case sk::wheel_up:
        case sk::wheel_down:
            ev.type = SDL_EVENT_MOUSE_WHEEL;
            ev.wheel.y = k.special == sk::wheel_up ? 1.0f : -1.0f;
            return;
        default:
            ev.type = SDL_EVENT_KEY_DOWN;
            ev.key.key = to_sdl_key( k.special );
            ev.key.mod = ( k.shift || k.special == sk::back_tab ? SDL_KMOD_LSHIFT : SDL_KMOD_NONE ) |
                         ( k.ctrl ? SDL_KMOD_LCTRL : SDL_KMOD_NONE );
            ev.key.down = true;
            return;
    }
}

/// Mirror of main() in src/main.cpp (TILES branch) minus argument parsing and signal handling.
/// Returns the process exit status the stock exe would have used.
auto game_main( const cbn_bridge::start_options &opts ) -> int
{
    // Same as the stock exe's --basepath/--userdir; cwd too, in case some code still uses relative paths.
    std::filesystem::current_path( opts.base_path );
    PATH_INFO::init_base_path( opts.base_path );
    PATH_INFO::init_user_dir( opts.user_dir );
    PATH_INFO::set_standard_filenames();
    // CBN's crash report: <user_dir>/config/crash.log with a backtrace, plus a minidump (Windows);
    // log_files.gd moves them to logs/errors/ on the next start. Process-wide: replaces Godot's filter.
    init_crash_handlers();
    cbn_profile_start( PATH_INFO::user_dir() );
    MAP_SHARING::setDefaults();
    preload_config::load();

    for( const auto &dir : { PATH_INFO::user_dir(), PATH_INFO::config_dir(), PATH_INFO::savedir() } ) {
        assure_dir_exist( dir );
    }
    // Leaked on purpose: std::cerr keeps pointing at it until the process ends.
    std::cerr.rdbuf( new tee_log_buf( PATH_INFO::debug() ) );
    setupDebug( DebugOutput::std_err );
    if( !init_language_system() ) {
        deinitDebug();
        return -999;
    }

    // Hidden window: sdltiles renders into it, the shim hands the frames to Godot.
    SDL_SetHint( SDL_HINT_VIDEO_DRIVER, "offscreen" );
    // Quick NULL checks only: full checks look every texture/renderer argument up in a hash table, and the
    // draw shims ask SDL ~10 questions per sprite (a third of cata_tiles::draw at the farthest zoom).
    SDL_SetHint( SDL_HINT_INVALID_PARAM_CHECKS, "1" );
    FULL_SCREEN_WIDTH = 80;
    FULL_SCREEN_HEIGHT = 24;
    catacurses::init_interface(); // also loads options
    set_language();
    // Godot UI switch, Interface page. Added after the first load (it would have dropped the unknown name),
    // so read options.json again for its saved value. CBN's catalogs don't have the text: pick it here.
    const auto ru = get_language().id.starts_with( "ru" );
    get_options().add( "GODOT_UI", "interface",
                       ru ? "Новый интерфейс (Godot)" : "New interface (Godot)",
                       ru ? "Если включено, HUD, экран загрузки и меню строительства и крафта рисует Godot. "
                       "Если выключено, используется классический интерфейс CBN." :
                       "If true, the HUD, loading screen and construction and crafting menus are drawn by Godot. "
                       "If false, CBN's classic interface is used.", true );
    get_options().load();

    rng_set_engine_seed( static_cast<unsigned int>( time( nullptr ) ) );
    // The pool is sized once, in game's constructor. "Auto" (0) means cores - 1 in CBN, which leaves no core
    // for Godot's main and render threads besides this one; use cores - 2 and keep the saved option at 0.
    auto &pool_opt = get_options().get_option( "THREAD_POOL_WORKERS" );
    const auto cores = static_cast<int>( std::thread::hardware_concurrency() );
    const auto auto_pool = pool_opt.value_as<int>() == 0 && cores > 2; // <= 2 cores: CBN's own auto is fine
    if( auto_pool ) {
        pool_opt.setValue( cores - 2 );
    }
    g = std::make_unique<game>();
    if( auto_pool ) {
        pool_opt.setValue( 0 );
    }
    DebugLog( DL::Info, DC::Main ) << "Thread pool workers: " << get_thread_pool().num_workers();
    try {
        g->load_static_data();
    } catch( const std::exception &err ) {
        debugmsg( "%s", err.what() );
        shutdown();
        return -999;
    }
    cata::startup_lua_test();
    game_ui::init_ui();
    catacurses::curs_set( 0 );
    prompt_select_lang_on_startup();
    replay_buffered_debugmsg_prompts();

    while( true ) {
        main_menu menu;
        if( !menu.opening_screen() ) {
            break;
        }
        cbn_sound_load_mod_folders(); // the world's mods are loaded now
        auto ui = g->create_or_get_main_ui_adaptor();
        options_manager::cache_balance_options();
        in_game = true;
        cbn_profile_in_game( true );
        main_ui = ui.get();
        while( !g->do_turn() );
        main_ui = nullptr;
        in_game = false;
        cbn_profile_in_game( false );
    }
    shutdown();
    return 0;
}

DWORD WINAPI game_thread( LPVOID param )
{
    const auto opts = std::unique_ptr<cbn_bridge::start_options>( static_cast<cbn_bridge::start_options *>( param ) );
    auto status = 1;
    try {
        status = game_main( *opts );
    } catch( const std::exception &err ) {
        DebugLog( DL::Error, DC::Main ) << "Unhandled exception in game thread: " << err.what();
    }
    auto &st = cbn_bridge::get();
    const auto lock = std::lock_guard( st.mtx );
    st.exit_status = status;
    st.finished = true;
    return 0;
}

} // namespace

// ---------------------------------------------------------------------------
// sdl_godot_shim.h
// ---------------------------------------------------------------------------

auto cbn_sdl_poll_event( SDL_Event *ev ) -> bool
{
    auto &st = cbn_bridge::get();
    auto key = std::optional<cbn_bridge::key_event> {};
    auto resize = point_zero;
    {
        const auto lock = std::lock_guard( st.mtx );
        if( st.want_w > 0 ) {
            resize = point( st.want_w, st.want_h );
            st.want_w = 0;
            st.want_h = 0;
        } else if( !input_delivered && !st.keys.empty() ) {
            key = st.keys.front();
            st.keys.pop_front();
        }
    }
    if( resize != point_zero ) {
        SDL_SetWindowSize( get_sdl_window().get(), resize.x, resize.y );
        *ev = SDL_Event{};
        ev->type = SDL_EVENT_WINDOW_RESIZED;
        ev->window.data1 = resize.x;
        ev->window.data2 = resize.y;
        return true;
    }
    if( key ) {
        using sk = cbn_bridge::special_key;
        if( key->special >= sk::mouse_move && key->special <= sk::wheel_down ) {
            mouse_x = static_cast<float>( key->x );
            mouse_y = static_cast<float>( key->y );
            mouse_target = key->target;
        }
        // CheckMessages() keeps only the last input of a pass, so hand out one per pass.
        input_delivered = true;
        to_sdl_event( *key, *ev );
        return true;
    }
    // The hidden SDL window only queues its own bookkeeping events (input is Godot's), so pump it at most
    // every 50 ms: CBN polls once per loaded JSON object, which cost ~1 s of world loading.
    static auto next_sdl_pump = std::chrono::steady_clock::time_point{};
    if( std::chrono::steady_clock::now() >= next_sdl_pump ) {
        while( SDL_PollEvent( ev ) ) {
            // CheckMessages() would exit() on it; quitting is Godot's call (window close).
            if( ev->type == SDL_EVENT_QUIT ) {
                continue;
            }
            if( ev->type == SDL_EVENT_WINDOW_RESIZED &&
                ( ev->window.data1 != st.req_w || ev->window.data2 != st.req_h ) ) {
                // CBN resized its own window (TERMINAL_X/Y from its options menu): the Godot window
                // follows, so the game keeps rendering 1:1 instead of being stretched. Sizes we asked
                // for ourselves are the echo of a Godot resize and must not fight a window drag.
                const auto lock = std::lock_guard( st.mtx );
                st.cbn_win_w = ev->window.data1;
                st.cbn_win_h = ev->window.data2;
            }
            return true;
        }
        next_sdl_pump = std::chrono::steady_clock::now() + std::chrono::milliseconds( 50 );
    }
    input_delivered = false; // end of this pass
    return false;
}

void cbn_sdl_delay( Uint32 ms )
{
    run_pending_calls();
    auto &st = cbn_bridge::get();
    auto lock = std::unique_lock( st.mtx );
    cbn_profile_idle( true );
    st.input_cv.wait_for( lock, std::chrono::milliseconds( ms ), [&st] {
        return !st.keys.empty() || st.want_w > 0 || !st.calls.empty();
    } );
    cbn_profile_idle( false );
}

auto cbn_sdl_get_mouse_state( float *x, float *y ) -> SDL_MouseButtonFlags
{
    if( x != nullptr ) {
        *x = mouse_x;
    }
    if( y != nullptr ) {
        *y = mouse_y;
    }
    return 0;
}

namespace
{
char fake_joystick; // its address is the one SDL_Joystick CBN ever opens
constexpr SDL_JoystickID fake_joystick_id = 1;
} // namespace

auto cbn_sdl_get_joysticks( int *count ) -> SDL_JoystickID *
{
    auto &st = cbn_bridge::get();
    const auto lock = std::lock_guard( st.mtx );
    // shortcut: a joypad plugged in after start is not seen (stock CBN behaves the same).
    const int n = st.joypad_connected ? 1 : 0;
    if( count != nullptr ) {
        *count = n;
    }
    auto *ids = static_cast<SDL_JoystickID *>( SDL_calloc( 2, sizeof( SDL_JoystickID ) ) ); // CBN SDL_free()s it
    if( ids != nullptr && n == 1 ) {
        ids[0] = fake_joystick_id;
    }
    return ids;
}

auto cbn_sdl_open_joystick( SDL_JoystickID id ) -> SDL_Joystick *
{
    return id == fake_joystick_id ? reinterpret_cast<SDL_Joystick *>( &fake_joystick ) : nullptr;
}

void cbn_sdl_close_joystick( SDL_Joystick * )
{
}

auto cbn_sdl_get_joystick_hat( SDL_Joystick *j, int hat ) -> Uint8
{
    if( j == nullptr || hat != 0 ) {
        return SDL_HAT_CENTERED;
    }
    auto &st = cbn_bridge::get();
    const auto lock = std::lock_guard( st.mtx );
    return static_cast<Uint8>( st.joy_hat ); // same bit values as SDL_HAT_*
}

auto cbn_sdl_hide_cursor() -> bool
{
    auto &st = cbn_bridge::get();
    const auto lock = std::lock_guard( st.mtx );
    st.cursor_hidden = true;
    return true;
}

auto cbn_sdl_show_cursor() -> bool
{
    auto &st = cbn_bridge::get();
    const auto lock = std::lock_guard( st.mtx );
    st.cursor_hidden = false;
    return true;
}

auto cbn_sdl_cursor_visible() -> bool
{
    auto &st = cbn_bridge::get();
    const auto lock = std::lock_guard( st.mtx );
    return !st.cursor_hidden;
}

// ---------------------------------------------------------------------------
// Draw recording. Game thread only: SDL rendering is single-threaded.
// ---------------------------------------------------------------------------

namespace
{

using cbn_bridge::draw_cmd;

struct tex_mirror {
    int id = 0;
    bool dirty = true; // Godot's copy is stale (or missing)
    cbn_bridge::texture_upload initial; // pixels from the creating surface; empty once used or outdated

    void mark_dirty() {
        dirty = true;
        initial.rgba.clear(); // content changed after creation: read it back instead
    }
};

struct target_list {
    std::vector<draw_cmd> cmds;
    std::unordered_set<SDL_Texture *> used; // source textures of cmds
    SDL_Texture *last_used = nullptr;       // skips the set insert for runs of sprites from one atlas
};

std::unordered_map<SDL_Texture *, tex_mirror> mirrors;
std::unordered_map<SDL_Texture *, target_list> recorded; // per render target texture
std::vector<int> freed_ids;
SDL_Texture *screen_tex = nullptr; // last texture drawn to the window: sdltiles' display_buffer
int next_mirror_id = 1;            // never reused, so Godot can't mix up a freed id

auto mirror_of( SDL_Texture *t ) -> tex_mirror & // *NOPAD*
{
    auto [it, inserted] = mirrors.try_emplace( t );
    if( inserted ) {
        it->second.id = next_mirror_id++;
    }
    return it->second;
}

/// The current render target's list and mirror: cata_tiles draws thousands of sprites into one target in
/// a row. Map nodes are stable, so the pointers stay valid until an erase; forget_last_target() then.
struct {
    SDL_Texture *target = nullptr;
    target_list *list = nullptr;
    tex_mirror *mirror = nullptr;
} last_target;

/// Last source texture and its mirror id: sprites come in runs from one atlas.
struct {
    SDL_Texture *tex = nullptr;
    int id = 0;
} last_source;

std::size_t last_screen_cmds = 0; // display_buffer commands of the last present, to reserve for the next

void forget_last_target()
{
    last_target = {};
    last_source = {};
}

auto target_of( SDL_Texture *target ) -> decltype( last_target ) & // *NOPAD*
{
    if( last_target.target != target ) {
        auto [it, inserted] = recorded.try_emplace( target );
        if( inserted && target == screen_tex ) {
            it->second.cmds.reserve( last_screen_cmds ); // ~48k at the farthest zoom: no regrowth per frame
        }
        last_target = { target, &it->second, &mirror_of( target ) };
    }
    return last_target;
}

auto to_blend( SDL_BlendMode m ) -> draw_cmd::blend
{
    switch( m ) {
        case SDL_BLENDMODE_NONE: return draw_cmd::blend::none;
        case SDL_BLENDMODE_ADD:
        case SDL_BLENDMODE_ADD_PREMULTIPLIED: return draw_cmd::blend::add;
        case SDL_BLENDMODE_MOD:
        case SDL_BLENDMODE_MUL: return draw_cmd::blend::mul;
        default: return draw_cmd::blend::mix;
    }
}

/// Maps render coordinates of the current target to its pixels, like SDL3 does: (viewport + p) * scale.
struct render_view {
    SDL_Rect vp{};
    float sx = 1;
    float sy = 1;

    explicit render_view( SDL_Renderer *r ) {
        SDL_GetRenderViewport( r, &vp );
        SDL_GetRenderScale( r, &sx, &sy );
    }
    void to_pixels( const SDL_FRect &in, float out[4] ) const {
        out[0] = ( static_cast<float>( vp.x ) + in.x ) * sx;
        out[1] = ( static_cast<float>( vp.y ) + in.y ) * sy;
        out[2] = in.w * sx;
        out[3] = in.h * sy;
    }
    auto whole() const -> SDL_FRect {
        return { 0, 0, static_cast<float>( vp.w ), static_cast<float>( vp.h ) };
    }
};

/// Command with the target-wide state filled in, or nullptr when drawing to the window (not recorded).
/// The draw shims pass the render target in: SDL_GetRenderTarget looks a texture property up by name
/// (string hash + table) on every call, which was the biggest remaining cost of the shims.
auto begin_cmd( SDL_Renderer *r, SDL_Texture *target, const render_view &view ) -> draw_cmd * // *NOPAD*
{
    if( target == nullptr ) {
        return nullptr;
    }
    auto &cur = target_of( target );
    cur.mirror->mark_dirty();
    auto &c = cur.list->cmds.emplace_back();
    if( SDL_RenderClipEnabled( r ) ) {
        auto clip = SDL_Rect{};
        SDL_GetRenderClipRect( r, &clip );
        c.clip = true;
        c.clip_rect[0] = static_cast<int>( ( view.vp.x + clip.x ) * view.sx );
        c.clip_rect[1] = static_cast<int>( ( view.vp.y + clip.y ) * view.sy );
        c.clip_rect[2] = static_cast<int>( clip.w * view.sx );
        c.clip_rect[3] = static_cast<int>( clip.h * view.sy );
    }
    return &c;
}

void record_fill( SDL_Renderer *r, SDL_Texture *target, const SDL_FRect &rect )
{
    if( target == nullptr ) {
        return;
    }
    const auto view = render_view( r );
    auto *c = begin_cmd( r, target, view );
    if( c == nullptr ) {
        return;
    }
    auto mode = SDL_BlendMode{};
    SDL_GetRenderDrawBlendMode( r, &mode );
    c->mode = to_blend( mode );
    SDL_GetRenderDrawColor( r, &c->rgba[0], &c->rgba[1], &c->rgba[2], &c->rgba[3] );
    view.to_pixels( rect, c->dst );
}

void record_texture( SDL_Renderer *r, SDL_Texture *target, SDL_Texture *t, const SDL_FRect *src,
                     const SDL_FRect *dst, double angle, const SDL_FPoint *center, SDL_FlipMode flip )
{
    if( t == nullptr ) {
        return;
    }
    if( target == nullptr ) {
        screen_tex = t; // sdltiles only ever copies display_buffer to the window
        return;
    }
    const auto view = render_view( r );
    auto *c = begin_cmd( r, target, view );
    auto &list = *last_target.list; // begin_cmd made target current
    if( list.last_used != t ) {
        list.used.insert( t );
        list.last_used = t;
    }
    c->k = draw_cmd::kind::texture;
    if( last_source.tex != t ) {
        last_source = { t, mirror_of( t ).id };
    }
    c->tex = last_source.id;
    auto mode = SDL_BlendMode{};
    SDL_GetTextureBlendMode( t, &mode );
    c->mode = to_blend( mode );
    auto scale = SDL_ScaleMode{};
    SDL_GetTextureScaleMode( t, &scale );
    c->linear = scale != SDL_SCALEMODE_NEAREST;
    SDL_GetTextureColorMod( t, &c->rgba[0], &c->rgba[1], &c->rgba[2] );
    SDL_GetTextureAlphaMod( t, &c->rgba[3] );
    auto tw = 0.0f;
    auto th = 0.0f;
    SDL_GetTextureSize( t, &tw, &th );
    const auto s = src != nullptr ? *src : SDL_FRect{ 0, 0, tw, th };
    c->src[0] = s.x;
    c->src[1] = s.y;
    c->src[2] = s.w;
    c->src[3] = s.h;
    view.to_pixels( dst != nullptr ? *dst : view.whole(), c->dst );
    c->angle = static_cast<float>( angle );
    c->center[0] = center != nullptr ? center->x * view.sx : c->dst[2] / 2;
    c->center[1] = center != nullptr ? center->y * view.sy : c->dst[3] / 2;
    c->flip_h = ( flip & SDL_FLIP_HORIZONTAL ) != 0;
    c->flip_v = ( flip & SDL_FLIP_VERTICAL ) != 0;
}

/// Tightly packed copy of an RGBA32 surface.
void copy_rgba( const SDL_Surface &rgba, cbn_bridge::texture_upload &out )
{
    out.w = rgba.w;
    out.h = rgba.h;
    const auto row = static_cast<size_t>( rgba.w ) * 4;
    out.rgba.resize( row * rgba.h );
    for( auto y = 0; y < rgba.h; y++ ) {
        std::memcpy( out.rgba.data() + row * y, static_cast<const std::uint8_t *>( rgba.pixels ) + static_cast<size_t>
                     ( rgba.pitch ) * y, row );
    }
}

/// RGBA8 copy of any texture: draw it unmodified into a scratch target and read that back.
auto read_texture( SDL_Renderer *r, SDL_Texture *t, cbn_bridge::texture_upload &out ) -> bool
{
    auto w = 0.0f;
    auto h = 0.0f;
    SDL_GetTextureSize( t, &w, &h );
    const auto scratch = std::unique_ptr<SDL_Texture, decltype( &SDL_DestroyTexture )>( SDL_CreateTexture( r,
                         SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, static_cast<int>( w ), static_cast<int>( h ) ),
                         SDL_DestroyTexture );
    if( !scratch ) {
        return false;
    }
    SDL_Texture *const prev_target = SDL_GetRenderTarget( r );
    auto blend = SDL_BlendMode{};
    Uint8 cr = 0, cg = 0, cb = 0, ca = 0;
    SDL_GetTextureBlendMode( t, &blend );
    SDL_GetTextureColorMod( t, &cr, &cg, &cb );
    SDL_GetTextureAlphaMod( t, &ca );
    SDL_SetTextureBlendMode( t, SDL_BLENDMODE_NONE );
    SDL_SetTextureColorMod( t, 255, 255, 255 );
    SDL_SetTextureAlphaMod( t, 255 );
    SDL_SetRenderTarget( r, scratch.get() );
    SDL_RenderTexture( r, t, nullptr, nullptr );
    const auto shot = std::unique_ptr<SDL_Surface, decltype( &SDL_DestroySurface )>( SDL_RenderReadPixels( r,
                      nullptr ), SDL_DestroySurface );
    SDL_SetRenderTarget( r, prev_target );
    SDL_SetTextureBlendMode( t, blend );
    SDL_SetTextureColorMod( t, cr, cg, cb );
    SDL_SetTextureAlphaMod( t, ca );
    if( !shot ) {
        return false;
    }
    const auto rgba = std::unique_ptr<SDL_Surface, decltype( &SDL_DestroySurface )>( SDL_ConvertSurface( shot.get(),
                      SDL_PIXELFORMAT_RGBA32 ), SDL_DestroySurface );
    if( !rgba ) {
        return false;
    }
    copy_rgba( *rgba, out );
    return true;
}

/// Draw order for Godot's replay (CbnTerminal), computed here because the game thread mostly waits: Godot batches consecutive sprites of one texture, but cata_tiles alternates
/// atlases per tile (terrain, furniture, items, creatures), which made one draw call per sprite (~100 ms a
/// frame at the farthest zoom). Each command gets a layer one above the highest earlier command it may
/// overlap (on a 4 px grid, conservatively); commands of one layer don't overlap, so their order doesn't
/// change a pixel and they are sorted by canvas item state and texture. Returns indices into cmds.
auto batch_order( const std::vector<draw_cmd> &cmds, const int w, const int h ) -> std::vector<uint32_t>
{
    constexpr auto cell = 4;
    const auto gw = w / cell + 1;
    const auto gh = h / cell + 1;
    static auto grid = std::vector<int>(); // top layer per cell; game thread only
    grid.assign( size_t( gw ) * size_t( gh ), -1 );
    auto layer = std::vector<int>( cmds.size() );
    for( auto i = size_t{ 0 }; i < cmds.size(); i++ ) {
        const auto &c = cmds[i];
        auto x0 = c.dst[0];
        auto y0 = c.dst[1];
        auto x1 = c.dst[0] + c.dst[2];
        auto y1 = c.dst[1] + c.dst[3];
        if( c.angle != 0 ) { // rotated around dst.position + center: the circle through the farthest corner
            const auto px = c.dst[0] + c.center[0];
            const auto py = c.dst[1] + c.center[1];
            const auto rx = std::max( std::abs( c.center[0] ), std::abs( c.dst[2] - c.center[0] ) );
            const auto ry = std::max( std::abs( c.center[1] ), std::abs( c.dst[3] - c.center[1] ) );
            const auto r = std::sqrt( rx * rx + ry * ry );
            x0 = px - r;
            y0 = py - r;
            x1 = px + r;
            y1 = py + r;
        }
        const auto cx0 = std::clamp( int( std::floor( x0 / cell ) ), 0, gw - 1 );
        const auto cy0 = std::clamp( int( std::floor( y0 / cell ) ), 0, gh - 1 );
        const auto cx1 = std::clamp( int( std::ceil( x1 / cell ) ) - 1, 0, gw - 1 );
        const auto cy1 = std::clamp( int( std::ceil( y1 / cell ) ) - 1, 0, gh - 1 );
        auto top = -1;
        for( auto y = cy0; y <= cy1; y++ ) {
            for( auto x = cx0; x <= cx1; x++ ) {
                top = std::max( top, grid[size_t( y ) * gw + x] );
            }
        }
        layer[i] = top + 1;
        for( auto y = cy0; y <= cy1; y++ ) {
            for( auto x = cx0; x <= cx1; x++ ) {
                grid[size_t( y ) * gw + x] = top + 1;
            }
        }
    }
    // Sort key, packed once: layer, canvas item state (blend, filter, clip), texture; index keeps it stable.
    auto clips = std::vector<const int *>(); // distinct clip rects of this frame, usually a handful
    const auto clip_id = [&]( const draw_cmd & c ) -> uint64_t {
        if( !c.clip ) {
            return 0;
        }
        for( auto i = size_t{ 0 }; i < clips.size(); i++ ) {
            if( std::equal( c.clip_rect, c.clip_rect + 4, clips[i] ) ) {
                return i + 1;
            }
        }
        clips.push_back( c.clip_rect );
        return clips.size();
    };
    struct sort_key {
        uint64_t hi; // layer 24 bits | blend 8 | linear 8 | clip id 24
        uint64_t lo; // texture 32 | index 32
        auto operator<( const sort_key &o ) const -> bool {
            return hi != o.hi ? hi < o.hi : lo < o.lo;
        }
    };
    auto keys = std::vector<sort_key>( cmds.size() );
    for( auto i = size_t{ 0 }; i < cmds.size(); i++ ) {
        const auto &c = cmds[i];
        const auto tex = c.k == draw_cmd::kind::fill ? 0u : uint32_t( c.tex );
        keys[i] = { uint64_t( layer[i] ) << 40 | uint64_t( c.mode ) << 32 | uint64_t( c.linear ) << 24 | clip_id( c ),
                    uint64_t( tex ) << 32 | i };
    }
    std::sort( keys.begin(), keys.end() );
    auto order = std::vector<uint32_t>( cmds.size() );
    for( auto i = size_t{ 0 }; i < keys.size(); i++ ) {
        order[i] = uint32_t( keys[i].lo );
    }
    return order;
}


/// Godot draws the window and display_buffer from the recorded commands; SDL only renders into the
/// other targets, whose pixels CBN reads back on the CPU (sprite tinting, dynamic_atlas, minimap).
auto godot_only_target( SDL_Texture *target ) -> bool
{
    return target == nullptr || target == screen_tex;
}

auto godot_only_target( SDL_Renderer *r ) -> bool
{
    return godot_only_target( SDL_GetRenderTarget( r ) );
}

} // namespace

auto cbn_sdl_render_texture( SDL_Renderer *r, SDL_Texture *t, const SDL_FRect *src,
                             const SDL_FRect *dst ) -> bool
{
    SDL_Texture *const target = SDL_GetRenderTarget( r );
    record_texture( r, target, t, src, dst, 0, nullptr, SDL_FLIP_NONE );
    return godot_only_target( target ) || SDL_RenderTexture( r, t, src, dst );
}

auto cbn_sdl_render_texture_rotated( SDL_Renderer *r, SDL_Texture *t, const SDL_FRect *src,
                                     const SDL_FRect *dst, double angle, const SDL_FPoint *center, SDL_FlipMode flip ) -> bool
{
    SDL_Texture *const target = SDL_GetRenderTarget( r );
    record_texture( r, target, t, src, dst, angle, center, flip );
    return godot_only_target( target ) || SDL_RenderTextureRotated( r, t, src, dst, angle, center, flip );
}

auto cbn_sdl_render_fill_rect( SDL_Renderer *r, const SDL_FRect *rect ) -> bool
{
    SDL_Texture *const target = SDL_GetRenderTarget( r );
    record_fill( r, target, rect != nullptr ? *rect : render_view( r ).whole() );
    return godot_only_target( target ) || SDL_RenderFillRect( r, rect );
}

auto cbn_sdl_render_rect( SDL_Renderer *r, const SDL_FRect *rect ) -> bool
{
    SDL_Texture *const target = SDL_GetRenderTarget( r );
    const auto f = rect != nullptr ? *rect : render_view( r ).whole();
    // SDL outlines with 1-unit lines inside the rect.
    record_fill( r, target, { f.x, f.y, f.w, 1 } );
    record_fill( r, target, { f.x, f.y + f.h - 1, f.w, 1 } );
    record_fill( r, target, { f.x, f.y + 1, 1, f.h - 2 } );
    record_fill( r, target, { f.x + f.w - 1, f.y + 1, 1, f.h - 2 } );
    return godot_only_target( target ) || SDL_RenderRect( r, rect );
}

auto cbn_sdl_render_point( SDL_Renderer *r, float x, float y ) -> bool
{
    SDL_Texture *const target = SDL_GetRenderTarget( r );
    record_fill( r, target, { std::floor( x ), std::floor( y ), 1, 1 } );
    return godot_only_target( target ) || SDL_RenderPoint( r, x, y );
}

auto cbn_sdl_render_clear( SDL_Renderer *r ) -> bool
{
    // Clear ignores viewport, scale, clip and blend mode: overwrite the whole target.
    SDL_Texture *const target = SDL_GetRenderTarget( r );
    if( target != nullptr ) {
        auto &cur = target_of( target );
        cur.mirror->mark_dirty();
        auto &c = cur.list->cmds.emplace_back();
        c.mode = draw_cmd::blend::none;
        SDL_GetRenderDrawColor( r, &c.rgba[0], &c.rgba[1], &c.rgba[2], &c.rgba[3] );
        auto w = 0.0f;
        auto h = 0.0f;
        SDL_GetTextureSize( target, &w, &h );
        c.dst[2] = w;
        c.dst[3] = h;
    }
    return godot_only_target( target ) || SDL_RenderClear( r );
}

auto cbn_sdl_render_read_pixels( SDL_Renderer *r, const SDL_Rect *rect ) -> SDL_Surface *
{
    if( !godot_only_target( r ) ) {
        return SDL_RenderReadPixels( r, rect );
    }
    // shortcut: always the whole screen (save_screenshot's only use); rect is ignored.
    auto shot = cbn_bridge::texture_upload{};
    {
        auto &st = cbn_bridge::get();
        auto lock = std::unique_lock( st.mtx );
        st.want_shot = true;
        st.shot_ready = false;
        // Timeout: Godot may be shutting down and never answer.
        if( st.input_cv.wait_for( lock, std::chrono::seconds( 5 ), [&st] { return st.shot_ready; } ) ) {
            shot = std::move( st.shot );
        }
        st.shot = {};
        st.want_shot = false;
        st.shot_ready = false;
    }
    if( shot.rgba.empty() ) {
        return nullptr;
    }
    SDL_Surface *const s = SDL_CreateSurface( shot.w, shot.h, SDL_PIXELFORMAT_RGBA32 );
    if( s != nullptr ) {
        const auto row = static_cast<size_t>( shot.w ) * 4;
        for( auto y = 0; y < shot.h; y++ ) {
            std::memcpy( static_cast<std::uint8_t *>( s->pixels ) + static_cast<size_t>( s->pitch ) * y,
                         shot.rgba.data() + row * y, row );
        }
    }
    return s;
}

auto cbn_sdl_create_texture_from_surface( SDL_Renderer *r, SDL_Surface *s ) -> SDL_Texture *
{
    SDL_Texture *const t = SDL_CreateTextureFromSurface( r, s );
    if( t == nullptr ) {
        return t;
    }
    // Keep the pixels for Godot now: saves drawing the texture into a scratch target and reading it back.
    const auto rgba = std::unique_ptr<SDL_Surface, decltype( &SDL_DestroySurface )>( SDL_ConvertSurface( s,
                      SDL_PIXELFORMAT_RGBA32 ), SDL_DestroySurface );
    if( rgba ) {
        auto &up = mirror_of( t ).initial;
        copy_rgba( *rgba, up );
    }
    return t;
}

auto cbn_sdl_update_texture( SDL_Texture *t, const SDL_Rect *rect, const void *pixels, int pitch ) -> bool
{
    auto &m = mirror_of( t );
    m.mark_dirty();
    // Whole-texture updates (dynamic_atlas::end_batch, staging) carry all pixels: keep them, skip readback.
    // shortcut: partial updates still go through readback; patch m.initial if they get frequent.
    if( rect == nullptr ) {
        m.initial.w = t->w;
        m.initial.h = t->h;
        m.initial.rgba.resize( static_cast<size_t>( t->w ) * t->h * 4 );
        if( !SDL_ConvertPixels( t->w, t->h, t->format, pixels, pitch, SDL_PIXELFORMAT_RGBA32,
                                m.initial.rgba.data(), t->w * 4 ) ) {
            m.initial.rgba.clear();
        }
    }
    return SDL_UpdateTexture( t, rect, pixels, pitch );
}

void cbn_sdl_unlock_texture( SDL_Texture *t )
{
    mirror_of( t ).mark_dirty();
    SDL_UnlockTexture( t );
}

void cbn_sdl_destroy_texture( SDL_Texture *t )
{
    forget_last_target();
    if( const auto it = mirrors.find( t ); it != mirrors.end() ) {
        freed_ids.push_back( it->second.id );
        mirrors.erase( it );
    }
    recorded.erase( t );
    for( auto &[target, list] : recorded ) {
        // shortcut: a texture drawn and destroyed before the next present never reaches Godot (its draws
        // are skipped there). Upload it here if that ever shows up as holes on screen.
        list.used.erase( t );
        if( list.last_used == t ) {
            list.last_used = nullptr;
        }
    }
    if( screen_tex == t ) {
        screen_tex = nullptr;
    }
    SDL_DestroyTexture( t );
}

auto cbn_sdl_render_present( SDL_Renderer *r ) -> bool
{
    auto batch = cbn_bridge::frame_batch{};
    if( screen_tex != nullptr ) {
        batch.screen_id = mirror_of( screen_tex ).id;
        auto w = 0.0f;
        auto h = 0.0f;
        SDL_GetTextureSize( screen_tex, &w, &h );
        batch.screen_w = static_cast<int>( w );
        batch.screen_h = static_cast<int>( h );
        if( auto it = recorded.find( screen_tex ); it != recorded.end() ) {
            // shortcut: a texture changed after being drawn but before this present is uploaded in its newer
            // state. Fine for atlases that only grow; snapshot at draw time if something else does that.
            for( SDL_Texture *t : it->second.used ) {
                auto &m = mirror_of( t );
                if( !m.dirty ) {
                    continue;
                }
                auto &up = batch.uploads.emplace_back();
                if( !m.initial.rgba.empty() ) {
                    up = std::move( m.initial );
                    m.initial = {};
                    up.id = m.id;
                    m.dirty = false;
                    continue;
                }
                up.id = m.id;
                if( read_texture( r, t, up ) ) {
                    m.dirty = false;
                } else {
                    batch.uploads.pop_back();
                }
            }
            last_screen_cmds = it->second.cmds.size();
            const auto order = batch_order( it->second.cmds, batch.screen_w, batch.screen_h );
            batch.cmds.reserve( order.size() );
            for( const auto i : order ) {
                batch.cmds.push_back( it->second.cmds[i] );
            }
        }
    }
    // Draws into other targets (atlases, minimap) already changed their pixels; Godot gets them by upload.
    recorded.clear();
    forget_last_target();
    batch.freed.swap( freed_ids );
    auto screen_mode = get_option<std::string>( "FULLSCREEN" );
    const auto vsync = get_option<bool>( "VSYNC" );
    publish_views();
    {
        auto &st = cbn_bridge::get();
        const auto lock = std::lock_guard( st.mtx );
        st.batches.push_back( std::move( batch ) );
        st.screen_mode = std::move( screen_mode );
        st.vsync = vsync;
    }
    return true; // nothing was drawn to the hidden window
}

// ---------------------------------------------------------------------------
// cbn_bridge
// ---------------------------------------------------------------------------

auto cbn_bridge::get() -> state & // *NOPAD*
{
    static auto st = state{};
    return st;
}

void cbn_bridge::start( const start_options &opts )
{
    auto &st = get();
    {
        const auto lock = std::lock_guard( st.mtx );
        if( st.started ) {
            return;
        }
        st.started = true;
    }
    // CBN recurses deeply (mapgen, Lua); give it a big stack like a main thread would want.
    constexpr auto stack_size = SIZE_T{ 64 } * 1024 * 1024;
    const auto handle = CreateThread( nullptr, stack_size, game_thread, new start_options( opts ),
                                      STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr );
    if( handle != nullptr ) {
        CloseHandle( handle );
    }
}

void cbn_bridge::push_key( const key_event &ev )
{
    auto &st = get();
    {
        const auto lock = std::lock_guard( st.mtx );
        // Only the latest pointer position matters; don't let motion flood the one-input-per-pass queue.
        if( ev.special == special_key::mouse_move && !st.keys.empty() && st.keys.back().special == special_key::mouse_move ) {
            st.keys.back() = ev;
            return;
        }
        st.keys.push_back( ev );
    }
    st.input_cv.notify_one();
}

void cbn_bridge::request_resize( int width, int height )
{
    auto &st = get();
    {
        const auto lock = std::lock_guard( st.mtx );
        st.want_w = width;
        st.want_h = height;
        st.req_w = width;
        st.req_h = height;
    }
    st.input_cv.notify_one();
}

void cbn_bridge::post_call( std::function<void()> fn )
{
    auto &st = get();
    {
        const auto lock = std::lock_guard( st.mtx );
        st.calls.push_back( std::move( fn ) );
    }
    st.input_cv.notify_one();
}

void cbn_bridge::set_view( std::string json, const void *owner )
{
    const auto it = std::ranges::find( views, owner, &view_entry::owner );
    if( it == views.end() ) {
        views.push_back( { owner, std::move( json ) } );
    } else if( it->json != json ) {
        it->json = std::move( json );
    } else {
        return;
    }
    publish_views();
}

void cbn_bridge::clear_view( const void *owner )
{
    if( std::erase_if( views, [owner]( const view_entry & v ) {
    return v.owner == owner;
} ) > 0 ) {
        publish_views();
    }
}

auto cbn_bridge::game_running() -> bool
{
    return in_game;
}

auto cbn_bridge::query_player_info( player_info &out ) -> bool
{
    if( !in_game ) {
        return false;
    }
    const auto &u = get_avatar();
    out.name = u.get_name();
    const auto p = u.abs_pos();
    out.x = p.x();
    out.y = p.y();
    out.z = p.z();
    out.parts.clear();
    for( const auto &bp : u.get_all_body_parts( true ) ) {
        out.parts.push_back( { .id = bp.id().str(), .hp_cur = u.get_part_hp_cur( bp ), .hp_max = u.get_part_hp_max( bp ) } );
    }
    return true;
}

// ---------------------------------------------------------------------------
// Mouse in the Godot UI (cbn_godot_ui.h)
// ---------------------------------------------------------------------------

void cbn_register_mouse( input_context &ctxt )
{
    if( !cbn_godot_ui() ) {
        return;
    }
    const auto registered = ctxt.get_registered_actions_copy();
    for( const auto *act : { "MOUSE_MOVE", "SELECT", "SCROLL_UP", "SCROLL_DOWN" } ) {
        if( std::ranges::find( registered, act ) == registered.end() ) {
            ctxt.register_action( act );
        }
    }
}

auto cbn_mouse_target( const std::string &action ) -> std::string
{
    return action == "MOUSE_MOVE" || action == "SELECT" ? mouse_target : std::string();
}

auto cbn_target_index( const std::string &target, const std::string &prefix ) -> int
{
    if( target.size() <= prefix.size() + 1 || !target.starts_with( prefix ) || target[prefix.size()] != ':' ) {
        return -1;
    }
    auto n = 0;
    for( const auto c : target.substr( prefix.size() + 1 ) ) {
        if( c < '0' || c > '9' || n > 100000000 ) {
            return -1;
        }
        n = n * 10 + ( c - '0' );
    }
    return n;
}
