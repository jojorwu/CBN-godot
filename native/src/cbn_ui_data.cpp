// Game state for the Godot HUD (cbn_bridge::query_hud), switching CBN's own curses sidebar off, and the
// text/color helpers of cbn_godot_ui.h. Game thread only. Values come from public APIs, as panels.cpp
// prints them.

#include "cbn_bridge.h"
#include "cbn_godot_ui.h"

#include <algorithm>
#include <array>
#include <map>
#include <cmath>
#include <sstream>
#include <stack>
#include <string>
#include <vector>

#include "avatar.h"
#include "bodypart.h"
#include "cached_options.h"
#include "character.h"
#include "character_functions.h"
#include "character_martial_arts.h"
#include "color.h"
#include "color_loader.h"
#include "cursesport.h"
#include "damage.h"
#include "game.h"
#include "item.h"
#include "json.h"
#include "language.h"
#include "map/map.h"
#include "map/mapdata.h"
#include "messages.h"
#include "monster.h"
#include "npc.h"
#include "options.h"
#include "output.h"
#include "panels.h"
#include "sdltiles.h"
#include "string_formatter.h"
#include "translations.h"
#include "type_id.h"
#include "ui_manager.h"
#include "units.h"
#include "units_utility.h"
#include "vehicle/vehicle.h"
#include "vehicle/vpart_position.h"
#include "weather/weather.h"

namespace
{

struct rgb8 {
    std::uint32_t value = 0;
};

} // namespace

template<>
rgb8 color_loader<rgb8>::from_rgb( const int r, const int g, const int b )
{
    return { static_cast<std::uint32_t>( ( r & 0xff ) << 16 | ( g & 0xff ) << 8 | ( b & 0xff ) ) };
}

// panel_manager keeps the sidebar width private and only ever sets it to the layout's width.
// Explicit instantiation may name private members, so this reaches it without touching CBN's sources.
auto sidebar_width_of( panel_manager &m ) -> int &;
template<int panel_manager::*Width>
struct sidebar_width_access {
    friend auto sidebar_width_of( panel_manager &m ) -> int & {
        return m.*Width;
    }
};
template struct sidebar_width_access<&panel_manager::width_right>;

