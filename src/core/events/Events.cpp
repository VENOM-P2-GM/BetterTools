#include <bettertools/events/EventBus.hpp>

namespace bettertools::events {

EventBus& bus() {
    static EventBus instance;
    return instance;
}

}
