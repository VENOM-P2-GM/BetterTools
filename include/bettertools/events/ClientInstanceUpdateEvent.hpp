#pragma once

#include <bettertools/events/Event.hpp>

namespace bettertools::sdk { class ClientInstance; }

namespace bettertools::events {

struct ClientInstanceUpdateEvent {
    static constexpr EventType type = EventType::ClientInstanceUpdate;
    sdk::ClientInstance* clientInstance;
};

}
