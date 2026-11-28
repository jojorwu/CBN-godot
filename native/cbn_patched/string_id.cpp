// cbn-gotod: patched copy of Cataclysm-BN 0.13.0 src/string_id.cpp, built instead of it (native/CMakeLists.txt).
// Changes are marked "cbn-gotod:"; the CBN checkout stays unmodified.
// cbn-gotod: interning is thread-safe, so data checks can run on the thread pool. The map is guarded by
// a shared_mutex (lookups of known ids take the shared lock); the id -> string table is chunked and never
// moves, so get_interned_string() reads it without a lock.
#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <stdexcept>
#include <unordered_map>
#include "string_id.h"

namespace
{
using InternMapType = std::unordered_map<std::string, int>;

constexpr int chunk_bits = 12;
constexpr int chunk_size = 1 << chunk_bits;
constexpr int max_chunks = 1 << 12; // 16M ids
using Chunk = std::array<const std::string *, chunk_size>;

struct intern_table {
    std::shared_mutex mtx;
    InternMapType map;
    int count = 0; // guarded by mtx
    std::array<std::atomic<Chunk *>, max_chunks> chunks{};
};
} // namespace

inline static intern_table &get_table()
{
    static intern_table table{};
    return table;
}

template<typename S>
inline static int universal_string_id_intern( S &&s )
{
    auto &t = get_table();
    {
        std::shared_lock lock( t.mtx );
        if( const auto it = t.map.find( s ); it != t.map.end() ) {
            return it->second;
        }
    }
    std::unique_lock lock( t.mtx );
    if( t.count >= chunk_size * max_chunks && !t.map.contains( s ) ) {
        throw std::length_error( "string_id: too many interned strings" );
    }
    const auto &pair = t.map.emplace( std::forward<S>( s ), t.count );
    if( pair.second ) { // inserted
        const int id = t.count++;
        auto &slot = t.chunks.at( id >> chunk_bits );
        Chunk *chunk = slot.load( std::memory_order_relaxed );
        if( !chunk ) {
            chunk = new Chunk{}; // never freed, like the static map
            slot.store( chunk, std::memory_order_release );
        }
        ( *chunk )[id & ( chunk_size - 1 )] = &pair.first->first;
    }
    return pair.first->second;
}

int string_identity_static::string_id_intern( const std::string &s )
{
    return universal_string_id_intern( s );
}

int string_identity_static::string_id_intern( std::string &s )
{
    return universal_string_id_intern( s );
}

int string_identity_static::string_id_intern( std::string &&s )
{
    return universal_string_id_intern( std::move( s ) );
}

const std::string &string_identity_static::get_interned_string( int id )
{
    // the thread that got `id` saw its entry written (same lock, or the hand-over of the id)
    const Chunk *chunk = get_table().chunks[id >> chunk_bits].load( std::memory_order_acquire );
    return *( *chunk )[id & ( chunk_size - 1 )];
}

int string_identity_static::empty_interned_string()
{
    static int empty_string_id = string_id_intern( "" );
    return empty_string_id;
}
