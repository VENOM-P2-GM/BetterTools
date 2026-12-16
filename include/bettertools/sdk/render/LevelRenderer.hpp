#pragma once

#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/SafeRead.hpp>
#include <bettertools/sdk/render/ChunkMesh.hpp>
#include <bettertools/sdk/render/LevelRendererPlayer.hpp>
#include <array>
#include <cstddef>
#include <cstdint>

namespace bettertools::sdk {

class LevelRenderer {
public:
    void* renderChunkCoordinatorTable() {
        std::uintptr_t address = 0;
        if (!checkedAddress(this, offsets::LevelRenderer::mRenderChunkCoordinators, address)) return nullptr;
        return reinterpret_cast<void*>(address);
    }

    LevelRendererPlayer* playerRenderer() {
        std::uintptr_t address = 0;
        LevelRendererPlayer* result = nullptr;
        if (!checkedAddress(this, offsets::LevelRenderer::mLevelRendererPlayer, address)) return nullptr;
        return safeReadValue(reinterpret_cast<const void*>(address), result) ? result : nullptr;
    }

    template <class Fn>
    bool forEachChunkCoordinator(Fn&& visit) {
        constexpr auto maxNodes = offsets::RenderChunkCoordinator::MaxNodes;
        static_assert(maxNodes > 0);
        std::array<std::uintptr_t, maxNodes> seen{};
        std::uintptr_t firstNodeAddress = 0;
        constexpr std::size_t firstNodeOffset =
            offsets::LevelRenderer::mRenderChunkCoordinators + offsets::HashTable::mFirstNode;
        if (!checkedAddress(this, firstNodeOffset, firstNodeAddress)) return false;

        void* node = nullptr;
        if (!safeReadValue(reinterpret_cast<const void*>(firstNodeAddress), node)) return false;

        bool visited = false;
        for (std::size_t count = 0; node && count < maxNodes; ++count) {
            const auto nodeAddress = reinterpret_cast<std::uintptr_t>(node);
            bool repeatedNode = nodeAddress == 0;
            for (std::size_t previous = 0; !repeatedNode && previous < count; ++previous) {
                repeatedNode = seen[previous] == nodeAddress;
            }
            if (repeatedNode) break;
            seen[count] = nodeAddress;

            std::uintptr_t nextAddress = 0;
            std::uintptr_t coordinatorAddress = 0;
            if (!checkedAddress(node, offsets::HashNode::mNext, nextAddress) ||
                !checkedAddress(node, offsets::HashNode::mValuePointer, coordinatorAddress)) {
                break;
            }

            void* next = nullptr;
            RenderChunkCoordinator* coordinator = nullptr;
            if (!safeReadValue(reinterpret_cast<const void*>(nextAddress), next) ||
                !safeReadValue(reinterpret_cast<const void*>(coordinatorAddress), coordinator)) {
                break;
            }

            int dimensionId = -1;
            if (coordinator && coordinator->tryDimensionId(dimensionId)) {
                visit(*coordinator);
                visited = true;
            }
            node = next;
        }
        return visited;
    }
};

} // namespace bettertools::sdk
