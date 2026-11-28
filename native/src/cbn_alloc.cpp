// Global operator new/delete -> mimalloc for everything linked into cbn_godot.dll (CBN, Lua's C++
// side, the bridge). The static CRT's malloc stays as is: SDL and C code keep using it.
// Godot objects are unaffected (godot-cpp allocates through Godot's memalloc).
#include <mimalloc-new-delete.h>
