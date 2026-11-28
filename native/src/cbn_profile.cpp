// Diagnostic sampling profiler for the game thread. Off unless the CBN_PROFILE environment variable is set.
// Every ~1 ms it suspends the game thread, unwinds its stack (x64 unwind data, no symbols needed) and counts
// each function; idle time (inside SDL_Delay) is skipped. Every 10 s it writes the busiest functions to
// <user_dir>/profile.txt. Needs bin/cbn_godot.pdb for names (linked with /DEBUG). CBN_PROFILE=game samples
// only while a game runs (from the first turn: no menus, no world loading).

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <vector>

#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>
#include <timeapi.h> // timeBeginPeriod (winmm)

namespace
{

std::atomic<bool> game_idle{ false };
std::atomic<bool> in_game{ false };
bool game_only = false; // CBN_PROFILE=game; set before the sampler starts
HANDLE game_handle = nullptr;
std::string report_path;

constexpr int max_depth = 48;

struct sample {
    int n = 0;
    DWORD64 pc[max_depth];
};

/// Walks the suspended thread's stack. No allocation: the thread may hold the heap lock.
void unwind( CONTEXT ctx, sample &out )
{
    out.n = 0;
    while( out.n < max_depth && ctx.Rip != 0 ) {
        out.pc[out.n++] = ctx.Rip;
        DWORD64 base = 0;
        auto *fn = RtlLookupFunctionEntry( ctx.Rip, &base, nullptr );
        if( fn == nullptr ) { // leaf function: return address is at [rsp]
            ctx.Rip = *reinterpret_cast<DWORD64 *>( ctx.Rsp );
            ctx.Rsp += 8;
            continue;
        }
        void *handler_data = nullptr;
        DWORD64 frame = 0;
        RtlVirtualUnwind( UNW_FLAG_NHANDLER, base, ctx.Rip, fn, &ctx, &handler_data, &frame, nullptr );
    }
}

auto name_of( DWORD64 addr, std::unordered_map<DWORD64, std::string> &cache ) -> const std::string &
{
    if( const auto it = cache.find( addr ); it != cache.end() ) {
        return it->second;
    }
    alignas( SYMBOL_INFO ) char buf[sizeof( SYMBOL_INFO ) + 512];
    auto *sym = reinterpret_cast<SYMBOL_INFO *>( buf );
    sym->SizeOfStruct = sizeof( SYMBOL_INFO );
    sym->MaxNameLen = 511;
    auto name = std::string();
    if( SymFromAddr( GetCurrentProcess(), addr, nullptr, sym ) ) {
        name = sym->Name;
    } else {
        char hex[32];
        std::snprintf( hex, sizeof( hex ), "0x%llx", static_cast<unsigned long long>( addr ) );
        name = hex;
    }
    return cache.emplace( addr, std::move( name ) ).first->second;
}

void write_report( const std::vector<sample> &samples, std::unordered_map<DWORD64, std::string> &names )
{
    auto self = std::unordered_map<std::string, int>();
    auto total = std::unordered_map<std::string, int>();
    for( const auto &s : samples ) {
        if( s.n == 0 ) {
            continue;
        }
        self[name_of( s.pc[0], names )]++;
        auto seen = std::vector<const std::string *>();
        for( int i = 0; i < s.n; i++ ) {
            const auto *n = &name_of( s.pc[i], names );
            if( std::find( seen.begin(), seen.end(), n ) == seen.end() ) { // recursion counts once
                seen.push_back( n );
                total[*n]++;
            }
        }
    }
    const auto top = []( const std::unordered_map<std::string, int> &m ) {
        auto v = std::vector<std::pair<std::string, int>>( m.begin(), m.end() );
        std::sort( v.begin(), v.end(), []( const auto & a, const auto & b ) {
            return a.second > b.second;
        } );
        v.resize( std::min<size_t>( v.size(), 80 ) );
        return v;
    };
    auto *f = std::fopen( report_path.c_str(), "w" );
    if( f == nullptr ) {
        return;
    }
    std::fprintf( f, "busy samples (~1 ms each): %zu\n\n== inclusive ==\n", samples.size() );
    for( const auto &[n, c] : top( total ) ) {
        std::fprintf( f, "%7d %5.1f%%  %s\n", c, 100.0 * c / samples.size(), n.c_str() );
    }
    std::fprintf( f, "\n== self ==\n" );
    for( const auto &[n, c] : top( self ) ) {
        std::fprintf( f, "%7d %5.1f%%  %s\n", c, 100.0 * c / samples.size(), n.c_str() );
    }
    std::fclose( f );
}

DWORD WINAPI sampler( LPVOID )
{
    SymSetOptions( SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS );
    SymInitialize( GetCurrentProcess(), nullptr, TRUE );
    timeBeginPeriod( 1 );
    auto samples = std::vector<sample>();
    samples.reserve( 1 << 16 );
    auto names = std::unordered_map<DWORD64, std::string>();
    auto last_report = GetTickCount64();
    while( true ) {
        Sleep( 1 );
        if( !game_idle.load() && ( !game_only || in_game.load() ) && SuspendThread( game_handle ) != DWORD( -1 ) ) {
            auto ctx = CONTEXT{};
            ctx.ContextFlags = CONTEXT_FULL;
            auto s = sample{};
            // Checked again while suspended: the thread may have gone idle since the check above.
            if( !game_idle.load() && GetThreadContext( game_handle, &ctx ) ) {
                unwind( ctx, s );
            }
            ResumeThread( game_handle );
            if( s.n > 0 ) {
                samples.push_back( s );
            }
        }
        if( GetTickCount64() - last_report > 10000 ) {
            last_report = GetTickCount64();
            write_report( samples, names );
        }
    }
}

} // namespace

/// Game thread. user_dir ends with a separator.
void cbn_profile_start( const std::string &user_dir )
{
    if( std::getenv( "CBN_PROFILE" ) == nullptr ) {
        return;
    }
    report_path = user_dir + "profile.txt";
    game_only = std::string( std::getenv( "CBN_PROFILE" ) ) == "game";
    DuplicateHandle( GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &game_handle,
                     THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0 );
    if( const auto h = CreateThread( nullptr, 0, sampler, nullptr, 0, nullptr ) ) {
        CloseHandle( h );
    }
}

void cbn_profile_idle( bool idle )
{
    game_idle.store( idle );
}

/// Game thread: a game started (true) or ended. Only CBN_PROFILE=game uses it.
void cbn_profile_in_game( bool playing )
{
    in_game.store( playing );
}
