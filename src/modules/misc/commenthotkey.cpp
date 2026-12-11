#include "commenthotkey.hpp"

#include "commenthotkey_text.hpp"
#include "overlay_button_style.hpp"

#include "../ModuleRegistry.hpp"
#include "core/GameHooks.hpp"

#include <bettertools/memory/Signatures.hpp>
#include <bettertools/sdk/Offsets.hpp>
#include <pl/Logger.hpp>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// Shared tag so every diagnostic line shows up under the launcher's Logcat
// Overlay filter "BetterTools".
pl::log::Logger& logger() {
    return pl::log::Logger::getOrCreate("BetterTools");
}

using SendToServerFn = void* (*)(void*, void*);
using GetPacketSenderFn = void* (*)(void*);
using GetLocalPlayerFn = void* (*)(void*);
using GetNameTagFn = std::string (*)(void*);
using CreatePacketFn = std::shared_ptr<void> (*)(int);

SendToServerFn g_sendToServer = nullptr;
GetPacketSenderFn g_getPacketSender = nullptr;
GetLocalPlayerFn g_getLocalPlayer = nullptr;
GetNameTagFn g_getNameTag = nullptr;
CreatePacketFn g_createPacket = nullptr;

bool resolvePacketFunctions() {
    if (!g_sendToServer) {
        g_sendToServer = reinterpret_cast<SendToServerFn>(
            bettertools::memory::resolve(
                bettertools::memory::SignatureId::LoopbackPacketSenderSendToServer));
    }
    if (!g_getPacketSender) {
        g_getPacketSender = reinterpret_cast<GetPacketSenderFn>(
            bettertools::memory::resolve(
                bettertools::memory::SignatureId::ClientInstanceGetPacketSender));
    }
    if (!g_getLocalPlayer) {
        g_getLocalPlayer = reinterpret_cast<GetLocalPlayerFn>(
            bettertools::memory::resolve(
                bettertools::memory::SignatureId::ClientInstanceGetLocalPlayer));
    }
    if (!g_getNameTag) {
        g_getNameTag = reinterpret_cast<GetNameTagFn>(
            bettertools::memory::resolve(
                bettertools::memory::SignatureId::ActorGetNameTag));
    }
    if (!g_createPacket) {
        g_createPacket = reinterpret_cast<CreatePacketFn>(
            bettertools::memory::resolve(
                bettertools::memory::SignatureId::MinecraftPacketsCreatePacket));
    }
    return g_sendToServer && g_getPacketSender && g_createPacket;
}

constexpr float kLauncherButtonBaseSize = 52.0f;

// Android key codes stay well below this. Bounding the held-key table keeps a
// malformed key event from triggering a huge allocation.
constexpr int kMaxTrackedKeyCode = 1024;

// Upper bound on queued messages so a burst of taps cannot grow the queue while
// the game thread is busy (world loading, paused, ...).
constexpr std::size_t kMaxPendingComments = 8;

// Stable per-slot button id. LeviLauncher derives an independent persisted HUD
// position from each id ("external_button:<id>"), so these must never change.
std::string commentButtonId(std::size_t index) {
    return "bettertools.CommentHotkey.Button" + std::to_string(index + 1);
}

// Same Minecraft-style square frame as the Zoom and Command Hotkey overlay
// buttons. The label stays visible so each button shows what it will send.
constexpr const char* commentButtonSvg = R"svg(<svg viewBox="0 0 64 64" xmlns="http://www.w3.org/2000/svg">
    <path fill="#C6C6C6" stroke="#373737" stroke-width="2" d="M2,2 L62,2 L62,62 L2,62 Z M4,4 L60,4 L60,60 L4,60 Z"/>
    <path fill="#8B8B8B" stroke="#5B5B5B" stroke-width="2" d="M6,6 L58,6 L58,58 L6,58 Z M8,8 L56,8 L56,56 L8,56 Z"/>
</svg>)svg";

constexpr const char* commentButtonActiveSvg = R"svg(<svg viewBox="0 0 64 64" xmlns="http://www.w3.org/2000/svg">
    <path fill="#C6C6C6" stroke="#373737" stroke-width="2" d="M2,2 L62,2 L62,62 L2,62 Z M4,4 L60,4 L60,60 L4,60 Z"/>
    <g transform="translate(32, 32) scale(0.85) translate(-32, -32)">
        <path fill="#8B8B8B" stroke="#5B5B5B" stroke-width="2" d="M6,6 L58,6 L58,58 L6,58 Z M8,8 L56,8 L56,56 L8,56 Z"/>
    </g>
