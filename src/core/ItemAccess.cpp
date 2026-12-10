#include "ItemAccess.hpp"

#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <algorithm>

#include <array>

namespace bettertools::core {

short itemStackMaxDamage(const void* stack) {
    const auto address = memory::resolve(memory::SignatureId::ItemGetMaxDamage);
    return stack && address ? reinterpret_cast<short (*)(const void*)>(address)(stack) : 0;
}

unsigned int itemAnimationFrame(void* item, void* player, void* stack) {
    if (!item || !player || !stack) return 0;
    using Id = memory::SignatureId;
    using Frame = unsigned int (*)(void*, void*, int, void*, int);
    struct Animation {
        Id type;
        Id frame;
    };
    constexpr std::array animations{
        Animation{Id::CompassItemType, Id::CompassItemAnimationFrame},
        Animation{Id::CompassLinkedItemType, Id::CompassItemAnimationFrame},
        Animation{Id::CompassRecoveryItemType, Id::CompassItemAnimationFrame},
        Animation{Id::RenderedVariantItemType, Id::RenderedVariantItemAnimationFrame},
        Animation{Id::RenderedVariantAlternateItemType, Id::RenderedVariantItemAnimationFrame},
        Animation{Id::TimeVariantItemType, Id::TimeVariantItemAnimationFrame},
        Animation{Id::AnimatedVariantItemType, Id::AnimatedVariantItemAnimationFrame},
        Animation{Id::ChargedVariantItemType, Id::ChargedVariantItemAnimationFrame},
        Animation{Id::BlockVariantItemType, Id::BlockVariantItemAnimationFrame},
        Animation{Id::StateVariantItemType, Id::StateVariantItemAnimationFrame},
    };
    const auto type = sdk::field<std::uintptr_t>(item, 0);
    if (!type) return 0;
    for (const auto& animation : animations) {
        if (sdk::resolveArm64Address(memory::resolve(animation.type)) != type) continue;
        const auto address = memory::resolve(animation.frame);
        return address ? reinterpret_cast<Frame>(address)(item, player, 0, stack, 1) : 0;
    }
    return 0;
}

}

namespace {
struct NbtTreeKey {
    const char* data;
    std::size_t len;
};

using NbtTreeFindFn = void* (*)(void*, const NbtTreeKey*);
}

int bettertools::core::itemStackDamage(void* stack) {
    const auto nbtTreeFind = reinterpret_cast<NbtTreeFindFn>(
        memory::resolve(memory::SignatureId::NbtTreeFind));
    if (!stack || !nbtTreeFind) return 0;

    auto* stackBytes = reinterpret_cast<std::byte*>(stack);
    void* compound = *reinterpret_cast<void**>(
        stackBytes + bettertools::sdk::offsets::ShulkerPreview::ItemStackBaseUserData);
    if (!compound) return 0;

    NbtTreeKey key{"Damage", 6};
    auto* compoundBytes = reinterpret_cast<std::byte*>(compound);
    void* treeRoot = compoundBytes + bettertools::sdk::offsets::ShulkerPreview::CompoundTagTreeRoot;
    void* treeEnd = compoundBytes + bettertools::sdk::offsets::ShulkerPreview::CompoundTagTreeEnd;
    void* node = nbtTreeFind(treeRoot, &key);
    if (!node || node == treeEnd) return 0;

    auto* nodeBytes = reinterpret_cast<std::byte*>(node);
    const auto type = *reinterpret_cast<const std::uint32_t*>(
        nodeBytes + bettertools::sdk::offsets::ShulkerPreview::NbtNodeType);
    if (type != 3) return 0;

    const auto damage = *reinterpret_cast<const std::int32_t*>(
        nodeBytes + bettertools::sdk::offsets::ShulkerPreview::NbtNodeNumericValue);
    return std::max(0, static_cast<int>(damage));
}
