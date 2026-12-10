#pragma once

#include <bettertools/Api.hpp>
#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/Functions.hpp>
#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/render/LevelRenderer.hpp>
#include <bettertools/sdk/world/Actor.hpp>
#include <bettertools/sdk/world/BlockSource.hpp>

namespace bettertools::sdk {

class ClientInstance {
public:
    static ClientInstance* current() {
        const auto* runtime = api::find();
        return api::compatible(runtime) && runtime->clientInstance ? runtime->clientInstance() : nullptr;
    }

    BlockSource* region() { const auto target = function<BlockSource* (*)(ClientInstance*)>(memory::SignatureId::ClientInstanceGetRegion); return target ? target(this) : nullptr; }
    void* minecraftGame() { const auto target = function<void* (*)(ClientInstance*)>(memory::SignatureId::ClientInstanceGetMinecraftGame); return target ? target(this) : nullptr; }
    LevelRenderer* levelRenderer() { return field<LevelRenderer*>(this, offsets::ClientInstance::mLevelRenderer); }

    Player* localPlayer(const api::ApiV1* runtime = nullptr) {
        using Function = Player*(*)(ClientInstance*);
        auto target = function<Function>(memory::SignatureId::ClientInstanceGetLocalPlayer, runtime);
        return target ? target(this) : nullptr;
    }

    void* packetSender(const api::ApiV1* runtime = nullptr) {
        using Function = void*(*)(ClientInstance*);
        auto target = function<Function>(memory::SignatureId::ClientInstanceGetPacketSender, runtime);
        return target ? target(this) : nullptr;
    }
};

}
