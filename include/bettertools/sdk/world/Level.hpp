#pragma once

#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/world/HitResult.hpp>

namespace bettertools::sdk {

class Level {
public:
    void* actorManager() const { return field<void*>(this, offsets::Level::mActorManager); }

    HitResult* storedHitResult() {
        auto* wrapper = field<void*>(this, offsets::Level::mHitResultWrapper);
        if (!wrapper) return nullptr;
        return reinterpret_cast<HitResult*>(reinterpret_cast<std::uintptr_t>(wrapper) + offsets::HitResultWrapper::mHitResult);
    }

    const HitResult* storedHitResult() const {
        auto* wrapper = field<const void*>(this, offsets::Level::mHitResultWrapper);
        if (!wrapper) return nullptr;
        return reinterpret_cast<const HitResult*>(reinterpret_cast<std::uintptr_t>(wrapper) + offsets::HitResultWrapper::mHitResult);
    }
};

}
