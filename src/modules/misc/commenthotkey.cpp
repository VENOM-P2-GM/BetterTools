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
#include <malloc.h>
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

// Outgoing capture, installed on the packet sender in onFrame() and removed in
// onDisable(). Defined with the rest of the diagnostics further down.
void installPacketCapture(void* client);
void removePacketCapture();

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
    removePacketCapture();
    // Nothing queued while the module was on should leak into a later enable.
    std::lock_guard<std::mutex> lock(m_mutex);
    m_pendingComments.clear();
}

void CommentHotkeyModule::onFrame() {
    // Installed before anything else, so a message typed in the chat box is
    // captured even if no button was pressed this session.
    if (resolvePacketFunctions()) {
        installPacketCapture(bettertools::core::gamehooks::clientInstance());
    }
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

// Outgoing packet capture.
//
// Every offset in this file came from a destructor, a receive handler or an
// upstream table, and none of those can say what the game puts in the chat
// packet it sends itself. So the sender's sendToServer slot is swapped for a
// thunk that logs any TextPacket leaving the client - the vanilla one, when the
// player types in the chat box, included - and then calls the original. Nothing
// is written to the packet, and a few captures are enough to read the layout
// off the device instead of off a disassembly.
void logPayloadRows(const char* tag, const void* packet, std::size_t size) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(packet) +
                        bettertools::sdk::offsets::Packet::Size;
    logger().debug("CommentHotkey: {} packet={} payload:", tag, packet);
    for (std::size_t row = 0; row < size; row += 16) {
        std::string line;
        for (std::size_t i = 0; i < 16; ++i) {
            char hex[3];
            std::snprintf(hex, sizeof(hex), "%02x", bytes[row + i]);
            line += hex;
            line += ' ';
        }
        // Inline ASCII at the end of the row: a short string shows up as text.
        for (std::size_t i = 0; i < 16; ++i) {
            const unsigned char c = bytes[row + i];
            line += (c >= 0x20 && c < 0x7f) ? static_cast<char>(c) : '.';
        }
        logger().debug("CommentHotkey:   +0x{:03x}: {}", row, line);
    }
}

// Reads a packet back the way a layout question needs it answered: where the
// short strings actually sit (they carry their own size in byte 0 and the
// characters right after it) and which lone small bytes are set. Printing that
// instead of only hex means the log states the offsets in words.
void analysePacketLayout(const char* tag, const void* packet) {
    const auto* base = reinterpret_cast<const unsigned char*>(packet) +
                       bettertools::sdk::offsets::Packet::Size;
    logger().debug("CommentHotkey: {} analysis:", tag);
    for (std::size_t off = 0; off + 24 <= 0x130; ++off) {
        const unsigned char sizeByte = base[off];
        if ((sizeByte & 1u) != 0) continue;
        const std::size_t size = sizeByte >> 1;
        if (size == 0 || size > 22) continue;
        bool printable = true;
        for (std::size_t i = 1; i <= size; ++i) {
            const unsigned char c = base[off + i];
            if (c < 0x20 || c > 0x7e) {
                printable = false;
                break;
            }
        }
        if (!printable) continue;
        const std::string text(reinterpret_cast<const char*>(base + off + 1), size);
        logger().debug("CommentHotkey:   short string at +0x{:03x} ({} bytes) '{}'",
                       off, size, text);
    }
    for (std::size_t off = 1; off + 1 < 0x110; ++off) {
        const unsigned char value = base[off];
        if (value == 0 || value > 4) continue;
        if (base[off - 1] != 0 || base[off + 1] != 0) continue;
        logger().debug("CommentHotkey:   lone byte +0x{:03x} = {}", off, static_cast<int>(value));
    }
    const std::uint32_t index = *reinterpret_cast<const std::uint32_t*>(base + 0x98);
    logger().debug("CommentHotkey:   word +0x098 = {} (variant index)", index);
}

SendToServerFn g_nextSendToServer = nullptr;
void** g_senderVtable = nullptr;
void* g_senderObject = nullptr;
std::vector<void*> g_captureVtable;
void* g_textPacketVtable = nullptr;
int g_capturedPackets = 0;
int g_sentDumps = 0;
int g_hookCalls = 0;
std::vector<std::shared_ptr<void>> g_inFlight;
constexpr int kMaxCapturedPackets = 4;