</svg>)svg";

// Name tags may carry Bedrock formatting codes ("\xC2\xA7" + code). The chat
// packet carries plain text, so they are stripped before the name is used as
// the message author.
std::string stripFormatting(std::string value) {
    std::string result;
    result.reserve(value.size());
    for (std::size_t i = 0; i < value.size();) {
        if (i + 3 <= value.size() &&
            static_cast<unsigned char>(value[i]) == 0xC2u &&
            static_cast<unsigned char>(value[i + 1]) == 0xA7u) {
            i += 3;
            continue;
        }
        if (static_cast<unsigned char>(value[i]) == 0xA7u && i + 2 <= value.size()) {
            i += 2;
            continue;
        }
        result.push_back(value[i++]);
    }
    return result;
}

// Reads a libc++ std::string out of a game object without trusting it: the
// header is validated first, so an offset that changed between builds returns
// nothing instead of copying an arbitrary pointer.
bool readInlineString(const void* address, std::string& out) {
    unsigned char raw[24];
    std::memcpy(raw, address, sizeof(raw));

    const char* data = nullptr;
    std::size_t size = 0;
    if ((raw[16] & 1u) != 0) {
        std::uint64_t pointer = 0;
        std::uint64_t length = 0;
        std::memcpy(&pointer, raw, sizeof(pointer));
        std::memcpy(&length, raw + 8, sizeof(length));
        if (pointer == 0 || length == 0 || length > 64) return false;
        data = reinterpret_cast<const char*>(pointer);
        size = static_cast<std::size_t>(length);
    } else {
        size = static_cast<std::size_t>(raw[0] >> 1);
        if (size == 0 || size > 22) return false;
        data = reinterpret_cast<const char*>(raw + 1);
    }

    for (std::size_t i = 0; i < size; ++i) {
        if (static_cast<unsigned char>(data[i]) < 0x20u) return false;
    }
    out.assign(data, size);
    return true;
}

// The vanilla chat packet carries the sender's name; some servers validate it
// (or use it for their chat format) and drop clients that send an empty one.
std::string playerName(void* player) {
    if (!player) return {};

    // The name tag is the display name; it is empty for some local players.
    std::string name;
    if (g_getNameTag) name = stripFormatting(g_getNameTag(player));
    const char* source = name.empty() ? "" : "name tag";

    // Fall back to the player's own name field, used for the chat author.
    if (name.empty()) {
        std::string stored;
        const void* field = reinterpret_cast<const void*>(
            reinterpret_cast<std::uintptr_t>(player) +
            bettertools::sdk::offsets::Player::mName);
        if (readInlineString(field, stored)) {
            name = stripFormatting(std::move(stored));
            if (!name.empty()) source = "player name field";
        }
    }

    if (name.size() > 64) name.resize(64);
    logger().debug("CommentHotkey: author='{}' from {}", name,
                   source[0] ? source : "nowhere");
    return name;
}

void readColor(const nlohmann::json& value, std::uint32_t& out) {
    if (value.is_string()) {
        const std::string hex = value.get<std::string>();
        if (!hex.empty() && hex.front() == '#') {
            try {
                out = static_cast<std::uint32_t>(std::stoul(hex.substr(1), nullptr, 16)) &
                      0x00FFFFFFu;
            } catch (...) {
            }
        }
    } else if (value.is_number()) {
        out = static_cast<std::uint32_t>(value.get<std::uint64_t>()) & 0x00FFFFFFu;
    }
}

} // namespace

CommentHotkeyModule::CommentHotkeyModule()
    : Module("Comment Hotkey",
             "Send saved chat messages with a hotkey or an on-screen button.") {
    showInMenu = true;
    // Comments are launcher overlay buttons; the parent module has no draw
    // surface of its own in the HUD editor.
    hideInHudEditor = true;
    m_keyDown.assign(kMaxTrackedKeyCode + 1, false);
    // Constructor runs before the module is published to the registry, so no
    // other thread can observe the slots yet.
    applyDefaultCommentsLocked();
}

CommentHotkeyModule::~CommentHotkeyModule() {
    unregisterOverlayButtons();
}

void CommentHotkeyModule::onInit() {
    // Input hooks are installed once by Runtime; the launcher owns each
    // on-screen button and its independent HUD-editor position.
    syncOverlayButtons();
}