namespace
{

auto palette() -> const std::array<rgb8, color_loader<rgb8>::COLOR_NAMES_COUNT> & // *NOPAD*
{
    static const auto colors = [] {
        auto p = std::array<rgb8, color_loader<rgb8>::COLOR_NAMES_COUNT> {};
        color_loader<rgb8>().load( p );
        return p;
    }();
    return colors;
}

auto palette_rgb( const int index ) -> std::uint32_t
{
    return palette()[static_cast<std::size_t>( index ) % palette().size()].value;
}

/// Foreground RGB of a curses color, as cursesport's wattron() picks it.
auto rgb_of( const nc_color &c ) -> std::uint32_t
{
    const auto fg = static_cast<int>( cata_cursesport::colorpairs[c.to_color_pair_index()].FG );
    return palette_rgb( fg + ( c.is_bold() ? 8 : 0 ) );
}

auto hex( const std::uint32_t rgb ) -> std::string
{
    return string_format( "#%06x", rgb );
}

/// One span of text in a color as BBCode; "[" is escaped.
auto bbcode_span( const std::string &text, const nc_color &c ) -> std::string
{
    auto body = std::string{};
    for( const auto ch : text ) {
        body += ch == '[' ? std::string( "[lb]" ) : std::string( 1, ch );
    }
    auto out = "[color=" + hex( rgb_of( c ) ) + "]" + body + "[/color]";
    const auto bg = static_cast<int>( cata_cursesport::colorpairs[c.to_color_pair_index()].BG ) +
                    ( c.is_blink() ? 8 : 0 );
    if( bg != 0 ) { // black is the terminal's background: let the Godot panel show through
        out = "[bgcolor=" + hex( palette_rgb( bg ) ) + "]" + out + "[/bgcolor]";
    }
    return out;
}

void apply_sidebar_visibility( const bool hide )
{
    auto &mgr = panel_manager::get_manager();
    static auto hidden = false;
    // Panel toggles as they were before hiding, by name. panel_options.json can't restore them: it only
    // exists once the player edited the sidebar.
    static auto saved_toggles = std::map<std::string, bool> {};
    auto &layout = mgr.get_current_layout();
    if( !hide ) {
        if( hidden ) {
            hidden = false;
            for( auto &panel : layout ) {
                if( const auto it = saved_toggles.find( panel.get_name() ); it != saved_toggles.end() ) {
                    panel.toggle = it->second;
                }
            }
            saved_toggles.clear();
            sidebar_width_of( mgr ) = layout.empty() ? 0 : layout.front().get_width(); // as panel_manager::init()
            ui_manager::screen_resized();
            refresh_display();
        }
        return;
    }
    for( auto &panel : layout ) {
        saved_toggles.try_emplace( panel.get_name(), panel.toggle ); // panels Lua adds later too
        panel.toggle = false;
    }
    if( !hidden || sidebar_width_of( mgr ) != 0 ) {
        hidden = true;
        sidebar_width_of( mgr ) = 0;
        ui_manager::screen_resized(); // the map takes the freed columns
        refresh_display();            // present now, the game may be waiting for input
    }
}

/// "messages": [BBCode], oldest first; only written when the log changed since the last call.
void add_messages( JsonOut &jo, const std::size_t max_messages )
{
    // The message store is private to messages.cpp; its save format carries type and count.
    auto buf = std::ostringstream{};
    {
        auto jsout = JsonOut( buf );
        jsout.start_object();
        Messages::serialize( jsout );
        jsout.end_object();
    }
    static auto last = std::string{};
    if( buf.str() == last ) {
        return;
    }
    last = buf.str();

    auto in = std::istringstream( last );
    auto jsin = JsonIn( in );
    const auto root = jsin.get_object();
    const auto log = root.get_object( "player_messages" );
    root.allow_omitted_members();
    log.allow_omitted_members(); // curmes
    const auto msgs = log.get_array( "messages" );
    const auto first = msgs.size() > max_messages ? msgs.size() - max_messages : 0;
    jo.member( "messages" );
    jo.start_array();
    for( auto i = first; i < msgs.size(); i++ ) {
        const auto m = msgs.get_object( i );
        m.allow_omitted_members();
        const auto type = static_cast<game_message_type>( m.get_int( "type" ) );
        if( type == m_debug && !debug_mode ) {
            continue;
        }
        const auto count = m.get_int( "count" );
        auto text = m.get_string( "message" );
        if( count > 1 ) {
            //~ Message %s on the message log was repeated %d times, e.g. "You hear a whack! x 12"
            text = string_format( _( "%s x %d" ), text, count );
        }
        jo.write( cbn_bbcode( text, msgtype_to_color( type ) ) );
    }
    jo.end_array();
}

/// {frac 0..1, text, color} for a status bar with a CBN description.
void add_bar( JsonOut &jo, const std::string &name, const double frac,
              const std::pair<std::string, nc_color> &desc )
{
    jo.member( name );
    jo.start_object();
    jo.member( "frac", std::clamp( frac, 0.0, 1.0 ) );
    jo.member( "text", desc.first );
    jo.member( "color", cbn_color_hex( desc.second ) );
    jo.end_object();
}

/// panels.cpp's temp_stat(): the most extreme body part temperature, described.
void add_temperature( JsonOut &jo, const avatar &u )
{
    const auto celsius = []( const units::temperature t ) {
        return units::to_millidegree_celsius( t ) / 1000.0;
    };
    auto extreme = BODYTEMP_NORM;
    for( const auto &bp : u.get_all_body_parts( true ) ) {
        const auto t = u.get_part_temp_cur( bp );
        if( std::abs( celsius( t ) - celsius( BODYTEMP_NORM ) ) >
            std::abs( celsius( extreme ) - celsius( BODYTEMP_NORM ) ) ) {
            extreme = t;
        }
    }
    auto desc = std::pair<std::string, nc_color> { _( "Freezing!" ), c_blue };
    if( extreme > BODYTEMP_SCORCHING ) {
        desc = { _( "Scorching!" ), c_red };
    } else if( extreme > BODYTEMP_VERY_HOT ) {
        desc = { _( "Very hot!" ), c_light_red };
    } else if( extreme > BODYTEMP_HOT ) {
        desc = { _( "Warm" ), c_yellow };
    } else if( extreme > BODYTEMP_COLD ) {
        desc = { _( "Comfortable" ), c_green };
    } else if( extreme > BODYTEMP_VERY_COLD ) {
        desc = { _( "Chilly" ), c_light_blue };
    } else if( extreme > BODYTEMP_FREEZING ) {
        desc = { _( "Very cold!" ), c_cyan };
    }
    // Marker position on a freezing..scorching scale.
    const auto lo = celsius( BODYTEMP_FREEZING );
    const auto hi = celsius( BODYTEMP_SCORCHING );
    add_bar( jo, "temp", ( celsius( extreme ) - lo ) / ( hi - lo ), desc );
}

void add_body( JsonOut &jo, const avatar &u )
{
    static const auto bleed = efftype_id( "bleed" );
    static const auto bandaged = efftype_id( "bandaged" );
    static const auto disinfected = efftype_id( "disinfected" );
    static const auto infected = efftype_id( "infected" );
    jo.member( "parts" );
    jo.start_array();
    for( const auto &bp : u.get_all_body_parts( true ) ) {
        jo.start_object();
        jo.member( "id", bp.id().str() );
        jo.member( "name", bp->name.translated() );
        jo.member( "hp", u.get_part_hp_cur( bp ) );
        jo.member( "max", u.get_part_hp_max( bp ) );
        jo.member( "broken", u.is_limb_broken( bp ) );
        jo.member( "bleed", u.has_effect( bleed, bp.id() ) );
        jo.member( "bandaged", u.has_effect( bandaged, bp.id() ) );
        jo.member( "disinfected", u.has_effect( disinfected, bp.id() ) );
        jo.member( "infected", u.has_effect( infected, bp.id() ) );
        jo.end_object();
    }
    jo.end_array();
}

void add_hud( JsonOut &jo, const std::size_t max_messages )
{
    const avatar &u = get_avatar();
    jo.member( "name", u.get_name() );
    jo.member( "safe", g->safe_mode != SAFE_MODE_OFF );
    add_body( jo, u );
    add_temperature( jo, u );
    jo.member( "focus", u.focus_pool );
    jo.member( "pain", u.get_perceived_pain() );
    add_bar( jo, "pain_text", u.get_perceived_pain() / 100.0, u.get_pain_description() );
    jo.member( "morale", u.get_morale_level() );
    add_bar( jo, "hunger", u.get_kcal_percent(), u.get_hunger_description() );
    add_bar( jo, "thirst", 1.0 - u.get_thirst() / 600.0, u.get_thirst_description() );
    add_bar( jo, "fatigue", 1.0 - u.get_fatigue() / 1000.0, u.get_fatigue_description() );
    const auto stamina_max = std::max( u.get_stamina_max(), 1 );
    const auto stamina_pct = u.get_stamina() * 100 / stamina_max;
    add_bar( jo, "stamina", static_cast<double>( u.get_stamina() ) / stamina_max,
    { string_format( "%d%%", stamina_pct ), c_light_green } );

    const auto &weapon = u.primary_weapon();
    jo.member( "weapon", u.is_armed() ? weapon.tname() : std::string( _( "fists" ) ) );
    jo.member( "style", u.martial_arts_data->selected_style_name( u ) );
    jo.member( "bash", weapon.damage_melee( DT_BASH ) );
    jo.member( "cut", weapon.damage_melee( DT_CUT ) );
    jo.member( "stab", weapon.damage_melee( DT_STAB ) );

    jo.member( "weight", string_format( "%.1f / %.0f %s", convert_weight( u.weight_carried() ),
                                        convert_weight( u.weight_capacity() ), weight_units() ) );
    jo.member( "weight_frac", units::to_gram( u.weight_carried() ) /
               std::max( 1.0, static_cast<double>( units::to_gram( u.weight_capacity() ) ) ) );
    jo.member( "volume", string_format( "%s / %s %s", format_volume( u.volume_carried() ),
                                        format_volume( u.volume_capacity() ), volume_units_abbr() ) );
    jo.member( "volume_frac", units::to_milliliter( u.volume_carried() ) /
               std::max( 1.0, static_cast<double>( units::to_milliliter( u.volume_capacity() ) ) ) );
    add_messages( jo, max_messages );
}

/// panels.cpp's minimap colors: vehicle part, furniture or terrain; unseen tiles black.
auto map_color( const map &here, const tripoint_bub_ms &p ) -> nc_color
{
    if( const auto vp = here.veh_at( p ) ) {
        return vp->vehicle().part_color( vp->part_index() );
    }
    if( const auto f = here.furn( p ) ) {
        return f->color();
    }
    return here.ter( p )->color();
}

/// RGB8 tiles around the avatar, size x size, north up; creatures the avatar sees as dots.
void fill_minimap( std::vector<std::uint8_t> &out, const int size )
{
    const avatar &u = get_avatar();
    const map &here = get_map();
    const auto center = u.bub_pos();
    const auto &cache = here.access_cache( center.z() );
    out.assign( static_cast<std::size_t>( size * size * 3 ), 0 );
    const auto half = size / 2;
    for( auto y = 0; y < size; y++ ) {
        for( auto x = 0; x < size; x++ ) {
            const auto p = tripoint_bub_ms( center.x() + x - half, center.y() + y - half, center.z() );
            if( !cache.inbounds( p.xy() ) ) {
                continue;
            }
            const auto lit = cache.visibility_cache[cache.idx( p.x(), p.y() )];
            if( lit == lit_level::BLANK || lit == lit_level::DARK ) {
                continue;
            }
            auto rgb = rgb_of( map_color( here, p ) );
            if( const auto *c = g->critter_at<Creature>( p ); c != nullptr && c != &u && u.sees( *c ) ) {
                rgb = c->is_monster() ? 0xff4040 : 0x40a0ff;
            } else if( lit == lit_level::LOW ) {
                rgb = ( rgb >> 1 ) & 0x7f7f7f; // dim
            }
            const auto i = static_cast<std::size_t>( ( y * size + x ) * 3 );
            out[i] = static_cast<std::uint8_t>( rgb >> 16 );
            out[i + 1] = static_cast<std::uint8_t>( rgb >> 8 );
            out[i + 2] = static_cast<std::uint8_t>( rgb );
        }
    }
}

} // namespace

