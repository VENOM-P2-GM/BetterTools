#include "modules/misc/commentkey_logic.hpp"

#include <cassert>
#include <chrono>

using namespace bettertools::commentkey;
using namespace std::chrono_literals;

int main() {
    InputPolicy input;
    const auto t = InputPolicy::Clock::time_point{};
    input.slots[0] = {true, 30, "hello"};
    input.slots[1] = {true, 31, "good game"};

    auto first = input.keyEvent(30, true, true, false, t);
    assert(first.consumed && first.message == "hello");
    assert(!input.keyEvent(30, true, true, false, t + 1ms).consumed);
    input.keyEvent(30, false, false, false, t + 2ms);
    auto early = input.keyEvent(30, true, true, false, t + 100ms);
    assert(early.consumed && !early.message);
    input.keyEvent(30, false, true, false, t + 101ms);
    assert(input.keyEvent(31, true, true, false, t + 300ms).message == "good game");
    input.keyEvent(31, false, true, false, t + 301ms);
    assert(!input.keyEvent(31, true, true, true, t + 1s).consumed);
    assert(!input.keyEvent(31, true, true, false, t + 2s).message);
    input.keyEvent(31, false, true, false, t + 2s);
    assert(input.keyEvent(31, true, true, false, t + 2s).message == "good game");
    assert(!input.keyEvent(-1, true, true, false, t).consumed);
    assert(!input.keyEvent(512, true, true, false, t).consumed);
    assert(!input.button(0, false));
    assert(input.button(0, true) == "hello");
    assert(!input.button(8, true));
    input.slots[0].text.clear();
    assert(!input.button(0, true));
    input.clearHeldKeys();
    return 0;
}
