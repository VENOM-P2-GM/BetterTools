#include "HitFeedback.hpp"
#include "sdk/world/NearbyActors.hpp"
#include <bettertools/events/EventBus.hpp>
#include <bettertools/sdk/world/Actor.hpp>
#include <algorithm>
#include <mutex>
#include <vector>

namespace bettertools::core::hitfeedback {
namespace {
struct Listener { Callback callback; Active active; };
struct Pending { sdk::Actor* actor; sdk::Level* level; int lastHurt; int ticks = 8; };
std::vector<Listener> listeners;
std::vector<Pending> pending;
std::mutex mutex;

void attack(events::AttackEvent& event) {
    if (!event.target || event.cancelled() || !std::ranges::any_of(listeners, [](const auto& x) { return x.active(); })) return;
    auto* target = event.target;
    std::lock_guard lock(mutex);
    const Pending hit{target, target->level(), target->hurtTime()};
    const auto match = std::ranges::find(pending, target, &Pending::actor);
    if (match != pending.end()) *match = hit;
    else if (pending.size() < 16) pending.push_back(hit);
}

void tick(events::LocalPlayerTickEvent& event) {
    std::vector<sdk::Actor*> confirmed;
    {
        std::lock_guard lock(mutex);
        if (pending.empty()) return;
        if (!event.player || !std::ranges::any_of(listeners, [](const auto& x) { return x.active(); })) {
            pending.clear();
            return;
        }
        // Only inspect actors freshly found in the current world; a pointer
        // saved by AttackEvent is not safe to dereference on a later tick.
        sdk::NearbyActors nearby(event.player, {16, 16, 16}, 1);
        std::erase_if(pending, [&](Pending& hit) {
            if (hit.level != event.player->level()) return true;
            const auto found = std::ranges::find(nearby.entries(), hit.actor, &sdk::DistanceSortedActor::actor);
            if (found == nearby.entries().end()) return true;
            const int hurt = found->actor->hurtTime();
            if (hurt > hit.lastHurt) {
                confirmed.push_back(found->actor);
                return true;
            }
            hit.lastHurt = hurt;
            return --hit.ticks == 0;
        });
    }
    for (auto* actor : confirmed) for (const auto& listener : listeners) {
        if (listener.active()) listener.callback(actor);
    }
}
}

void subscribe(Callback callback, Active active) {
    if (listeners.empty()) {
        sdk::NearbyActors::initialize();
        events::bus().subscribe<events::AttackEvent>(attack);
        events::bus().subscribe<events::LocalPlayerTickEvent>(tick);
    }
    listeners.push_back({callback, active});
}
}
