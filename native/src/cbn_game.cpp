#include "cbn_game.h"

#include <algorithm>

#include <godot_cpp/classes/image.hpp>
#include <godot_cpp/classes/json.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/utility_functions.hpp>
#include <godot_cpp/variant/callable.hpp>

#include "cbn_bridge.h"

namespace godot
{

void CbnGame::_bind_methods()
{
    ClassDB::bind_method( D_METHOD( "request_player_info" ), &CbnGame::request_player_info );
    // Empty dictionary = no game running (main menu).
    ADD_SIGNAL( MethodInfo( "player_info", PropertyInfo( Variant::DICTIONARY, "info" ) ) );

    ClassDB::bind_method( D_METHOD( "request_ui_state" ), &CbnGame::request_ui_state );
    ClassDB::bind_method( D_METHOD( "set_max_messages", "count" ), &CbnGame::set_max_messages );
    ClassDB::bind_method( D_METHOD( "get_max_messages" ), &CbnGame::get_max_messages );
    ADD_PROPERTY( PropertyInfo( Variant::INT, "max_messages" ), "set_max_messages", "get_max_messages" );
    // The HUD's data (cbn_ui_data.cpp): enabled, in_game, lang and, in a game, the HUD values; minimap is
    // an Image (RGB8). messages [BBCode] only when the log changed since the last ui_state.
    ADD_SIGNAL( MethodInfo( "ui_state", PropertyInfo( Variant::DICTIONARY, "state" ) ) );

    // {seq, hud, top_seq} and, when seq != known_seq, views: the views Godot shows (parsed JSON, bottom
    // first; see cbn_bridge::set_view).
    ClassDB::bind_method( D_METHOD( "get_view", "known_seq" ), &CbnGame::get_view );
}

void CbnGame::request_player_info()
{
    // Deferred emit: Godot checks the object is still alive when the main thread dispatches it.
    const auto emit = Callable( this, "emit_signal" );
    cbn_bridge::post_call( [emit] {
        auto info = cbn_bridge::player_info{};
        auto d = Dictionary();
        if( cbn_bridge::query_player_info( info ) ) {
            d["name"] = String::utf8( info.name.c_str() );
            d["pos"] = Vector3i( info.x, info.y, info.z );
            auto parts = Dictionary();
            for( const auto &p : info.parts ) {
                parts[String::utf8( p.id.c_str() )] = Vector2i( p.hp_cur, p.hp_max );
            }
            d["hp"] = parts;
        }
        emit.call_deferred( "player_info", d );
    } );
}

void CbnGame::request_ui_state()
{
    if( ui_pending->exchange( true ) ) {
        return; // the last request hasn't run yet (game busy with a turn)
    }
    const auto emit = Callable( this, "emit_signal" );
    const auto max = std::size_t( std::max( max_messages, 0 ) );
    cbn_bridge::post_call( [emit, max, pending = ui_pending] {
        auto st = cbn_bridge::hud_state{};
        cbn_bridge::query_hud( st, max );
        pending->store( false );
        auto d = Dictionary( JSON::parse_string( String::utf8( st.json.c_str() ) ) );
        if( st.minimap_size > 0 ) {
            auto bytes = PackedByteArray();
            bytes.resize( int64_t( st.minimap.size() ) );
            std::copy( st.minimap.begin(), st.minimap.end(), bytes.ptrw() );
            d["minimap"] = Image::create_from_data( st.minimap_size, st.minimap_size, false, Image::FORMAT_RGB8, bytes );
        }
        emit.call_deferred( "ui_state", d );
    } );
}

Dictionary CbnGame::get_view( const int64_t known_seq ) const
{
    auto &st = cbn_bridge::get();
    auto json = std::string{};
    auto d = Dictionary();
    {
        const auto lock = std::lock_guard( st.mtx );
        d["seq"] = int64_t( st.view_seq );
        d["hud"] = st.hud_on_top;
        d["top_seq"] = int64_t( st.top_seq );
        if( int64_t( st.view_seq ) == known_seq ) {
            return d;
        }
        json = st.views_json;
    }
    d["views"] = JSON::parse_string( String::utf8( json.c_str() ) );
    return d;
}

} // namespace godot
