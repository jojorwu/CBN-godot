#pragma once
// Helpers for the Godot UI (CBN option GODOT_UI), CBN side: patched CBN files use them to publish views
// (cbn_bridge::set_view). Implemented in cbn_ui_data.cpp. Game thread only.

#include <string>

#include "color.h"

class JsonOut;
class input_context;
namespace catacurses
{
class window;
} // namespace catacurses

/// The GODOT_UI option: Godot draws the HUD, loading screen and menus over CBN's own UI.
auto cbn_godot_ui() -> bool;

/// CBN color-tagged text (<color_red>..</color>) as Godot RichTextLabel BBCode; base is the untagged color.
auto cbn_bbcode( const std::string &text, const nc_color &base = c_light_gray ) -> std::string;

/// "#rrggbb" of a curses color with the game's palette.
auto cbn_color_hex( const nc_color &c ) -> std::string;

/// Writes "rect": [x, y, w, h] of a curses window, "screen": [w, h] of CBN's frame and "cell": [w, h] of a
/// terminal cell, in pixels, so Godot can place a popup where CBN draws it.
void cbn_json_rect( JsonOut &jo, const catacurses::window &w );

/// Mouse over the Godot UI: registers hover (MOUSE_MOVE), click (SELECT) and the wheel (SCROLL_UP/DOWN) when
/// GODOT_UI is on. Implemented in godot_sdl.cpp, like the two below.
void cbn_register_mouse( input_context &ctxt );

/// The Godot UI element under the mouse ("row:3", "tab:1"...; ui/view.gd hit()) for the input CBN just
/// handled, if action is a hover or a click; else "".
auto cbn_mouse_target( const std::string &action ) -> std::string;

/// N of a "prefix:N" target, or -1.
auto cbn_target_index( const std::string &target, const std::string &prefix ) -> int;