void* captureSendToServer(void* self, void* packet) {
    if (packet && g_hookCalls < 12) {
        ++g_hookCalls;
        const bool isText = g_textPacketVtable &&
                            *reinterpret_cast<void**>(packet) == g_textPacketVtable;
        // The return address is the function that asked for the send, so a
        // captured chat packet also names the game's own chat path.
        logger().debug("CommentHotkey: outgoing {} packet={} vtable={} from {}",
                       isText ? "TextPacket" : "other", packet,
                       *reinterpret_cast<void**>(packet),
                       __builtin_return_address(0));
        if (isText && g_capturedPackets < kMaxCapturedPackets) {
            ++g_capturedPackets;
            logPayloadRows("outgoing TextPacket", packet, 0x110);
            analysePacketLayout("outgoing TextPacket", packet);
        }
    }
    return g_nextSendToServer ? g_nextSendToServer(self, packet) : nullptr;
}

void installPacketCapture(void* client) {
    if (g_senderObject || !client) return;
    void* sender = g_getPacketSender ? g_getPacketSender(client) : nullptr;
    if (!sender || !g_sendToServer || !g_createPacket) return;

    auto** vtable = *reinterpret_cast<void***>(sender);
    if (!vtable) return;

    // Find the slot that really holds sendToServer instead of trusting an index:
    // the resolved function is in this table, and that also proves the vtable
    // belongs to the sender this module already sends through.
    int slot = -1;
    for (int i = 0; i < 32 && vtable[i]; ++i) {
        if (vtable[i] == reinterpret_cast<void*>(g_sendToServer)) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        logger().warn("CommentHotkey: sendToServer is not in the sender vtable, capture off");
        return;
    }

    std::shared_ptr<void> probe = g_createPacket(kTextPacketId);
    if (!probe) return;
    g_textPacketVtable = *reinterpret_cast<void**>(probe.get());

    g_captureVtable.assign(vtable, vtable + 32);
    g_nextSendToServer = reinterpret_cast<SendToServerFn>(vtable[slot]);
    g_captureVtable[slot] = reinterpret_cast<void*>(&captureSendToServer);
    g_senderVtable = vtable;
    g_senderObject = sender;
    *reinterpret_cast<void**>(sender) = g_captureVtable.data();
    logger().debug("CommentHotkey: capture on sender {} slot {} text packet vtable {}",
                   sender, slot, g_textPacketVtable);
}

void removePacketCapture() {
    if (!g_senderObject) return;
    *reinterpret_cast<void**>(g_senderObject) = g_senderVtable;
    g_senderObject = nullptr;
    logger().debug("CommentHotkey: capture removed");
}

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

