#pragma once

#include <bettertools/sdk/Offsets.hpp>
#include <bettertools/sdk/Memory.hpp>
#include <array>
#include <cstddef>
#include <cstring>

namespace bettertools::core {

inline void* selectionBoxMaterial(void* playerRenderer) {
    if (!playerRenderer) return nullptr;
    auto* material = static_cast<std::byte*>(playerRenderer) + sdk::offsets::LevelRendererPlayer::mSelectionBoxMaterial;
    return sdk::field<void*>(material, 0) ? material : nullptr;
}

class ScopedShaderColor {
public:
    explicit ScopedShaderColor(void* screenContext) {
        if (!screenContext) return;
        mHolder = *reinterpret_cast<std::byte**>(static_cast<std::byte*>(screenContext) +
            bettertools::sdk::offsets::ScreenContext::mColorHolder);
        if (!mHolder) return;
        std::memcpy(mSaved.data(), mHolder, sizeof(mSaved));
        const std::array<float, 4> white{1.0f, 1.0f, 1.0f, 1.0f};
        std::memcpy(mHolder, white.data(), sizeof(white));
        markDirty();
    }

    ~ScopedShaderColor() {
        if (!mHolder) return;
        std::memcpy(mHolder, mSaved.data(), sizeof(mSaved));
        markDirty();
    }

    explicit operator bool() const { return mHolder != nullptr; }
    ScopedShaderColor(const ScopedShaderColor&) = delete;
    ScopedShaderColor& operator=(const ScopedShaderColor&) = delete;

private:
    void markDirty() {
        mHolder[bettertools::sdk::offsets::ShaderColor::mDirty] = std::byte{1};
    }

    std::byte* mHolder = nullptr;
    std::array<float, 4> mSaved{};
};

}
