#pragma once

#include <atomic>
#include <memory>

#include <godot_cpp/classes/node.hpp>
#include <godot_cpp/variant/dictionary.hpp>

namespace godot
{

/// GDScript access to the running game. Requests run on the game thread; answers come back as signals.
class CbnGame : public Node
{
        GDCLASS( CbnGame, Node )

    public:
        void request_player_info();
        void request_ui_state();
        Dictionary get_view( int64_t known_seq ) const;

        void set_max_messages( int v ) { max_messages = v; }
        int get_max_messages() const { return max_messages; }

    protected:
        static void _bind_methods();

    private:
        int max_messages = 100;
        // One ui_state request at a time: polls during a long turn would otherwise pile up.
        std::shared_ptr<std::atomic<bool>> ui_pending = std::make_shared<std::atomic<bool>>( false );
};

} // namespace godot