void CommentHotkeyModule::onDisable() {
    // Nothing queued while the module was on should leak into a later enable.
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pendingComments.clear();
}

void CommentHotkeyModule::onFrame() {
    // FrameEvent is published from the game's render thread, which is where
    // the network stack (and the packet factory) must be used. Button clicks
    // arrive on the launcher's UI thread, so they only queue the text here.
    std::vector<std::string> pending;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_pendingComments.empty()) return;
        pending.swap(m_pendingComments);
    }
    bool sendAsMe = false;
    bool useTextPacket = false;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        sendAsMe = m_sendAsMe;
        useTextPacket = m_useTextPacket;
    }
    for (const auto& text : pending) sendChatMessage(text, sendAsMe, useTextPacket);
}

void CommentHotkeyModule::queueComment(const std::string& text) {
    if (text.empty()) return;
    std::size_t pending = 0;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_pendingComments.size() >= kMaxPendingComments)
            m_pendingComments.erase(m_pendingComments.begin());
        m_pendingComments.push_back(text);
        pending = m_pendingComments.size();
    }
    logger().debug("CommentHotkey: queued {} byte(s), {} pending", text.size(), pending);
}

void CommentHotkeyModule::applyDefaultCommentsLocked() {
    m_comments.assign(MaxComments, Comment{});
    // Every slot exists from the start but is disabled: the menu exposes a
    // toggle per slot instead of Add/Remove actions.
    for (std::size_t i = 0; i < MaxComments; ++i) {
        m_comments[i].width = 64.0f;
        m_comments[i].height = 64.0f;
        m_comments[i].textColor = 0x373737;
    }
}

void CommentHotkeyModule::normalizeCommentsLocked() {
    for (auto& comment : m_comments) {
        if (!comment.enabled) continue;
        comment.text = bettertools::commenttext::normalize(comment.text);
        if (comment.key < 0) comment.key = 0;
        comment.width = std::clamp(comment.width, 40.0f, 600.0f);
        comment.height = std::clamp(comment.height, 24.0f, 160.0f);
        comment.textColor &= 0x00FFFFFFu;
    }
}

bool CommentHotkeyModule::onKeyEvent(int key, bool isDown) {
    if (key < 0 || key > kMaxTrackedKeyCode) return false;
    const auto code = static_cast<std::size_t>(key);

    std::string text;
    bool matched = false;

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!isDown) {
            m_keyDown[code] = false;
            return false;
        }

        // While the chat screen or a container is open every key belongs to
        // that screen, and a key that is already held is an auto-repeat.
        if (!enabled || ModuleRegistry::get().keybindBlocked() || m_keyDown[code]) {
            return false;
        }
        m_keyDown[code] = true;

        const auto now = std::chrono::steady_clock::now();
        const bool cooldownElapsed =
            now - m_lastSend >= std::chrono::milliseconds(m_cooldownMs);

        for (const auto& comment : m_comments) {
            if (!comment.enabled || comment.key <= 0 || comment.key != key ||
                comment.text.empty()) {
                continue;
            }
            matched = true;
            if (cooldownElapsed) {
                m_lastSend = now;
                text = comment.text;
            }
            break;
        }
    }

    // Queue outside the lock: the packet is built on the game thread in
    // onFrame(), never from the input callback itself.
    if (!text.empty()) queueComment(text);
    return matched;
}

void CommentHotkeyModule::sendComment(std::size_t index) {
    std::string text;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!enabled || index >= m_comments.size()) return;
        const auto& comment = m_comments[index];
        if (!comment.enabled || comment.text.empty()) return;
        text = comment.text;
    }
    // Called from the launcher UI thread when the overlay button is tapped.
    queueComment(text);
}

std::vector<CommentHotkeyModule::Comment> CommentHotkeyModule::comments() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_comments;
}

void CommentHotkeyModule::unregisterOverlayButtons() {
    for (std::size_t i = 0; i < MaxComments; ++i)
        pl::modmenu::unregisterButton(commentButtonId(i));
}

