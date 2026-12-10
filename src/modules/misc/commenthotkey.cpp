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

// The vanilla chat packet carries the sender's name; some servers validate it
// (or use it for their chat format) and drop clients that send an empty one.
std::string playerName(void* player) {
    if (!g_getNameTag || !player) return {};
    std::string name = stripFormatting(g_getNameTag(player));
    if (name.size() > 64) name.resize(64);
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
    for (const auto& text : pending) sendChatMessage(text);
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

    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_buttonScale = scale;
        m_buttonOpacity = opacity;
        m_cooldownMs = cooldown;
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
constexpr int kChatPacketId = 361;

// Splits "1.26.70" (or "v1.26.70.03") into its first three numeric groups.
bool parseVersion(const std::string& version, int (&parts)[3]) {
    std::size_t i = 0;
    for (int part = 0; part < 3; ++part) {
        while (i < version.size() && (version[i] < '0' || version[i] > '9')) ++i;
        if (i >= version.size()) return false;
        int value = 0;
        while (i < version.size() && version[i] >= '0' && version[i] <= '9') {
            value = value * 10 + (version[i] - '0');
            ++i;
        }
        parts[part] = value;
    }
    return true;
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
namespace ChatOffsets = bettertools::sdk::offsets::ChatPacketPayload;

bool isDefaultString(const unsigned char* bytes) {
    for (std::size_t i = 0; i < ChatOffsets::OnlineStringSize; ++i) {
        if (bytes[i] != 0) return false;
    }
    return true;
}

bool isZeroed(const unsigned char* bytes, std::size_t size) {
    for (std::size_t i = 0; i < size; ++i) {
        if (bytes[i] != 0) return false;
    }
    return true;
}

// Fills an unsigned ChatPacket. Returns false (and leaves the packet untouched)
// when the memory does not look like a freshly created ChatPacket, so a build
// with a different layout falls back to the legacy packet instead of corrupting
// memory.
bool fillChatPacket(void* packet, const std::string& author, const std::string& text) {
    auto* base = reinterpret_cast<unsigned char*>(packet) +
                 bettertools::sdk::offsets::Packet::Size;

    constexpr std::size_t fields[ChatOffsets::SignedChat::FieldCount] = {
        ChatOffsets::SignedChat::mKeyId,        ChatOffsets::SignedChat::mSenderId,
        ChatOffsets::SignedChat::mMessageId,    ChatOffsets::SignedChat::mScanText,
        ChatOffsets::SignedChat::mRedactedText, ChatOffsets::SignedChat::mAuthorName,
        ChatOffsets::SignedChat::mSignature};

    for (std::size_t offset : fields) {
        if (!isDefaultString(base + offset)) {
            logger().warn("CommentHotkey: ChatPacket layout differs at 0x{:X}", offset);
            return false;
        }
    }
    if (!isZeroed(base + ChatOffsets::mRoomId, ChatOffsets::mRoomIdSize)) {
        logger().warn("CommentHotkey: ChatPacket room id not empty");
        return false;
    }

    // The signing fields (key id, message id, redacted text, signature) stay
    // empty: 1.26.70 accepts an unsigned message, carrying the sender id, the
    // scanned text and the author name only.
    *reinterpret_cast<std::string*>(base + ChatOffsets::SignedChat::mSenderId) = author;
    *reinterpret_cast<std::string*>(base + ChatOffsets::SignedChat::mScanText) = text;
    *reinterpret_cast<std::string*>(base + ChatOffsets::SignedChat::mAuthorName) = author;
    return true;
}

} // namespace

void CommentHotkeyModule::sendChatMessage(const std::string& text) {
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

    // 1.26.70+ routes player chat through ChatPacket. Build the signed-chat
    // block unsigned, exactly like a client that cannot reach the chat service.
    if (versionAtLeast(1, 26, 70)) {
        std::shared_ptr<void> chat = g_createPacket(kChatPacketId);
        if (chat && fillChatPacket(chat.get(), author, text)) {
            logger().debug(
                "CommentHotkey: ChatPacket(361) author='{}' message='{}' game='{}'",
                author, text, bettertools::core::gamehooks::gameVersion());
            g_sendToServer(sender, chat.get());
            logger().debug("CommentHotkey: ChatPacket send returned");
            return;
        }
        logger().warn("CommentHotkey: ChatPacket unavailable, using TextPacket");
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

    logger().debug(
        "CommentHotkey: TextPacket(9) author='{}' message='{}' game='{}'",
        author, text, bettertools::core::gamehooks::gameVersion());

    g_sendToServer(sender, raw);
    logger().debug("CommentHotkey: TextPacket send returned");
}