auto cbn_godot_ui() -> bool
{
    return get_options().has_option( "GODOT_UI" ) && get_option<bool>( "GODOT_UI" );
}

void cbn_json_rect( JsonOut &jo, const catacurses::window &w )
{
    const auto font = get_sdl_font_size();
    const auto screen = get_sdl_display_buffer_size();
    jo.member( "rect" );
    jo.write( std::vector<int> { getbegx( w ) * font.x, getbegy( w ) * font.y, getmaxx( w ) * font.x, getmaxy( w ) * font.y } );
    jo.member( "screen" );
    jo.write( std::vector<int> { screen.x, screen.y } );
    jo.member( "cell" );
    jo.write( std::vector<int> { font.x, font.y } );
}

auto cbn_color_hex( const nc_color &c ) -> std::string
{
    return hex( rgb_of( c ) );
}

/// Same tag handling as print_colored_text() in output.cpp.
auto cbn_bbcode( const std::string &text, const nc_color &base ) -> std::string
{
    auto out = std::string{};
    auto stack = std::stack<nc_color> {};
    stack.push( base );
    for( auto seg : split_by_color( text ) ) {
        if( seg.empty() ) {
            continue;
        }
        if( seg[0] == '<' ) {
            const auto type = update_color_stack( stack, seg, report_color_error::no );
            if( type != color_tag_parse_result::non_color_tag ) {
                seg = rm_prefix( seg );
            }
        }
        if( !seg.empty() ) {
            out += bbcode_span( seg, stack.empty() ? base : stack.top() );
        }
    }
    return out;
}

void cbn_bridge::query_hud( hud_state &out, const std::size_t max_messages )
{
    out = {};
    const auto enabled = cbn_godot_ui();
    apply_sidebar_visibility( enabled );
    auto os = std::ostringstream{};
    auto jo = JsonOut( os );
    jo.start_object();
    jo.member( "enabled", enabled );
    jo.member( "in_game", game_running() );
    jo.member( "lang", get_language().id );
    if( enabled && game_running() ) {
        add_hud( jo, max_messages );
        out.minimap_size = 61;
        fill_minimap( out.minimap, out.minimap_size );
    }
    jo.end_object();
    out.json = os.str();
}
