#pragma once

namespace bettertools::sdk { class Actor; }
namespace bettertools::core::hitfeedback {
// Callbacks run on the local-player tick and must not retain the actor pointer
// for dereferencing outside that tick.
using Callback = void (*)(sdk::Actor*);
using Active = bool (*)();
void subscribe(Callback callback, Active active);
}
