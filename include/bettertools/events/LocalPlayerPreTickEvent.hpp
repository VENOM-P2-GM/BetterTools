#pragma once

#include <bettertools/events/Event.hpp>

namespace bettertools::sdk { class Player; }

namespace bettertools::events {

struct LocalPlayerPreTickEvent {
    static constexpr EventType type = EventType::LocalPlayerPreTick;
    sdk::Player* player;
};

}
