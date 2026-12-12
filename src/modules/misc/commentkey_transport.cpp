#include "commentkey_transport.hpp"
#include "commentkey_build_id.hpp"
#include "commentkey_packet_layout.hpp"
#include "commentkey_diagnostics.hpp"
#include "commentkey_observer.hpp"

#include "core/GameHooks.hpp"
#include <bettertools/memory/Signatures.hpp>

#include <atomic>
#include <cstdio>
#include <mutex>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

#if defined(__ANDROID__) && defined(__aarch64__)
#include <link.h>
#include "core/memory/Hooks.hpp"

namespace {
struct MinecraftImage {
    std::uintptr_t base = 0;
    bool supported = false;
    bool found = false;
    bool mappedNote = false;
};

int findMinecraft(dl_phdr_info* image, std::size_t, void* output) {
    std::string_view path = image->dlpi_name ? image->dlpi_name : "";
    const auto slash = path.find_last_of('/');
    if (slash != std::string_view::npos) path.remove_prefix(slash + 1);
    if (path != "libminecraftpe.so") return 0;
    auto& result = *static_cast<MinecraftImage*>(output);
    result.found = true;
    result.base = static_cast<std::uintptr_t>(image->dlpi_addr);
    // PT_NOTE is read only when the entire range is backed by a readable
    // PT_LOAD segment. Do not assume all program headers have memory mappings.
    for (std::size_t i = 0; i < image->dlpi_phnum; ++i) {
        const auto& note = image->dlpi_phdr[i];
        if (note.p_type != PT_NOTE || note.p_memsz == 0 || note.p_memsz > 1024 * 1024) continue;
        for (std::size_t j = 0; j < image->dlpi_phnum; ++j) {
            const auto& load = image->dlpi_phdr[j];
            if (load.p_type != PT_LOAD || !(load.p_flags & PF_R) || note.p_vaddr < load.p_vaddr) continue;
            const auto delta = note.p_vaddr - load.p_vaddr;
            if (delta > load.p_memsz || note.p_memsz > load.p_memsz - delta) continue;
            result.mappedNote = true;
            const auto* bytes = reinterpret_cast<const unsigned char*>(result.base + note.p_vaddr);
            if (bettertools::commentkey::hasSupportedBuildId(bytes, note.p_memsz)) {
                result.supported = true;
                return 1;
            }
        }
    }
    return 1;
}

using CreatePacket = std::shared_ptr<void> (*)(int);
using GetSender = void* (*)(void*);
using SendToServer = void (*)(void*, void*);

struct Functions {
    CreatePacket create = nullptr;
    GetSender getSender = nullptr;
    SendToServer send = nullptr;
};

Functions resolveSupportedFunctions() {
    MinecraftImage image;
    dl_iterate_phdr(findMinecraft, &image);
    if (!image.supported) {
        if (!image.found) bettertools::commentkey::diagnostic("compatibility: Minecraft library not found");
        else if (!image.mappedNote) bettertools::commentkey::diagnostic("compatibility: build ID note not mapped");
        else bettertools::commentkey::diagnostic("compatibility: build ID does not match");
        return {};
    }
    bettertools::commentkey::diagnostic("compatibility: build ID matches");
    using bettertools::memory::resolve;
    using bettertools::memory::SignatureId;
    const auto create = resolve(SignatureId::MinecraftPacketsCreatePacket);
    const auto getSender = resolve(SignatureId::ClientInstanceGetPacketSender);
    const auto send = resolve(SignatureId::LoopbackPacketSenderSendToServer);
    // Match both the build ID and the resolved function locations from the
    // supplied binary. Never call a coincidental signature on another build.
    if (!create || !getSender || !send) {
        bettertools::commentkey::diagnostic("compatibility: one or more signatures unresolved");
        return {};
    }
    if (create != image.base + 0xc343bb0 || getSender != image.base + 0x90c6e44 ||
        send != image.base + 0xc39da04) {
        bettertools::commentkey::diagnostic("compatibility: signature addresses do not match");
        return {};
    }
    bettertools::commentkey::diagnostic("compatibility: signatures match");
    return {reinterpret_cast<CreatePacket>(create), reinterpret_cast<GetSender>(getSender),
            reinterpret_cast<SendToServer>(send)};
}
// Observation is gated by CommentKey enablement. The hook remains installed
// as a pass-through when disabled to avoid repeatedly unpatching a hot network
// function. It is removed on mod unload.
std::mutex observationMutex;
bettertools::hooks::Handle observationHook = nullptr;
SendToServer originalSend = nullptr;
std::atomic_bool observationEnabled{false};
std::atomic_uint observationCount{0};
std::atomic<std::uintptr_t> expectedTextVtable{0};
thread_local bool ownSend = false;

void observeSend(void* sender, void* packet) {
    if (observationEnabled.load(std::memory_order_acquire) && packet &&
        observationCount.load(std::memory_order_relaxed) < 64) {
        bettertools::commentkey::observation::Fields fields;
        // inspect() checks the TextPacket vptr before touching packet fields.
        if (bettertools::commentkey::observation::inspect(
                packet, 0xd8, expectedTextVtable.load(std::memory_order_acquire), fields)) {
            const auto index = observationCount.fetch_add(1, std::memory_order_relaxed);
            if (index < 64) {
                using bettertools::commentkey::observation::name;
                char log[256];
                std::snprintf(log, sizeof(log),
                    "observe: origin=%s type=%u variant=%u f38=%s f50=%s f68=%s first=%s second=%s",
                    ownSend ? "commentkey" : "other", fields.type, fields.variant,
                    name(fields.field38), name(fields.field50), name(fields.field68),
                    name(fields.first), name(fields.second));
                bettertools::commentkey::diagnostic(log);
            }
        }
    }
    // Do not mutate the packet, sender, or contents. This signature is still
    // build-specific and the hook may not see other sender implementations.
    SendToServer next = nullptr;
    {
        // Installation publishes the trampoline under this mutex.
        std::lock_guard lock(observationMutex);
        next = originalSend;
    }
    if (next) next(sender, packet);
    else bettertools::commentkey::diagnostic("observation: original sender unavailable");
}

class OwnSendScope {
public:
    OwnSendScope() : previous(ownSend) { ownSend = true; }
    ~OwnSendScope() { ownSend = previous; }
private:
    bool previous;
};
} // namespace
#endif

