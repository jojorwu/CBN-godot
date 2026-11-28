#pragma once
// Force-included into every CBN source (and godot_sdl.cpp). These replacements route input and idle
// waits to Godot and record every draw call so Godot draws the screen on the GPU. SDL's software
// renderer (hidden offscreen window) only renders into the small offscreen targets CBN reads back
// on the CPU; the window and display_buffer are drawn by Godot alone. Implemented in godot_sdl.cpp.
#include <SDL3/SDL.h>

auto cbn_sdl_poll_event( SDL_Event *ev ) -> bool;           // Godot input first, then real SDL events
void cbn_sdl_delay( Uint32 ms );                            // idle wait: serves cbn_bridge::post_call
auto cbn_sdl_render_present( SDL_Renderer *r ) -> bool;     // hands the recorded draws to Godot
auto cbn_sdl_get_mouse_state( float *x, float *y ) -> SDL_MouseButtonFlags;
// Gamepad comes from Godot: one fake joystick if Godot saw a joypad, its hat is Godot's d-pad.
auto cbn_sdl_get_joysticks( int *count ) -> SDL_JoystickID *;
auto cbn_sdl_open_joystick( SDL_JoystickID id ) -> SDL_Joystick *;
void cbn_sdl_close_joystick( SDL_Joystick *j );
auto cbn_sdl_get_joystick_hat( SDL_Joystick *j, int hat ) -> Uint8;
// The cursor is Godot's.
auto cbn_sdl_hide_cursor() -> bool;
auto cbn_sdl_show_cursor() -> bool;
auto cbn_sdl_cursor_visible() -> bool;

// Draw recording: each records a command for the current render target, then calls the real SDL
// function unless the target is the window or display_buffer.
auto cbn_sdl_render_texture( SDL_Renderer *r, SDL_Texture *t, const SDL_FRect *src,
                             const SDL_FRect *dst ) -> bool;
auto cbn_sdl_render_texture_rotated( SDL_Renderer *r, SDL_Texture *t, const SDL_FRect *src,
                                     const SDL_FRect *dst, double angle, const SDL_FPoint *center, SDL_FlipMode flip ) -> bool;
auto cbn_sdl_render_fill_rect( SDL_Renderer *r, const SDL_FRect *rect ) -> bool;
auto cbn_sdl_render_rect( SDL_Renderer *r, const SDL_FRect *rect ) -> bool;
auto cbn_sdl_render_point( SDL_Renderer *r, float x, float y ) -> bool;
auto cbn_sdl_render_clear( SDL_Renderer *r ) -> bool;
// Window/display_buffer pixels come from Godot's screen viewport (SDL never drew them).
auto cbn_sdl_render_read_pixels( SDL_Renderer *r, const SDL_Rect *rect ) -> SDL_Surface *;
// Texture content tracking: Godot's copy of a texture is refreshed after these.
auto cbn_sdl_create_texture_from_surface( SDL_Renderer *r, SDL_Surface *s ) -> SDL_Texture *;
auto cbn_sdl_update_texture( SDL_Texture *t, const SDL_Rect *rect, const void *pixels, int pitch ) -> bool;
void cbn_sdl_unlock_texture( SDL_Texture *t );
void cbn_sdl_destroy_texture( SDL_Texture *t );

#define SDL_PollEvent cbn_sdl_poll_event
#define SDL_Delay cbn_sdl_delay
#define SDL_RenderPresent cbn_sdl_render_present
#define SDL_GetMouseState cbn_sdl_get_mouse_state
#define SDL_GetJoysticks cbn_sdl_get_joysticks
#define SDL_OpenJoystick cbn_sdl_open_joystick
#define SDL_CloseJoystick cbn_sdl_close_joystick
#define SDL_GetJoystickHat cbn_sdl_get_joystick_hat
#define SDL_HideCursor cbn_sdl_hide_cursor
#define SDL_ShowCursor cbn_sdl_show_cursor
#define SDL_CursorVisible cbn_sdl_cursor_visible
#define SDL_RenderTexture cbn_sdl_render_texture
#define SDL_RenderTextureRotated cbn_sdl_render_texture_rotated
#define SDL_RenderFillRect cbn_sdl_render_fill_rect
#define SDL_RenderRect cbn_sdl_render_rect
#define SDL_RenderPoint cbn_sdl_render_point
#define SDL_RenderClear cbn_sdl_render_clear
#define SDL_RenderReadPixels cbn_sdl_render_read_pixels
#define SDL_UpdateTexture cbn_sdl_update_texture
#define SDL_UnlockTexture cbn_sdl_unlock_texture
#define SDL_DestroyTexture cbn_sdl_destroy_texture
#define SDL_CreateTextureFromSurface cbn_sdl_create_texture_from_surface
// GPU renderers are pointless on a hidden window; Godot does the real drawing.
#define SDL_CreateRenderer( window, name ) SDL_CreateRenderer( window, "software" )
