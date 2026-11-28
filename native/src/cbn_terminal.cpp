#include "cbn_terminal.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include <godot_cpp/classes/display_server.hpp>
#include <godot_cpp/classes/engine.hpp>
#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/input.hpp>
#include <godot_cpp/classes/input_event_joypad_button.hpp>
#include <godot_cpp/classes/input_event_key.hpp>
#include <godot_cpp/classes/input_event_mouse.hpp>
#include <godot_cpp/classes/input_event_mouse_button.hpp>
#include <godot_cpp/classes/input_event_mouse_motion.hpp>
#include <godot_cpp/classes/os.hpp>
#include <godot_cpp/classes/project_settings.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/shader.hpp>
#include <godot_cpp/classes/scene_tree.hpp>
#include <godot_cpp/classes/viewport.hpp>
#include <godot_cpp/classes/window.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

namespace godot
{

namespace
{

auto to_special( Key k, bool shift ) -> cbn_bridge::special_key
{
    using sk = cbn_bridge::special_key;
    switch( k ) {
        case KEY_UP: return sk::up;
        case KEY_DOWN: return sk::down;
        case KEY_LEFT: return sk::left;
        case KEY_RIGHT: return sk::right;
        case KEY_HOME: return sk::home;
        case KEY_END: return sk::end;
        case KEY_PAGEUP: return sk::page_up;
        case KEY_PAGEDOWN: return sk::page_down;
        case KEY_ENTER:
        case KEY_KP_ENTER: return sk::enter;
        case KEY_BACKSPACE: return sk::backspace;
        case KEY_TAB: return shift ? sk::back_tab : sk::tab;
        case KEY_ESCAPE: return sk::escape;
        case KEY_DELETE: return sk::del;
        default: break;
    }
    if( k >= KEY_F1 && k <= KEY_F12 ) {
        return static_cast<sk>( static_cast<int>( sk::f1 ) + ( k - KEY_F1 ) );
    }
    return sk::none;
}

/// D-pad and left stick of the first joypad as SDL hat bits (up 1, right 2, down 4, left 8).
auto joy_hat() -> int
{
    auto *in = Input::get_singleton();
    const auto pads = in->get_connected_joypads();
    if( pads.is_empty() ) {
        return 0;
    }
    const int dev = pads[0];
    const auto x = in->get_joy_axis( dev, JOY_AXIS_LEFT_X );
    const auto y = in->get_joy_axis( dev, JOY_AXIS_LEFT_Y );
    constexpr auto dead = 0.5f;
    auto hat = 0;
    hat |= in->is_joy_button_pressed( dev, JOY_BUTTON_DPAD_UP ) || y < -dead ? 1 : 0;
    hat |= in->is_joy_button_pressed( dev, JOY_BUTTON_DPAD_RIGHT ) || x > dead ? 2 : 0;
    hat |= in->is_joy_button_pressed( dev, JOY_BUTTON_DPAD_DOWN ) || y > dead ? 4 : 0;
    hat |= in->is_joy_button_pressed( dev, JOY_BUTTON_DPAD_LEFT ) || x < -dead ? 8 : 0;
    return hat;
}

auto is_dpad( JoyButton b ) -> bool
{
    return b == JOY_BUTTON_DPAD_UP || b == JOY_BUTTON_DPAD_DOWN || b == JOY_BUTTON_DPAD_LEFT ||
           b == JOY_BUTTON_DPAD_RIGHT;
}

} // namespace

void CbnTerminal::_bind_methods()
{
    ClassDB::bind_method( D_METHOD( "set_base_path", "path" ), &CbnTerminal::set_base_path );
    ClassDB::bind_method( D_METHOD( "get_base_path" ), &CbnTerminal::get_base_path );
    ADD_PROPERTY( PropertyInfo( Variant::STRING, "base_path", PROPERTY_HINT_GLOBAL_DIR ), "set_base_path",
                  "get_base_path" );
    ClassDB::bind_method( D_METHOD( "set_user_dir", "path" ), &CbnTerminal::set_user_dir );
    ClassDB::bind_method( D_METHOD( "get_user_dir" ), &CbnTerminal::get_user_dir );
    ADD_PROPERTY( PropertyInfo( Variant::STRING, "user_dir", PROPERTY_HINT_GLOBAL_DIR ), "set_user_dir",
                  "get_user_dir" );
    ClassDB::bind_method( D_METHOD( "set_mouse_hit", "hit" ), &CbnTerminal::set_mouse_hit );
    ClassDB::bind_method( D_METHOD( "get_screen_texture" ), &CbnTerminal::get_screen_texture );
    // Game left its main menu (or failed to start). Unconnected: the scene tree quits with the status.
    ADD_SIGNAL( MethodInfo( "game_exited", PropertyInfo( Variant::INT, "status" ) ) );
}

void CbnTerminal::_ready()
{
    if( Engine::get_singleton()->is_editor_hint() ) {
        return;
    }
    const auto globalize = []( const String & p ) {
        // res:// can't be globalized in an exported game: the .gdignore'd asset folder ships next to the exe.
        const auto path = p.begins_with( "res://" ) && !OS::get_singleton()->has_feature( "editor" ) ?
                          OS::get_singleton()->get_executable_path().get_base_dir().path_join( p.trim_prefix( "res://" ) ) :
                          ProjectSettings::get_singleton()->globalize_path( p );
        return std::string( path.utf8().get_data() );
    };
    {
        auto &st = cbn_bridge::get();
        const auto lock = std::lock_guard( st.mtx );
        st.joypad_connected = !Input::get_singleton()->get_connected_joypads().is_empty();
    }
    // shortcut: IME stays on for the whole game (CBN's ime_sentry drives a hidden SDL window, not
    // Godot's). Fine for layouts without IME; CJK users may need to switch the IME off for hotkeys.
    DisplayServer::get_singleton()->window_set_ime_active( true, get_window()->get_window_id() );
    auto args = std::vector<std::string> {};
    for( const auto &a : OS::get_singleton()->get_cmdline_user_args() ) {
        args.emplace_back( a.utf8().get_data() );
    }
    cbn_bridge::start( { .base_path = globalize( base_path ), .user_dir = globalize( user_dir ), .args = args } );
    const auto s = get_size();
    cbn_bridge::request_resize( int( s.x ), int( s.y ) );
    // SDL blend modes the default (mix) doesn't cover, indexed by draw_cmd::blend.
    const char *const modes[] = { "blend_disabled", nullptr, "blend_add", "blend_mul" };
    for( auto i = size_t{ 0 }; i < blend_materials.size(); i++ ) {
        if( modes[i] == nullptr ) {
            continue;
        }
        auto shader = Ref<Shader>();
        shader.instantiate();
        shader->set_code( String( "shader_type canvas_item;\nrender_mode " ) + modes[i] + ";\n" );
        blend_materials[i].instantiate();
        blend_materials[i]->set_shader( shader );
    }
    set_texture_filter( TEXTURE_FILTER_NEAREST );
    set_process( true );
}

void CbnTerminal::_notification( int what )
{
    if( what == NOTIFICATION_PREDELETE ) {
        for( const auto &rid : items ) {
            RenderingServer::get_singleton()->free_rid( rid );
        }
        items.clear();
        free_screen();
    }
    if( what == NOTIFICATION_OS_IME_UPDATE && is_processing() ) {
        auto text = std::string( DisplayServer::get_singleton()->ime_get_text().utf8().get_data() );
        if( text != ime_text ) { // the OS also reports caret moves; CBN takes any event as input
            ime_text = text;
            auto ev = cbn_bridge::key_event{ .special = cbn_bridge::special_key::text_edit };
            ev.text = std::move( text );
            cbn_bridge::push_key( ev );
        }
    }
    if( what == NOTIFICATION_RESIZED && is_processing() ) {
        const auto s = get_size();
        cbn_bridge::request_resize( int( s.x ), int( s.y ) );
    }
}

void CbnTerminal::drain_log()
{
    auto &st = cbn_bridge::get();
    auto lines = std::deque<std::string> {};
    auto finished = false;
    auto status = 0;
    {
        const auto lock = std::lock_guard( st.mtx );
        lines.swap( st.log_lines );
        finished = st.finished;
        status = st.exit_status;
    }
    for( const auto &l : lines ) {
        const auto s = String::utf8( l.c_str() );
        if( l.find( " ERROR " ) != std::string::npos ) {
            UtilityFunctions::push_error( s );
        } else if( l.find( " WARNING " ) != std::string::npos ) {
            UtilityFunctions::push_warning( s );
        } else {
            UtilityFunctions::print( s );
        }
    }
    if( finished && !exited ) {
        exited = true;
        if( get_signal_connection_list( "game_exited" ).is_empty() ) {
            get_tree()->quit( status );
        } else {
            emit_signal( "game_exited", status );
        }
    }
}

void CbnTerminal::free_screen()
{
    auto *rs = RenderingServer::get_singleton();
    if( screen_vp.is_valid() ) {
        rs->free_rid( screen_vp );
        rs->free_rid( screen_canvas );
    }
    screen_vp = RID();
    screen_canvas = RID();
    screen_id = 0;
}

void CbnTerminal::apply( cbn_bridge::frame_batch &batch )
{
    auto *rs = RenderingServer::get_singleton();
    for( auto &up : batch.uploads ) {
        auto bytes = PackedByteArray();
        bytes.resize( int64_t( up.rgba.size() ) );
        std::memcpy( bytes.ptrw(), up.rgba.data(), up.rgba.size() );
        const auto img = Image::create_from_data( up.w, up.h, false, Image::FORMAT_RGBA8, bytes );
        auto &tex = textures[up.id];
        if( tex.is_valid() && tex->get_size() == Vector2( up.w, up.h ) ) {
            tex->update( img );
        } else {
            tex = ImageTexture::create_from_image( img );
        }
    }
    if( batch.screen_id != 0 && ( batch.screen_id != screen_id ||
                                  screen_size != Vector2i( batch.screen_w, batch.screen_h ) ) ) {
        free_screen();
        screen_id = batch.screen_id;
        screen_size = Vector2i( batch.screen_w, batch.screen_h );
        screen_vp = rs->viewport_create();
        rs->viewport_set_size( screen_vp, screen_size.x, screen_size.y );
        rs->viewport_set_disable_3d( screen_vp, true );
        rs->viewport_set_transparent_background( screen_vp, true );
        rs->viewport_set_clear_mode( screen_vp, RenderingServer::VIEWPORT_CLEAR_NEVER );
        rs->viewport_set_update_mode( screen_vp, RenderingServer::VIEWPORT_UPDATE_DISABLED ); // ONCE per replay
        screen_canvas = rs->canvas_create();
        rs->viewport_attach_canvas( screen_vp, screen_canvas );
        rs->viewport_set_active( screen_vp, true );
    }
    if( screen_vp.is_valid() && !batch.cmds.empty() ) {
        replay( batch.cmds );
    }
    for( const auto id : batch.freed ) {
        if( const auto it = textures.find( id ); it != textures.end() ) {
            retired.push_back( it->second ); // a canvas item of this batch may still use it
            textures.erase( it );
        }
    }
}

void CbnTerminal::replay( const std::vector<cbn_bridge::draw_cmd> &cmds )
{
    using cbn_bridge::draw_cmd;
    auto *rs = RenderingServer::get_singleton();
    // Commands come grouped by texture (batch_order, game thread). One canvas item per run sharing blend
    // mode, filter and clip (those are per item in Godot), and one triangle array per run of one texture
    // in it: a call per sprite into the RenderingServer was most of the replay at the farthest zoom.
    auto item = RID();
    const draw_cmd *state = nullptr; // first command of the current canvas item
    const auto same_state = []( const draw_cmd & a, const draw_cmd & b ) {
        return a.mode == b.mode && a.linear == b.linear && a.clip == b.clip &&
               ( !a.clip || std::equal( std::begin( a.clip_rect ), std::end( a.clip_rect ), std::begin( b.clip_rect ) ) );
    };
    auto run_tex = -1; // texture id of the pending triangles, 0 = fills
    auto run_rid = RID();
    auto run_size = Vector2( 1, 1 );
    static auto points = std::vector<Vector2>(); // main thread only, kept to reuse the memory
    static auto uvs = std::vector<Vector2>();
    static auto colors = std::vector<Color>();
    const auto flush = [&] {
        if( points.empty() ) {
            return;
        }
        const auto n = int64_t( points.size() );
        auto p = PackedVector2Array();
        p.resize( n );
        std::memcpy( p.ptrw(), points.data(), size_t( n ) * sizeof( Vector2 ) );
        auto c = PackedColorArray();
        c.resize( n );
        std::memcpy( c.ptrw(), colors.data(), size_t( n ) * sizeof( Color ) );
        auto u = PackedVector2Array();
        if( run_tex != 0 ) {
            u.resize( n );
            std::memcpy( u.ptrw(), uvs.data(), size_t( n ) * sizeof( Vector2 ) );
        }
        auto idx = PackedInt32Array();
        idx.resize( n / 4 * 6 );
        auto *w = idx.ptrw();
        for( auto q = int32_t( 0 ); q < int32_t( n / 4 ); q++ ) { // quads: 0 1 2, 0 2 3
            const auto b = q * 4;
            w[q * 6 + 0] = b;
            w[q * 6 + 1] = b + 1;
            w[q * 6 + 2] = b + 2;
            w[q * 6 + 3] = b;
            w[q * 6 + 4] = b + 2;
            w[q * 6 + 5] = b + 3;
        }
        rs->canvas_item_add_triangle_array( item, idx, p, c, u, PackedInt32Array(), PackedFloat32Array(), run_rid );
        points.clear();
        uvs.clear();
        colors.clear();
    };
    for( const auto &c : cmds ) {
        const auto tex_id = c.k == draw_cmd::kind::texture ? c.tex : 0;
        if( tex_id != 0 && tex_id != run_tex ) {
            const auto it = textures.find( tex_id );
            if( it == textures.end() ) {
                continue; // never uploaded, see the shortcut in cbn_sdl_destroy_texture
            }
        }
        if( state == nullptr || !same_state( *state, c ) ) {
            flush();
            run_tex = -1;
            state = &c;
            item = rs->canvas_item_create();
            rs->canvas_item_set_parent( item, screen_canvas );
            rs->canvas_item_set_draw_index( item, int( items.size() ) );
            items.push_back( item );
            if( const auto &mat = blend_materials[size_t( c.mode )]; mat.is_valid() ) {
                rs->canvas_item_set_material( item, mat->get_rid() );
            }
            rs->canvas_item_set_default_texture_filter( item, c.linear ?
                    RenderingServer::CANVAS_ITEM_TEXTURE_FILTER_LINEAR : RenderingServer::CANVAS_ITEM_TEXTURE_FILTER_NEAREST );
            if( c.clip ) {
                rs->canvas_item_set_custom_rect( item, true, Rect2( c.clip_rect[0], c.clip_rect[1], c.clip_rect[2],
                                                 c.clip_rect[3] ) );
                rs->canvas_item_set_clip( item, true );
            }
        }
        if( tex_id != run_tex ) {
            flush();
            run_tex = tex_id;
            run_rid = RID();
            run_size = Vector2( 1, 1 );
            if( tex_id != 0 ) {
                const auto &tex = textures.find( tex_id )->second;
                run_rid = tex->get_rid();
                run_size = tex->get_size();
            }
        }
        const auto color = Color( c.rgba[0] / 255.0f, c.rgba[1] / 255.0f, c.rgba[2] / 255.0f, c.rgba[3] / 255.0f );
        // Corners clockwise from top left. SDL: flip inside dst, then rotate clockwise around dst.position + center.
        const auto pos = Vector2( c.dst[0], c.dst[1] );
        const auto size = Vector2( c.dst[2], c.dst[3] );
        const Vector2 local[4] = { Vector2( 0, 0 ), Vector2( size.x, 0 ), size, Vector2( 0, size.y ) };
        if( c.angle == 0 && !c.flip_h && !c.flip_v ) {
            for( const auto &l : local ) {
                points.push_back( pos + l );
            }
        } else {
            const auto center = Vector2( c.center[0], c.center[1] );
            const auto xf = Transform2D( Math::deg_to_rad( c.angle ), Size2( c.flip_h ? -1 : 1, c.flip_v ? -1 : 1 ), 0,
                                         pos + center );
            for( const auto &l : local ) {
                points.push_back( xf.xform( l - center ) );
            }
        }
        for( auto k = 0; k < 4; k++ ) {
            colors.push_back( color );
        }
        if( tex_id != 0 ) {
            const auto x0 = c.src[0] / run_size.x;
            const auto y0 = c.src[1] / run_size.y;
            const auto x1 = ( c.src[0] + c.src[2] ) / run_size.x;
            const auto y1 = ( c.src[1] + c.src[3] ) / run_size.y;
            uvs.push_back( Vector2( x0, y0 ) );
            uvs.push_back( Vector2( x1, y0 ) );
            uvs.push_back( Vector2( x1, y1 ) );
            uvs.push_back( Vector2( x0, y1 ) );
        }
    }
    flush();
}

void CbnTerminal::_process( double delta )
{
    drain_log();
    audio.process( delta );
    {
        const auto hat = joy_hat();
        auto &st = cbn_bridge::get();
        auto hidden = false;
        auto mode = std::string();
        auto want_vsync = 0;
        auto cbn_win = Vector2i();
        {
            const auto lock = std::lock_guard( st.mtx );
            st.joy_hat = hat;
            hidden = st.cursor_hidden;
            mode = st.screen_mode;
            want_vsync = st.vsync ? 1 : 0;
            cbn_win = Vector2i( st.cbn_win_w, st.cbn_win_h );
            st.cbn_win_w = 0;
            st.cbn_win_h = 0;
        }
        Input::get_singleton()->set_mouse_mode( hidden ? Input::MOUSE_MODE_HIDDEN : Input::MOUSE_MODE_VISIBLE );
        apply_display_options( mode, want_vsync );
        // CBN's TERMINAL_X/Y changed: resize the window to it. In fullscreen the monitor size wins.
        if( cbn_win.x > 0 && ( screen_mode.empty() || screen_mode == "no" ) &&
            get_window()->get_size() != cbn_win ) {
            get_window()->set_size( cbn_win );
        }
    }
    auto *rs = RenderingServer::get_singleton();
    // Last frame rendered the previous replay into the screen viewport; the pixels stay, the items go.
    for( const auto &rid : items ) {
        rs->free_rid( rid );
    }
    items.clear();
    retired.clear();

    auto batches = std::vector<cbn_bridge::frame_batch> {};
    {
        auto &st = cbn_bridge::get();
        const auto lock = std::lock_guard( st.mtx );
        batches.swap( st.batches );
    }
    if( batches.empty() ) {
        answer_screenshot(); // no new replay this frame: the viewport shows the last present
        return;
    }
    for( auto &b : batches ) {
        apply( b );
    }
    if( screen_vp.is_valid() ) {
        rs->viewport_set_update_mode( screen_vp, RenderingServer::VIEWPORT_UPDATE_ONCE );
    }
    queue_redraw();
}

void CbnTerminal::answer_screenshot()
{
    auto &st = cbn_bridge::get();
    {
        const auto lock = std::lock_guard( st.mtx );
        if( !st.want_shot || st.shot_ready ) {
            return;
        }
    }
    auto shot = cbn_bridge::texture_upload{};
    if( screen_vp.is_valid() ) {
        auto *rs = RenderingServer::get_singleton();
        const auto img = rs->texture_2d_get( rs->viewport_get_texture( screen_vp ) );
        if( img.is_valid() && !img->is_empty() ) {
            img->convert( Image::FORMAT_RGBA8 );
            const auto data = img->get_data();
            shot.w = img->get_width();
            shot.h = img->get_height();
            shot.rgba.assign( data.ptr(), data.ptr() + data.size() );
            for( auto i = size_t{ 3 }; i < shot.rgba.size(); i += 4 ) {
                shot.rgba[i] = 255; // the viewport is transparent where CBN blended onto nothing; a screen is opaque
            }
        }
    }
    {
        const auto lock = std::lock_guard( st.mtx );
        st.shot = std::move( shot );
        st.shot_ready = true;
    }
    st.input_cv.notify_all();
}

void CbnTerminal::apply_display_options( const std::string &mode, int want_vsync )
{
    auto *ds = DisplayServer::get_singleton();
    const auto win = get_window()->get_window_id();
    if( want_vsync != vsync ) {
        vsync = want_vsync;
        ds->window_set_vsync_mode( vsync ? DisplayServer::VSYNC_ENABLED : DisplayServer::VSYNC_DISABLED, win );
    }
    if( mode.empty() || mode == screen_mode ) {
        return; // empty: no present yet
    }
    screen_mode = mode;
    // Godot's FULLSCREEN is a borderless window over the whole display (CBN's "windowedbl").
    if( mode == "fullscreen" ) {
        ds->window_set_mode( DisplayServer::WINDOW_MODE_EXCLUSIVE_FULLSCREEN, win );
    } else if( mode == "windowedbl" ) {
        ds->window_set_mode( DisplayServer::WINDOW_MODE_FULLSCREEN, win );
    } else {
        ds->window_set_mode( mode == "maximized" ? DisplayServer::WINDOW_MODE_MAXIMIZED :
                             DisplayServer::WINDOW_MODE_WINDOWED, win );
        ds->window_set_flag( DisplayServer::WINDOW_FLAG_BORDERLESS, false, win ); // fullscreen forced it on
    }
}

void CbnTerminal::_draw()
{
    if( screen_vp.is_valid() ) {
        // sdltiles stretches display_buffer over the whole window (smaller than it when scaling_factor > 1).
        auto *rs = RenderingServer::get_singleton();
        rs->canvas_item_add_texture_rect( get_canvas_item(), Rect2( Vector2(), get_size() ),
                                          rs->viewport_get_texture( screen_vp ) );
    }
}

RID CbnTerminal::get_screen_texture() const
{
    return screen_vp.is_valid() ? RenderingServer::get_singleton()->viewport_get_texture( screen_vp ) : RID();
}

void CbnTerminal::_input( const Ref<InputEvent> &event )
{
    using sk = cbn_bridge::special_key;
    auto ev = cbn_bridge::key_event{};
    const Ref<InputEventMouse> mouse = event;
    if( mouse.is_valid() && !Rect2( Vector2(), get_size() ).has_point( get_local_mouse_position() ) ) {
        return; // over Godot UI next to the game (sidebar), not the game frame
    }
    if( mouse.is_valid() && mouse_hit.is_valid() ) {
        ev.target = String( mouse_hit.call( get_local_mouse_position() ) ).utf8().get_data();
    }
    if( const Ref<InputEventMouseMotion> m = event; m.is_valid() ) {
        const auto p = get_local_mouse_position();
        ev = { .special = sk::mouse_move, .x = int( p.x ), .y = int( p.y ), .target = ev.target };
    } else if( const Ref<InputEventMouseButton> b = event; b.is_valid() ) {
        const auto p = get_local_mouse_position();
        ev.x = int( p.x );
        ev.y = int( p.y );
        switch( b->get_button_index() ) {
            // CBN reacts to button release, like sdltiles does
            case MOUSE_BUTTON_LEFT: ev.special = b->is_pressed() ? sk::none : sk::mouse_left; break;
            case MOUSE_BUTTON_RIGHT: ev.special = b->is_pressed() ? sk::none : sk::mouse_right; break;
            case MOUSE_BUTTON_WHEEL_UP: ev.special = b->is_pressed() ? sk::wheel_up : sk::none; break;
            case MOUSE_BUTTON_WHEEL_DOWN: ev.special = b->is_pressed() ? sk::wheel_down : sk::none; break;
            default: break;
        }
        if( ev.special == sk::none ) {
            return;
        }
    } else if( const Ref<InputEventJoypadButton> j = event; j.is_valid() ) {
        if( !j->is_pressed() || is_dpad( j->get_button_index() ) ) {
            return; // the d-pad is polled by CBN as a hat, see joy_hat()
        }
        ev = { .special = sk::joy_button, .ch = uint32_t( j->get_button_index() ) };
    } else if( const Ref<InputEventKey> k = event; k.is_valid() ) {
        const auto code = k->get_keycode();
        ev.special = to_special( code, k->is_shift_pressed() );
        ev.shift = k->is_shift_pressed();
        ev.ctrl = k->is_ctrl_pressed();
        if( ev.special == sk::none ) {
            if( code >= KEY_KP_0 && code <= KEY_KP_9 && k->get_unicode() == 0 ) {
                ev = { .special = sk::numpad, .ch = uint32_t( code - KEY_KP_0 ) }; // NumLock off
            } else if( k->is_ctrl_pressed() && code >= KEY_A && code <= KEY_Z ) {
                ev.ch = uint32_t( code - KEY_A + 1 ); // curses ctrl codes
            } else if( k->get_unicode() != 0 ) {
                ev.ch = uint32_t( k->get_unicode() );
            } else {
                return; // bare modifier etc.
            }
        }
        ev.echo = k->is_echo();
        auto drop = false;
        {
            auto &st = cbn_bridge::get();
            const auto lock = std::lock_guard( st.mtx );
            // Held key: repeat only once the game took the last input, else the queue keeps the
            // character walking long after the key is released.
            drop = !k->is_pressed() || ( ev.echo && !st.keys.empty() );
            if( !k->is_pressed() ) {
                // CBN moves once per key event, so a repeat still in the queue is one more step the
                // player didn't ask for. A key still held echoes again after the repeat delay.
                std::erase_if( st.keys, []( const cbn_bridge::key_event &q ) { return q.echo; } );
            }
        }
        if( drop ) {
            get_viewport()->set_input_as_handled();
            return;
        }
    } else {
        return;
    }
    cbn_bridge::push_key( ev );
    get_viewport()->set_input_as_handled();
}

} // namespace godot