// Builds a 1.26.70 chat TextPacket.
//
// The packet is born in alternative 0 (MessageOnly) with one live string, and
// the type byte at payload +0x58. Alternative 1 (AuthorAndMessage) reuses that
// same storage for the author and adds the message after it, with the index at
// payload +0x98 deciding which alternative the destructor tears down. So the
// MessageOnly string is destroyed first, the two new strings are placed with
// placement new, the type byte is set to Chat, and the index is written last:
// a half-built packet then still looks empty to its own destructor, and the
// type never disagrees with the body that goes out with it.
[[maybe_unused]] bool fillTextPacket12670(void* packet, const std::string& author,
                         const std::string& message) {
    namespace Text = bettertools::sdk::offsets::TextPacketPayload12670;
    auto* base = reinterpret_cast<unsigned char*>(packet) +
                 bettertools::sdk::offsets::Packet::Size;

    auto* index = reinterpret_cast<std::uint32_t*>(base + Text::mVariantIndex);
    if (*index != 0) {
        // Not the MessageOnly packet the factory hands out; the storage below
        // would not be ours to reuse, so this build sends nothing instead.
        logger().warn("CommentHotkey: TextPacket body index is {} not 0, not sent", *index);
        return false;
    }

    auto* authorSlot = reinterpret_cast<std::string*>(base + Text::mAuthor);
    auto* messageSlot = reinterpret_cast<std::string*>(base + Text::mMessage);

    // The live MessageOnly::mMessage sits exactly where the author is about to
    // go. Destroying it first is what keeps the swap leak-free; once the index
    // flips to 1 the destructor only knows about the two strings below.
    std::destroy_at(reinterpret_cast<std::string*>(base + Text::mMessageOnlyMessage));

    new (authorSlot) std::string(author);
    new (messageSlot) std::string(message);

    // Prove the two slots really are the strings we just built before letting
    // the packet take ownership of them.
    if (authorSlot->size() != author.size() || messageSlot->size() != message.size() ||
        *messageSlot != message) {
        logger().warn("CommentHotkey: TextPacket string slots did not take, not sent");
        authorSlot->~basic_string();
        messageSlot->~basic_string();
        return false;
    }

    // The two slot addresses are logged so a log alone says which alternative
    // the packet really carries, even if the order of the strings is swapped.
    logger().debug("CommentHotkey: packet={} slots {} -> {} / {} -> {}", packet,
                   Text::mAuthor, static_cast<const void*>(authorSlot),
                   Text::mMessage, static_cast<const void*>(messageSlot));
    logger().debug("CommentHotkey: body index at +0x{:x} ({} -> 1), author +0x{:x} ({} bytes), "
                   "message +0x{:x} ({} bytes)",
                   Text::mVariantIndex, *index, Text::mAuthor, author.size(),
                   Text::mMessage, message.size());

    logger().debug("CommentHotkey: type byte at +0x{:x} ({} -> 1, Chat)",
                   Text::mType, static_cast<int>(base[Text::mType]));
    base[Text::mType] = 1;

    *index = 1;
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
    auto* packetPtr = packet.get();
    const auto* bytes = reinterpret_cast<const unsigned char*>(packetPtr);
    // The allocator's usable size bounds the object: anything past it belongs to
    // the next allocation, not to the packet, so it decides how far the layout
    // can reach.
    logger().debug("CommentHotkey: allocation usable size 0x{:x}",
                   static_cast<std::size_t>(malloc_usable_size(packetPtr)));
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

    // These three are the slots the packet destructor frees as strings, so a
    // std::string written here is torn down correctly even if the field name is
    // still unknown.
    logger().debug("CommentHotkey: destructor-proven string slots (cap word, data pointer):");
    for (const std::size_t off : {std::size_t{0x38}, std::size_t{0x50}, std::size_t{0x68}}) {
        std::uint64_t cap = 0;
        std::uint64_t data = 0;
        std::memcpy(&cap, bytes + off, sizeof(cap));
        std::memcpy(&data, bytes + off + 0x10, sizeof(data));
        logger().debug("CommentHotkey:   +0x{:03x} cap=0x{:x} data=0x{:x}", off, cap, data);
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

    // One transport only: a chat message, never "/me". "/me" is a command, and
    // a server without that command answers "Unknown command. Sorry!" instead
    // of showing the comment, which is worse than a message that may be
    // dropped. Unsigned ChatPacket(361) was tried here too and is dropped by
    // the managed chat policy, so TextPacket(9) is what the game itself sends
    // to a server that never enabled signing.

    if (versionAtLeast(1, 26, 70)) {
        std::shared_ptr<void> modern = g_createPacket(kTextPacketId);
        if (!modern) {
            logger().error("CommentHotkey: TextPacket allocation failed");
            return;
        }
        // A Chat text packet carries the sender name the game itself would
        // have sent; an empty author is only meaningful for the other types.
        if (!fillTextPacket12670(modern.get(), author, text)) {
            dumpTextPacketLayout();
            logger().warn(
                "CommentHotkey: TextPacket(9) not filled on {}; nothing sent.",
                bettertools::core::gamehooks::gameVersion());
            return;
        }
        logger().debug("CommentHotkey: transport 'TextPacket(9)' (1.26.70 body)");
        if (g_sentDumps < 2) {
            ++g_sentDumps;
            logPayloadRows("sending TextPacket", modern.get(), 0x110);
            analysePacketLayout("sending TextPacket", modern.get());
        }
        // The sender queues the pointer and the connection serialises it later,
        // so the packet has to outlive this call: keep a few of them alive
        // instead of freeing the object the network is still going to read.
        g_inFlight.push_back(modern);
        if (g_inFlight.size() > 8) g_inFlight.erase(g_inFlight.begin());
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
