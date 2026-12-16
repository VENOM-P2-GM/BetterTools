#pragma once

#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/SafeRead.hpp>
#include <bettertools/sdk/Types.hpp>
#include <bettertools/sdk/offsets/Render.hpp>
#include <bettertools/sdk/world/BlockSource.hpp>
#include <array>
#include <cstddef>
#include <cstring>
#include <span>
#include <vector>

namespace bettertools::sdk {

class MeshData {
public:
    std::span<const Vec3> positions() const {
        return field<std::vector<Vec3>>(this, offsets::MeshData::mPositions);
    }

    std::span<Vec3> mutablePositions() {
        return field<std::vector<Vec3>>(this, offsets::MeshData::mPositions);
    }

    std::span<std::uint32_t> colors() {
        return field<std::vector<std::uint32_t>>(this, offsets::MeshData::mColors);
    }

    std::span<Vec2> textureUVs() {
        return field<std::vector<Vec2>>(this, offsets::MeshData::mTextureUVs);
    }
};

class Tessellator {
public:
    MeshData& meshData() {
        auto* base = reinterpret_cast<std::byte*>(this);
        return *reinterpret_cast<MeshData*>(base + offsets::Tessellator::mMeshData);
    }
};

class RenderChunkBuilder {
public:
    BlockSource* region() const {
        const auto* blockTessellator = field<const void*>(this, offsets::RenderChunkBuilder::mBlockTessellator);
        return blockTessellator
            ? field<BlockSource*>(blockTessellator, offsets::BlockTessellator::mRegion)
            : nullptr;
    }

    Tessellator* tessellator() const {
        return field<Tessellator*>(this, offsets::RenderChunkBuilder::mTessellator);
    }
};

class RenderChunkGeometry {
public:
    BlockPos position() const { return field<BlockPos>(this, offsets::RenderChunkGeometry::mPosition); }
};

class RenderChunkCoordinator {
public:
    bool tryDimensionId(int& result) const noexcept {
        constexpr std::size_t readablePrefix = offsets::RenderChunkCoordinator::mDimensionId + sizeof(int);
        std::array<std::byte, readablePrefix> bytes{};
        if (!safeReadMemory(this, bytes.data(), bytes.size())) return false;
        int value = -1;
        std::memcpy(&value, bytes.data() + offsets::RenderChunkCoordinator::mDimensionId, sizeof(value));
        result = value;
        return true;
    }

    int dimensionId() const noexcept {
        int result = -1;
        tryDimensionId(result);
        return result;
    }
};

}