namespace bettertools::commentkey {
void setObservationEnabled(bool enabled) {
#if defined(__ANDROID__) && defined(__aarch64__)
    if (!enabled) {
        observationEnabled.store(false, std::memory_order_release);
        return;
    }
    std::lock_guard lock(observationMutex);
    if (!observationHook) {
        const auto functions = resolveSupportedFunctions();
        MinecraftImage image;
        dl_iterate_phdr(findMinecraft, &image);
        if (!functions.send || !image.supported) {
            diagnostic("observation: unavailable on this build");
            return;
        }
        expectedTextVtable.store(image.base + 0x13ccdd68, std::memory_order_release);
        observationHook = bettertools::hooks::install(
            reinterpret_cast<void*>(functions.send), reinterpret_cast<void*>(&observeSend),
            reinterpret_cast<void**>(&originalSend));
        if (!observationHook || !originalSend) {
            if (observationHook) {
                bettertools::hooks::remove(observationHook);
                observationHook = nullptr;
            }
            expectedTextVtable.store(0, std::memory_order_release);
            diagnostic("observation: hook installation failed");
            return;
        }
    }
    observationCount.store(0, std::memory_order_relaxed);
    observationEnabled.store(true, std::memory_order_release);
    diagnostic("observation: enabled; metadata only");
#else
    (void)enabled;
#endif
}

void shutdownObservation() {
#if defined(__ANDROID__) && defined(__aarch64__)
    observationEnabled.store(false, std::memory_order_release);
    std::lock_guard lock(observationMutex);
    if (observationHook) {
        bettertools::hooks::remove(observationHook);
        observationHook = nullptr;
    }
    originalSend = nullptr;
    expectedTextVtable.store(0, std::memory_order_release);
#endif
}

std::function<void(const std::string&)> makeGameSender() {
#if defined(__ANDROID__) && defined(__aarch64__)
    static_assert(sizeof(std::string) == 24 && alignof(std::string) <= 8,
                  "CommentKey requires the validated Android libc++ string ABI");
    const auto functions = resolveSupportedFunctions();
    if (!functions.create || !functions.getSender || !functions.send) return {};
    return [functions](const std::string& text) {
        if (text.empty() || text.size() > 256 || text.front() == '/') {
            diagnostic("send: invalid message");
            return;
        }
        void* client = bettertools::core::gamehooks::clientInstance();
        if (!client) { diagnostic("send: no client instance"); return; }
        void* sender = functions.getSender(client);
        if (!sender) { diagnostic("send: no packet sender"); return; }
        auto packet = functions.create(9);
        if (!packet) { diagnostic("send: packet creation failed"); return; }
        // The 0xf0-byte shared allocation contains the packet starting at +0x18,
        // leaving 0xd8 bytes. prepareChat checks the default variant first.
        if (!packet12670::prepareChat(packet.get(), 0xd8, std::string{}, std::string{text})) {
            diagnostic("send: unexpected packet layout");
            return;
        }
        diagnostic("send: invoking packet sender");
        OwnSendScope ownScope;
        functions.send(sender, packet.get());
        diagnostic("send: packet sender returned; delivery unconfirmed");
    };
#else
    return {};
#endif
}
} // namespace bettertools::commentkey