void CommentHotkeyModule::syncOverlayButtons() {
    std::vector<Comment> comments;
    float scale;
    float opacity;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        comments = m_comments;
        scale = m_buttonScale;
        opacity = m_buttonOpacity;
    }

    unregisterOverlayButtons();

    // The launcher hosts these buttons, so the opacity travels inside the
    // definition: it is baked into the SVG frame and the label colors.
    const std::string frame = overlaystyle::opacitySvg(commentButtonSvg, opacity);
    const std::string activeFrame = overlaystyle::opacitySvg(commentButtonActiveSvg, opacity);

    for (std::size_t i = 0; i < comments.size(); ++i) {
        const auto& comment = comments[i];
        // An enabled slot without text is still being edited: keep the menu
        // fields visible but do not put a dead button on the HUD.
        if (!comment.enabled || comment.text.empty()) continue;

        const std::string fallback = "Comment " + std::to_string(i + 1);
        const std::string label = bettertools::commenttext::label(comment.text, fallback);

        pl::modmenu::ButtonBuilder builder(commentButtonId(i), fallback);
        builder.moduleId(moduleId)
            .label(label)
            .behavior(pl::modmenu::ButtonBehavior::Click)
            .defaultVisible(true)
            // Same custom frame as Zoom and Command Hotkey: the SVG supplies
            // the frame while the button definition supplies the label.
            .stylePreset(pl::modmenu::ButtonStylePreset::Accent)
            .styleColors(0x00000001, 0x00000001, 0x00000001)
            .svgIcon(frame.c_str(), false)
            .activeSvgIcon(activeFrame.c_str())
            .textColor(overlaystyle::alphaColor(
                0xFF000000u | (comment.textColor & 0x00FFFFFFu), opacity))
            .activeTextColor(overlaystyle::alphaColor(0xFF1F1F1Fu, opacity))
            .sizeScale((comment.width / kLauncherButtonBaseSize) * scale,
                       (comment.height / kLauncherButtonBaseSize) * scale)
            .onEvent([this, i](std::string_view, pl::modmenu::ButtonEvent event, float) {
                if (event == pl::modmenu::ButtonEvent::Click) sendComment(i);
            });
        (void)builder.registerButton();
    }
}

void CommentHotkeyModule::loadConfig(const nlohmann::json& j) {
    // The menu calls this for every character typed into a comment. The native
    // button definitions are refreshed below so the launcher's overlay snapshot
    // picks up the new text; ExternalButtonRefresh then re-applies the label in
    // place (no hide/show), so typing does not flicker the overlay.
    std::vector<Comment> previousComments;
    float previousScale;
    float previousOpacity;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        previousComments = m_comments;
        previousScale = m_buttonScale;
        previousOpacity = m_buttonOpacity;
    }

    Module::loadConfig(j);

    float scale = m_buttonScale;
    if (j.contains("m_buttonScale") && j["m_buttonScale"].is_number())
        scale = std::clamp(j["m_buttonScale"].get<float>(), 0.5f, 2.0f);

    float opacity = m_buttonOpacity;
    if (j.contains("m_buttonOpacity") && j["m_buttonOpacity"].is_number())
        opacity = std::clamp(j["m_buttonOpacity"].get<float>(), 0.05f, 1.0f);

    int cooldown = m_cooldownMs;
    if (j.contains("cooldownTime") && j["cooldownTime"].is_number_integer())
        cooldown = std::clamp(j["cooldownTime"].get<int>(), 0, 60000);

    bool sendAsMe = m_sendAsMe;
    if (j.contains("m_sendAsMe") && j["m_sendAsMe"].is_boolean())
        sendAsMe = j["m_sendAsMe"].get<bool>();

    bool useTextPacket = m_useTextPacket;
    if (j.contains("m_useTextPacket") && j["m_useTextPacket"].is_boolean())
        useTextPacket = j["m_useTextPacket"].get<bool>();

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_buttonScale = scale;
        m_buttonOpacity = opacity;
        m_cooldownMs = cooldown;
        m_sendAsMe = sendAsMe;
        m_useTextPacket = useTextPacket;
        applyDefaultCommentsLocked();

        for (std::size_t i = 0; i < MaxComments; ++i) {
            const std::string prefix = "m_comment" + std::to_string(i + 1);
            auto& comment = m_comments[i];

            // Slot missing from the config, or explicitly switched off, keeps
            // the built-in default (disabled).
            if (!j.contains(prefix) || !j[prefix].is_boolean()) continue;
            if (!j[prefix].get<bool>()) {
                comment = Comment{};
                continue;
            }

            comment.enabled = true;
            if (j.contains(prefix + "Text") && j[prefix + "Text"].is_string())
                comment.text = j[prefix + "Text"].get<std::string>();
            if (j.contains(prefix + "Keybind") && j[prefix + "Keybind"].is_number())
                comment.key = j[prefix + "Keybind"].get<int>();
            if (j.contains(prefix + "Width") && j[prefix + "Width"].is_number())
                comment.width = j[prefix + "Width"].get<float>();
            if (j.contains(prefix + "Height") && j[prefix + "Height"].is_number())
                comment.height = j[prefix + "Height"].get<float>();
            if (j.contains(prefix + "TextColor"))
                readColor(j[prefix + "TextColor"], comment.textColor);
        }

        normalizeCommentsLocked();
        // Config reloads can happen while a key is held; dropping the latch
        // makes the next press behave like a fresh one.
        std::fill(m_keyDown.begin(), m_keyDown.end(), false);
    }

    // Rebuild only when something shown on a button changed. The launcher keeps
    // a snapshot of each definition, so the native definitions must be
    // refreshed before refreshExternalButtonsForModule re-applies the look in
    // place. Edits that cannot affect a button (for example the cooldown) skip
    // the rebuild to avoid churning the launcher's button registry.
    std::vector<Comment> currentComments;
    float currentScale;
    float currentOpacity;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        currentComments = m_comments;
        currentScale = m_buttonScale;
        currentOpacity = m_buttonOpacity;
    }

    bool overlayChanged = previousScale != currentScale || previousOpacity != currentOpacity;
    if (!overlayChanged && previousComments.size() == currentComments.size()) {
        for (std::size_t i = 0; i < currentComments.size(); ++i) {
            const auto& oldComment = previousComments[i];
            const auto& newComment = currentComments[i];
            if (oldComment.enabled != newComment.enabled ||
                oldComment.width != newComment.width ||
                oldComment.height != newComment.height ||
                oldComment.text != newComment.text ||
                oldComment.textColor != newComment.textColor) {
                overlayChanged = true;
                break;
            }
        }
    }
    if (overlayChanged) syncOverlayButtons();
}

