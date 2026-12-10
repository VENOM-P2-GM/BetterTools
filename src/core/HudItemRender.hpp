#pragma once

#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/render/HashedString.hpp>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace bettertools::core::huditem {

struct RectangleArea {
    float x0;
    float x1;
    float y0;
    float y1;
};

struct UiVec2 {
    float x;
    float y;
};

struct Color {
    float r;
    float g;
    float b;
    float a;
};

struct ClientTexture {
    std::byte storage[24]{};
};

struct BedrockTextureData {
    ClientTexture clientTexture;
};

enum class ResourceFileSystem : int {
    UserPackage = 0
};

class ResourceLocation {
public:
    ResourceFileSystem fileSystem;
    std::string path;
    std::uint64_t pathHash;
    std::uint64_t fullHash;

    explicit ResourceLocation(std::string_view value)
        : fileSystem(ResourceFileSystem::UserPackage),
          path(value),
          pathHash(computeHash(path)),
          fullHash(pathHash ^ static_cast<std::uint64_t>(fileSystem)) {}

private:
    static std::uint64_t computeHash(std::string_view value) {
        constexpr std::uint64_t offset = 1469598103934665603ULL;
        constexpr std::uint64_t prime = 1099511628211ULL;
        std::uint64_t hash = offset;
        for (unsigned char ch : value) hash = static_cast<std::uint64_t>(ch) ^ (prime * hash);
        return hash;
    }
};

class TexturePtr {
public:
    std::shared_ptr<const BedrockTextureData> clientTexture;
    std::shared_ptr<ResourceLocation> resourceLocation;

    const ClientTexture& getClientTexture() const {
        static const ClientTexture empty{};
        return clientTexture ? clientTexture->clientTexture : empty;
    }
};

using bettertools::sdk::HashedString;

inline void* getLocalPlayer(void* client) {
    const auto address = bettertools::memory::resolve(bettertools::memory::SignatureId::ClientInstanceGetLocalPlayer);
    if (!client || !address) return nullptr;
    return reinterpret_cast<void* (*)(void*)>(address)(client);
}

inline void* getMinecraftGame(void* client) {
    const auto address = bettertools::memory::resolve(bettertools::memory::SignatureId::ClientInstanceGetMinecraftGame);
    return client && address ? reinterpret_cast<void* (*)(void*)>(address)(client) : nullptr;
}

inline void* getStackItem(void* stack) {
    if (!stack) return nullptr;
    void* counter = *reinterpret_cast<void**>(reinterpret_cast<std::byte*>(stack) + bettertools::sdk::offsets::ShulkerPreview::ItemStackBaseItem);
    if (!counter) return nullptr;
    return *reinterpret_cast<void**>(reinterpret_cast<std::byte*>(counter) + bettertools::sdk::offsets::ShulkerPreview::SharedCounterPointer);
}



inline RectangleArea getFullClippingRectangle(void* context) {
    RectangleArea result{};
    const auto address = bettertools::memory::resolve(bettertools::memory::SignatureId::MinecraftUIRenderContextGetFullClippingRectangle);
    if (!context || !address) return result;
    using Fn = RectangleArea (*)(void*);
    return reinterpret_cast<Fn>(address)(context);
}

inline TexturePtr getTexture(void* context, const ResourceLocation& location) {
    const auto address = bettertools::memory::resolve(bettertools::memory::SignatureId::MinecraftUIRenderContextGetTexture);
    if (!context || !address) return {};
    using Fn = TexturePtr (*)(void*, const ResourceLocation&, bool);
    return reinterpret_cast<Fn>(address)(context, location, false);
}

inline void drawImage(void* context, const ClientTexture& texture, const UiVec2& position, const UiVec2& size) {
    const auto address = bettertools::memory::resolve(bettertools::memory::SignatureId::MinecraftUIRenderContextDrawImage);
    if (!context || !address) return;
    using Fn = void (*)(void*, const ClientTexture&, const UiVec2&, const UiVec2&, const UiVec2&, const UiVec2&, bool);
    static constexpr UiVec2 uv{0.0f, 0.0f};
    static constexpr UiVec2 uvSize{1.0f, 1.0f};
    reinterpret_cast<Fn>(address)(
        context, texture, position, size, uv, uvSize, false);
}

inline void flushImages(void* context) {
    const auto address = bettertools::memory::resolve(bettertools::memory::SignatureId::MinecraftUIRenderContextFlushImages);
    if (!context || !address) return;
    using Fn = void (*)(void*, const Color&, float, const HashedString&);
    static const HashedString material("ui_flush");
    static constexpr Color color{1.0f, 1.0f, 1.0f, 1.0f};
    reinterpret_cast<Fn>(address)(context, color, 1.0f, material);
}

inline bool validRectangle(const RectangleArea& area) {
    return std::isfinite(area.x0) && std::isfinite(area.x1) && std::isfinite(area.y0) && std::isfinite(area.y1) &&
           area.x1 > area.x0 && area.y1 > area.y0;
}

inline void destroyBaseActorRenderContext(void* context) {
    const auto address = bettertools::memory::resolve(bettertools::memory::SignatureId::BaseActorRenderContextDtor);
    if (context && address) reinterpret_cast<void (*)(void*)>(address)(context);
}


} // namespace bettertools::core::huditem
