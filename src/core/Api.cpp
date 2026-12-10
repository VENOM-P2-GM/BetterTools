#include <bettertools/Api.hpp>
#include <bettertools/events/EventBus.hpp>
#include <bettertools/memory/Signatures.hpp>
#include "GameHooks.hpp"

namespace {
std::uintptr_t resolveSignature(std::uint16_t id) {
    if (id >= static_cast<std::uint16_t>(bettertools::memory::SignatureId::Count)) return 0;
    return bettertools::memory::resolve(static_cast<bettertools::memory::SignatureId>(id));
}

bettertools::sdk::ClientInstance* clientInstance() {
    return reinterpret_cast<bettertools::sdk::ClientInstance*>(bettertools::core::gamehooks::clientInstance());
}

std::uint64_t subscribe(bettertools::events::EventType type, bettertools::events::EventPriority priority, bettertools::api::EventCallback callback, void* userData) {
    if (!callback) return 0;
    return bettertools::events::bus().subscribeRaw(type, [type, callback, userData](void* payload) { callback(type, payload, userData); }, priority);
}

void unsubscribe(std::uint64_t subscription) {
    bettertools::events::bus().unsubscribe(subscription);
}

const bettertools::api::ApiV1 api{
    bettertools::api::AbiVersion,
    sizeof(bettertools::api::ApiV1),
    resolveSignature,
    clientInstance,
    subscribe,
    unsubscribe
};
}

extern "C" BETTERTOOLS_API const bettertools::api::ApiV1* BetterTools_GetApi(std::uint32_t version) {
    return version == bettertools::api::AbiVersion ? &api : nullptr;
}
