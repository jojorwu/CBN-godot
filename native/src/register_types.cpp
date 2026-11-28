#include <iostream>

#include <gdextension_interface.h>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/godot.hpp>

#include "cbn_bridge.h"
#include "cbn_game.h"
#include "cbn_terminal.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

using namespace godot;

namespace
{

void initialize( ModuleInitializationLevel level )
{
    if( level == MODULE_INITIALIZATION_LEVEL_SCENE ) {
        GDREGISTER_CLASS( CbnTerminal );
        GDREGISTER_CLASS( CbnGame );
    }
}

void uninitialize( ModuleInitializationLevel level )
{
    if( level != MODULE_INITIALIZATION_LEVEL_SCENE ) {
        return;
    }
    auto &st = cbn_bridge::get();
    auto status = 0;
    {
        const auto lock = std::lock_guard( st.mtx );
        if( !st.started ) {
            return; // editor, or the game never ran
        }
        status = st.exit_status; // what CbnTerminal passed to SceneTree::quit(); 0 if closed mid-game
    }
    // Godot is quitting. A normal process exit kills CBN's threads first, then CBN's static destructors
    // wait for them forever: the process stayed alive with no window. Stock CBN exit()s on window
    // close too (unsaved progress is lost there as well).
    std::cerr.flush(); // debug.log
    TerminateProcess( GetCurrentProcess(), static_cast<UINT>( status ) );
}

} // namespace

extern "C" GDExtensionBool GDE_EXPORT cbn_library_init( GDExtensionInterfaceGetProcAddress get_proc_address,
        GDExtensionClassLibraryPtr library, GDExtensionInitialization *init )
{
    GDExtensionBinding::InitObject init_obj( get_proc_address, library, init );
    init_obj.register_initializer( initialize );
    init_obj.register_terminator( uninitialize );
    init_obj.set_minimum_library_initialization_level( MODULE_INITIALIZATION_LEVEL_SCENE );
    return init_obj.init();
}