void CommentHotkeyModule::saveConfig(nlohmann::json& j) {
    Module::saveConfig(j);

    std::lock_guard<std::mutex> lock(m_mutex);
    j["cooldownTime"] = m_cooldownMs;
    j["m_buttonScale"] = m_buttonScale;
    j["m_buttonOpacity"] = m_buttonOpacity;
    j["m_sendAsMe"] = m_sendAsMe;
    j["m_useTextPacket"] = m_useTextPacket;

    // Always emit every slot with its full key set so the menu registers the
    // fields at startup; a disabled slot emits defaults that take effect as
    // soon as its toggle is switched on.
    for (std::size_t i = 0; i < MaxComments; ++i) {
        const std::string prefix = "m_comment" + std::to_string(i + 1);
        const Comment fallback{};
        const auto& comment = i < m_comments.size() ? m_comments[i] : fallback;

        j[prefix] = comment.enabled;
        if (comment.enabled) {
            j[prefix + "Text"] = comment.text;
            j[prefix + "Keybind"] = comment.key;
            j[prefix + "Width"] = comment.width;
            j[prefix + "Height"] = comment.height;
            char textColor[10];
            std::snprintf(textColor, sizeof(textColor), "#%06X",
                          comment.textColor & 0x00FFFFFFu);
            j[prefix + "TextColor"] = std::string(textColor);
        } else {
            j[prefix + "Text"] = "";
            j[prefix + "Keybind"] = 0;
            j[prefix + "Width"] = 64.0f;
            j[prefix + "Height"] = 64.0f;
            j[prefix + "TextColor"] = "#373737";
        }
    }
}

