cmake_minimum_required(VERSION 3.28)

# Static CRT everywhere: godot-cpp default, matches vcpkg x64-windows-static.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "")
set(VCPKG_TARGET_TRIPLET "x64-windows-static" CACHE STRING "")
# Tracy timeline profiler: CBN's own ZoneScoped marks (src/profile.h), all threads. Off by default:
# toggling it rebuilds every CBN file. Connect with the Tracy GUI while the game runs (on-demand).
option(CBN_TRACY "Build with the Tracy profiler client" OFF)
if(CBN_TRACY)
    list(APPEND VCPKG_MANIFEST_FEATURES tracy)
endif()

project(cbn_godot LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CBN_ROOT "D:/games/Cataclysm-BN-0.13.0" CACHE PATH "Cataclysm-BN source checkout")
set(CBN_SRC "${CBN_ROOT}/src")

# --- godot-cpp -------------------------------------------------------------
set(GODOTCPP_API_VERSION "4.7" CACHE STRING "")
set(GODOTCPP_TARGET "template_debug" CACHE STRING "")
set(GODOTCPP_DISABLE_EXCEPTIONS OFF CACHE BOOL "") # CBN relies on exceptions
add_subdirectory(godot-cpp)

find_package(ZLIB REQUIRED)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
# SDL is CPU-only here: surfaces, PNG loading and a software renderer for atlases. No window.
find_package(SDL3 CONFIG REQUIRED)
# Before SDL3_image: its own Findwebp module doesn't define WebP_FOUND, the vcpkg config does.
find_package(WebP CONFIG REQUIRED)
find_package(SDL3_image CONFIG REQUIRED)
find_package(SDL3_ttf CONFIG REQUIRED)
find_package(mimalloc CONFIG REQUIRED)

# --- CBN version.h (same generator the stock build uses) -------------------
find_package(Git QUIET)
execute_process(
    COMMAND ${CMAKE_COMMAND} -D SRC=${CBN_SRC}/version.h.in -D DST=${CBN_SRC}/version.h
            -D GIT_EXECUTABLE=${GIT_EXECUTABLE} -P ${CBN_SRC}/version.cmake
    WORKING_DIRECTORY ${CBN_ROOT})

# --- Lua (C compiled as C++, like src/lua/CMakeLists.txt) ------------------
file(GLOB LUA_SOURCES ${CBN_SRC}/lua/*.c)
set_source_files_properties(${LUA_SOURCES} PROPERTIES LANGUAGE CXX)
add_library(cbn_lua STATIC ${LUA_SOURCES})
target_include_directories(cbn_lua SYSTEM PUBLIC ${CBN_SRC}/lua)
target_compile_definitions(cbn_lua PUBLIC LUA_USE_WINDOWS)
target_compile_options(cbn_lua PRIVATE /w /TP)

# --- CBN engine: every src/*.cpp except the exe entry point and the WinAPI frontend
file(GLOB_RECURSE CBN_SOURCES CONFIGURE_DEPENDS ${CBN_SRC}/*.cpp)
list(FILTER CBN_SOURCES EXCLUDE REGEX "/src/(lua|sol|third-party)/")
# sdlsound.cpp (SDL_mixer) is replaced by src/cbn_sound.cpp, which plays through Godot.
list(REMOVE_ITEM CBN_SOURCES ${CBN_SRC}/main.cpp ${CBN_SRC}/wincurse.cpp ${CBN_SRC}/sdlsound.cpp)
# Patched copies of CBN files (load-time fixes), built instead of the originals; see their headers.
# cbn_patched/<dir>/x.cpp replaces src/<dir>/x.cpp and sees src/<dir> for its "local" includes.
file(GLOB_RECURSE CBN_PATCHED CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/cbn_patched/*.cpp)
foreach(f ${CBN_PATCHED})
    file(RELATIVE_PATH rel ${CMAKE_CURRENT_SOURCE_DIR}/cbn_patched ${f})
    list(REMOVE_ITEM CBN_SOURCES ${CBN_SRC}/${rel})
    get_filename_component(rel_dir ${rel} DIRECTORY)
    if(rel_dir)
        set_source_files_properties(${f} PROPERTIES INCLUDE_DIRECTORIES ${CBN_SRC}/${rel_dir})
    endif()
endforeach()
list(APPEND CBN_SOURCES ${CBN_PATCHED})
file(GLOB CBN_BINDINGS ${CBN_SRC}/catalua_bindings*.cpp)
set_source_files_properties(${CBN_BINDINGS} PROPERTIES COMPILE_OPTIONS "/Od;/Ob0")

add_library(cbn_engine STATIC ${CBN_SOURCES} src/godot_sdl.cpp src/cbn_sound.cpp src/cbn_ui_data.cpp src/cbn_profile.cpp)
target_include_directories(cbn_engine PUBLIC ${CBN_SRC} ${CBN_SRC}/third-party src)
target_include_directories(cbn_engine SYSTEM PUBLIC ${CBN_SRC}) # sol/ is included as <sol/sol.hpp>
target_compile_definitions(cbn_engine PUBLIC
    CMAKE LUA LOCALIZE TILES SDL_SOUND USE_VCPKG _SCL_SECURE_NO_WARNINGS _CRT_SECURE_NO_WARNINGS WIN32_LEAN_AND_MEAN)
# CBN renders unmodified on a hidden offscreen SDL window; the shim records its draws and hands
# I/O to Godot. Every file gets it so inline SDL calls in headers resolve the same everywhere (ODR).
target_compile_options(cbn_engine PRIVATE
    /FI${CMAKE_CURRENT_SOURCE_DIR}/src/sdl_godot_shim.h /MP /utf-8 /bigobj /permissive- /EHsc /W1 /wd4068 /wd4146 /wd4819 /Zc:inline)
target_link_libraries(cbn_engine PUBLIC cbn_lua ZLIB::ZLIB unofficial::sqlite3::sqlite3
    SDL3::SDL3-static SDL3_image::SDL3_image-static SDL3_ttf::SDL3_ttf-static
    gdi32 winmm imm32 ole32 oleaut32 version dbghelp shlwapi)
if(CBN_TRACY)
    find_package(Tracy CONFIG REQUIRED)
    target_link_libraries(cbn_engine PUBLIC Tracy::TracyClient)
    target_compile_definitions(cbn_engine PUBLIC USE_TRACY)
endif()

# --- GDExtension -----------------------------------------------------------
add_library(cbn_godot SHARED src/cbn_alloc.cpp src/register_types.cpp src/cbn_terminal.cpp src/cbn_game.cpp src/cbn_audio.cpp)
target_include_directories(cbn_godot PRIVATE src)
target_compile_options(cbn_godot PRIVATE /utf-8 /EHsc)
# mimalloc for C++ new/delete in this DLL (src/cbn_alloc.cpp): CBN loading and mapgen are allocation-bound.
target_link_libraries(cbn_godot PRIVATE godot-cpp cbn_engine mimalloc-static)
# PDB with function names (no /Zi needed): CBN's crash backtraces and src/cbn_profile.cpp resolve through it.
target_link_options(cbn_godot PRIVATE /DEBUG /OPT:REF /OPT:ICF)
set_target_properties(cbn_godot PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY_DEBUG ${CMAKE_SOURCE_DIR}/../bin
    RUNTIME_OUTPUT_DIRECTORY_RELEASE ${CMAKE_SOURCE_DIR}/../bin
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO ${CMAKE_SOURCE_DIR}/../bin
    OUTPUT_NAME cbn_godot)
