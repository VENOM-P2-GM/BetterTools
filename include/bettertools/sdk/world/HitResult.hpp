#pragma once

#include <bettertools/sdk/Memory.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/Types.hpp>

namespace bettertools::sdk {

class HitResult {
public:
    int type() const { return field<int>(this, offsets::HitResult::mType); }
    const Vec3& startPosition() const { return field<Vec3>(this, offsets::HitResult::mStartPos); }
    const Vec3& position() const { return field<Vec3>(this, offsets::HitResult::mPos); }
    const BlockPos& blockPosition() const { return field<BlockPos>(this, offsets::HitResult::mBlockPos); }
    int facing() const { return field<int>(this, offsets::HitResult::mFacing); }
};

}