namespace {

// TextPacket is the pre-1.26.70 chat path. ChatPacket (id 361) replaced it for
// player chat once Mojang Managed Chat was introduced, and a 1.26.70 server
// closes the connection when a modern client sends chat through the old
// packet instead of dropping the message.
constexpr int kTextPacketId = 9;
constexpr int kCommandRequestPacketId = 77;

// The game reports its version in several shapes: "1.26.70", "v26.70",
// "1.26.70.3". Only the first numeric groups are meaningful, and a build that
// reports "26.70" means 1.26.70, so a leading group of 10 or more is read as
// the minor version.
bool parseVersion(const std::string& version, int (&parts)[3]) {
    int groups[4] = {0, 0, 0, 0};
    int count = 0;
    std::size_t i = 0;
    while (i < version.size() && count < 4) {
        if (version[i] < '0' || version[i] > '9') {
            ++i;
            continue;
        }
        int value = 0;
        while (i < version.size() && version[i] >= '0' && version[i] <= '9') {
            value = value * 10 + (version[i] - '0');
            ++i;
        }
        groups[count++] = value;
    }

    if (count >= 2 && groups[0] >= 10) {
        parts[0] = 1;
        parts[1] = groups[0];
        parts[2] = groups[1];
        return true;
    }
    if (count >= 3) {
        parts[0] = groups[0];
        parts[1] = groups[1];
        parts[2] = groups[2];
        return true;
    }
    if (count == 2) {
        parts[0] = 1;
        parts[1] = groups[0];
        parts[2] = groups[1];
        return true;
    }
    return false;
}

bool versionAtLeast(int major, int minor, int patch) {
    int parts[3] = {0, 0, 0};
    if (!parseVersion(bettertools::core::gamehooks::gameVersion(), parts)) return false;
    if (parts[0] != major) return parts[0] > major;
    if (parts[1] != minor) return parts[1] > minor;
    return parts[2] >= patch;
}

// ChatPacket payload handling. The layout lives in
// bettertools::sdk::offsets::ChatPacketPayload; it is validated at runtime
// because a wrong guess would otherwise be written straight into the packet.

// A local world runs the client and the server in one process, so the packet
// sender is the LoopbackPacketSender and the sendToServer that was resolved by
// signature sits in its vtable. A remote world talks to the server through the
// network handler, whose vtable does not carry that function.
bool senderIsLoopback(void* sender) {
    if (!sender || !g_sendToServer) return false;
    const auto* vptr = *reinterpret_cast<std::uintptr_t* const*>(sender);
    if (!vptr) return false;
    const auto target = reinterpret_cast<std::uintptr_t>(g_sendToServer);
    for (std::size_t slot = 0; slot < 48; ++slot)
        if (vptr[slot] == target) return true;
    return false;
}

// Builds a 1.26.70 chat TextPacket. The body is one variant
// oneOf<MessageOnly, AuthorAndMessage, MessageAndParams>; alternative 1 is the
// chat one, with the author string at payload +0x60 and the message at +0x78,
// and the index at +0x98 is set to 1 after both strings are live so the
// destructor tears down exactly what was built.
//
// Every write is checked first: a slot is only assigned when it is still zeroed
// or already a short string that points at itself. That way a build whose
// layout differs leaves the packet alone instead of laying a string over a live
// pointer, which is what aborted the app twice.
[[maybe_unused]] bool fillTextPacket12670(void* packet, const std::string& author,
                         const std::string& message) {
    namespace Text = bettertools::sdk::offsets::TextPacketPayload12670;
    auto* base = reinterpret_cast<unsigned char*>(packet) +
                 bettertools::sdk::offsets::Packet::Size;

    // libc++ on Android keeps the reversed string layout: capacity at +0, with
    // the low bit marking a heap allocation, and the data pointer at +0x10.
    const auto slotWritable = [base](std::size_t offset) {
        const unsigned char* slot = base + offset;
        bool zeroed = true;
        for (std::size_t i = 0; i < Text::StringSize; ++i) {
            if (slot[i] != 0) {
                zeroed = false;
                break;
            }
        }
        if (zeroed) return true;          // all-zero block reads as empty short
        if ((slot[0] & 1u) != 0) return false;  // heap string, not ours to touch
        std::uintptr_t data = 0;
        std::memcpy(&data, slot + 0x10, sizeof(data));
        const auto self = reinterpret_cast<std::uintptr_t>(slot);
        return data >= self && data < self + Text::StringSize;
    };
    if (!slotWritable(Text::mAuthor) || !slotWritable(Text::mMessage)) {
        logger().warn("CommentHotkey: TextPacket body is not shaped like alternative 1, not written");
        return false;
    }

    logger().debug("CommentHotkey: author at +0x{:x}", Text::mAuthor);
    *reinterpret_cast<std::string*>(base + Text::mAuthor) = author;
    logger().debug("CommentHotkey: message at +0x{:x}", Text::mMessage);
    *reinterpret_cast<std::string*>(base + Text::mMessage) = message;

    auto* index = reinterpret_cast<std::int32_t*>(base + Text::mVariantIndex);
    logger().debug("CommentHotkey: body index at +0x{:x} ({} -> 1)",
                   Text::mVariantIndex, *index);
    *index = 1;

    logger().debug("CommentHotkey: type byte at +0x{:x} ({} -> 1, Chat)",
                   Text::mType, static_cast<int>(base[Text::mType]));
    base[Text::mType] = 1;
    return true;
}

// Read-only dump of a freshly built TextPacket: the raw rows plus a decode of
// every aligned qword, so one Logcat capture says where this build keeps its
// short strings, its heap strings, its -1 sentinels and its non-zero bytes.
// Nothing is written, so this cannot corrupt the packet the destructor walks.
void dumpTextPacketLayout() {
    std::shared_ptr<void> packet = g_createPacket(kTextPacketId);
    if (!packet) {
        logger().error("CommentHotkey: TextPacket allocation failed, nothing to dump");
        return;
    }
    // Absolute offsets from the packet pointer, which is the frame the receive
    // handler uses, so the dump lines up with a disassembly of it.
    const auto* bytes = reinterpret_cast<const unsigned char*>(packet.get());
    logger().debug("CommentHotkey: TextPacket dump from the packet pointer:");
    for (std::size_t base = 0; base < 0x140; base += 16) {
        std::string row;
        for (std::size_t i = 0; i < 16; ++i) {
            char hex[3];
            std::snprintf(hex, sizeof(hex), "%02x", bytes[base + i]);
            row += hex;
            row += ' ';
        }
        logger().debug("CommentHotkey:   +0x{:03x}: {}", base, row);
    }

    logger().debug("CommentHotkey: decode (qword at offset -> what it looks like):");
    const auto packetAddr = reinterpret_cast<std::uintptr_t>(bytes);
    for (std::size_t off = 0; off + 0x18 <= 0x140; off += 8) {
        const unsigned char* slot = bytes + off;
        std::uint64_t value = 0;
        std::memcpy(&value, slot, sizeof(value));
        if (value == 0) continue;

        std::uint64_t data = 0;
        std::memcpy(&data, slot + 0x10, sizeof(data));
        const auto self = packetAddr + off;
        std::string what;
        if ((slot[0] & 1u) != 0) {
            what = "string(long)";
        } else if (data >= self && data < self + 24) {
            what = "string(short)";
        } else {
            std::int32_t asInt = 0;
            std::memcpy(&asInt, slot, sizeof(asInt));
            if (asInt == -1) {
                what = "int32 -1";
            } else if ((value >> 8) == 0) {
                what = "byte";
            } else {
                char hex[24];
                std::snprintf(hex, sizeof(hex), "0x%llx",
                              static_cast<unsigned long long>(value));
                what = hex;
            }
        }
        logger().debug("CommentHotkey:   +0x{:03x} = {} (data 0x{:x})", off, what, data);
    }
}

} // namespace

