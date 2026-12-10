#pragma once

#include <bettertools/events/Event.hpp>

namespace bettertools::events {

struct FrameEvent {
    static constexpr EventType type = EventType::Frame;
};

}
