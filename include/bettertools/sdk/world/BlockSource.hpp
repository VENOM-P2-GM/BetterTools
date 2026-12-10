#pragma once

#include <bettertools/sdk/Functions.hpp>
#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/Types.hpp>

namespace bettertools::sdk {

class LevelChunk;

class BlockSource {
public:
    int dimensionId() {
        const auto target = function<int (*)(BlockSource*)>(memory::SignatureId::BlockSourceGetDimensionId);
        return target ? target(this) : -1;
    }

    int minHeight() const { return field<std::int16_t>(this, offsets::BlockSource::mMinHeight); }
    int maxHeight() const { return field<std::int16_t>(this, offsets::BlockSource::mMaxHeight); }

    LevelChunk* chunk(const ChunkPos& position) {
        const auto target = function<LevelChunk* (*)(BlockSource*, const ChunkPos&)>(memory::SignatureId::BlockSourceGetChunk);
        return target ? target(this, position) : nullptr;
    }
};

}