void CommentHotkeyModule::sendMeCommand(const std::string& text, void* sender) {
    std::shared_ptr<void> packet = g_createPacket(kCommandRequestPacketId);
    if (!packet) {
        logger().error("CommentHotkey: CommandRequestPacket allocation failed");
        return;
    }

    const std::uintptr_t payload = reinterpret_cast<std::uintptr_t>(packet.get()) +
                                   bettertools::sdk::offsets::Packet::Size;

    namespace CommandPayload = bettertools::sdk::offsets::CommandRequestPacketPayload;
    const std::string command = "/me " + text;
    *reinterpret_cast<std::string*>(payload + CommandPayload::mCommand) = command;

    // CommandOriginType::Player, sent like the vanilla client sends chat
    // commands, with the internal source flag the command hotkey also sets.
    *reinterpret_cast<std::uint8_t*>(
        payload + CommandPayload::mOrigin + bettertools::sdk::offsets::CommandOriginData::mType) = 0;
    *reinterpret_cast<bool*>(payload + CommandPayload::mInternalSource) = true;

    logger().debug("CommentHotkey: /me command '{}' ({} byte(s))", command, command.size());
    g_sendToServer(sender, packet.get());
    logger().debug("CommentHotkey: /me send returned");
}

void CommentHotkeyModule::sendChatMessage(const std::string& text, bool sendAsMe,
                                          bool useTextPacket) {
    if (text.empty()) return;
    if (!resolvePacketFunctions()) {
        logger().warn("CommentHotkey: packet functions unavailable");
        return;
    }

    void* client = bettertools::core::gamehooks::clientInstance();
    if (!client) {
        logger().warn("CommentHotkey: no client instance, send skipped");
        return;
    }
    // Never send chat from outside a world (main menu, loading screens). The
    // getter may be unavailable on some builds; only enforce it when known.
    void* player = g_getLocalPlayer ? g_getLocalPlayer(client) : nullptr;
    if (g_getLocalPlayer && !player) {
        logger().debug("CommentHotkey: no local player, send skipped");
        return;
    }

    // Breadcrumbs: the tombstone tells us where it crashed; the last line here
    // tells us which step that was.
    logger().debug("CommentHotkey: sending {} byte(s), client={} player={}, game='{}'",
                   text.size(), client, player,
                   bettertools::core::gamehooks::gameVersion());

    const std::string author = playerName(player);

    void* sender = g_getPacketSender(client);
    if (!sender) {
        logger().warn("CommentHotkey: no packet sender, send skipped");
        return;
    }

    // The transport follows the world, not a toggle. "/me" is a command, and a
    // third-party server answers it with "Unknown command"; a player chat
    // message is a packet, and in a local world the loopback path is the one
    // that carries "/me" without any server command registry involved. So a
    // local world uses the command, a remote world uses the chat packet, and
    // the toggle only forces the packet where the command would work.
    const bool localWorld = senderIsLoopback(sender);
    if (sendAsMe && !useTextPacket && localWorld) {
        logger().debug("CommentHotkey: transport '/me' (local world, command packet)");
        sendMeCommand(text, sender);
        return;
    }
    if (sendAsMe && localWorld) {
        logger().debug("CommentHotkey: 'Use Text Packet' overrides /me in this world");
    }

    // Unsigned ChatPacket(361) was tried here and is dropped by the managed
    // chat policy on the device, twice, so the chat packet below is the only
    // form the game itself sends to a server that never enabled signing.

    if (versionAtLeast(1, 26, 70)) {
        std::shared_ptr<void> modern = g_createPacket(kTextPacketId);
        if (!modern) {
            logger().error("CommentHotkey: TextPacket allocation failed");
            return;
        }
        // Vanilla clients leave the author empty for TextPacketType::Chat and
        // let the server stamp the sender, so only the message is carried.
        if (!fillTextPacket12670(modern.get(), std::string(), text)) {
            dumpTextPacketLayout();
            logger().warn(
                "CommentHotkey: TextPacket(9) not filled on {}; nothing sent. "
                "'Send As Me' still works in a local world.",
                bettertools::core::gamehooks::gameVersion());
            return;
        }
        logger().debug("CommentHotkey: transport 'TextPacket(9)' (1.26.70 body)");
        g_sendToServer(sender, modern.get());
        logger().debug("CommentHotkey: TextPacket send returned");
        return;
    }

    // Legacy path (pre-1.26.70, or when the ChatPacket layout did not match).
    std::shared_ptr<void> packet = g_createPacket(kTextPacketId);
    if (!packet) {
        logger().error("CommentHotkey: TextPacket allocation failed");
        return;
    }

    void* raw = packet.get();
    const std::uintptr_t payload = reinterpret_cast<std::uintptr_t>(raw) +
                                   bettertools::sdk::offsets::Packet::Size;

    namespace TextPacketPayload = bettertools::sdk::offsets::TextPacketPayload;

    // The factory builds a raw (MessageOnly) text packet, so its message
    // string is live at the union offset. Destroy it before switching the
    // packet to the AuthorAndMessage variant and constructing the two strings
    // that variant owns; the packet destructor then tears down variant 1.
    reinterpret_cast<std::string*>(
        payload + TextPacketPayload::MessageOnly::mMessage)->~basic_string();

    *reinterpret_cast<std::uint32_t*>(payload + TextPacketPayload::mVariantIndex) = 1;
    // TextPacketType::Chat, with the sender name filled in like the vanilla
    // client does.
    *reinterpret_cast<std::uint8_t*>(payload + TextPacketPayload::AuthorAndMessage::mType) = 1;
    new (reinterpret_cast<void*>(payload + TextPacketPayload::AuthorAndMessage::mAuthor))
        std::string(author);
    new (reinterpret_cast<void*>(payload + TextPacketPayload::AuthorAndMessage::mMessage))
        std::string(text);

    logger().debug("CommentHotkey: transport 'TextPacket(9)' (legacy chat)");
    logger().debug(
        "CommentHotkey: TextPacket(9) author='{}' message='{}' game='{}'",
        author, text, bettertools::core::gamehooks::gameVersion());

    g_sendToServer(sender, raw);
    logger().debug("CommentHotkey: TextPacket send returned");
}
