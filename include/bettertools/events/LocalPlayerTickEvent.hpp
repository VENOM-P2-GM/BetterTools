#pragma once

#include <bettertools/events/Event.hpp>

namespace bettertools::sdk { class Player; }

namespace bettertools::events {

struct LocalPlayerTickEvent {
    static constexpr EventType type = EventType::LocalPlayerTick;
    sdk::Player* player;
};

}
