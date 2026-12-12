#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>

// Input policy only. The caller owns synchronization, persistence, and sending.
// No Minecraft objects or version-specific layouts are accessed here.
namespace bettertools::commentkey {
inline constexpr std::size_t SlotCount = 8;
inline constexpr int MaxKeyCode = 511;

struct Slot {
    bool enabled = false;
    int key = 0; // zero means unbound
    std::string text;
};

struct KeyResult {
    bool consumed = false;
    std::optional<std::string> message;
};

class InputPolicy {
public:
    using Clock = std::chrono::steady_clock;
    std::array<Slot, SlotCount> slots{};
    std::chrono::milliseconds cooldown{300};

    KeyResult keyEvent(int key, bool down, bool active, bool blocked, Clock::time_point now) {
        if (key <= 0 || key > MaxKeyCode) return {};
        auto& held = mHeld[static_cast<std::size_t>(key)];
        if (!down) {
            held = false;
            return {};
        }
        if (held) return {};
        held = true;
        if (!active || blocked) return {};

        for (const auto& slot : slots) {
            if (!slot.enabled || slot.key != key || slot.text.empty()) continue;
            if (mLastSend && now - *mLastSend < cooldown) return {true, std::nullopt};
            mLastSend = now;
            return {true, slot.text};
        }
        return {};
    }

    std::optional<std::string> button(std::size_t index, bool active) const {
        if (!active || index >= slots.size()) return std::nullopt;
        const auto& slot = slots[index];
        if (!slot.enabled || slot.text.empty()) return std::nullopt;
        return slot.text;
    }

    // Call on focus loss or when an input system cannot deliver key-up events.
    void clearHeldKeys() { mHeld.fill(false); }

private:
    std::array<bool, MaxKeyCode + 1> mHeld{};
    std::optional<Clock::time_point> mLastSend;
};
} // namespace bettertools::commentkey
