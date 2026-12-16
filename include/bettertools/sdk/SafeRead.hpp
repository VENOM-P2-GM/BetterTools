#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>

#if defined(__linux__) || defined(__ANDROID__)
#include <sys/syscall.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>
#endif

namespace bettertools::sdk {

// Computes an address without performing pointer arithmetic on an untrusted
// base pointer. This is only an overflow check; readability is verified by
// safeReadMemory below.
inline bool checkedAddress(const void* base, std::size_t offset, std::uintptr_t& result) noexcept {
    const auto address = reinterpret_cast<std::uintptr_t>(base);
    if (!base || offset > std::numeric_limits<std::uintptr_t>::max() - address) return false;
    result = address + offset;
    return true;
}

// Copies from this process' address space through the kernel instead of
// dereferencing the source in user space. On Linux/Android process_vm_readv
// reports EFAULT (or a short read) for unmapped/unreadable ranges rather than
// raising SIGSEGV in the caller. This deliberately fails closed on platforms
// without that primitive.
inline bool safeReadMemory(const void* source, void* destination, std::size_t size) noexcept {
    if (size == 0) return true;
    if (!source || !destination || size > static_cast<std::size_t>(std::numeric_limits<std::ptrdiff_t>::max())) {
        return false;
    }

    const auto address = reinterpret_cast<std::uintptr_t>(source);
    if (size > std::numeric_limits<std::uintptr_t>::max() - address) return false;

#if defined(__linux__) || defined(__ANDROID__)
#if defined(SYS_process_vm_readv)
    constexpr long ProcessVmReadv = SYS_process_vm_readv;
#elif defined(__NR_process_vm_readv)
    constexpr long ProcessVmReadv = __NR_process_vm_readv;
#else
    (void)address;
    return false;
#endif
#if defined(SYS_process_vm_readv) || defined(__NR_process_vm_readv)
    iovec local{destination, size};
    iovec remote{const_cast<void*>(source), size};
    const long copied = syscall(ProcessVmReadv, getpid(), &local, 1UL, &remote, 1UL, 0UL);
    return copied >= 0 && static_cast<std::size_t>(copied) == size;
#endif
#else
    (void)address;
    return false;
#endif
}

template <class T>
inline bool safeReadValue(const void* source, T& value) noexcept {
    static_assert(std::is_trivially_copyable_v<T>, "safeReadValue requires a trivially copyable type");
    std::array<std::byte, sizeof(T)> bytes{};
    if (!safeReadMemory(source, bytes.data(), bytes.size())) return false;
    std::memcpy(&value, bytes.data(), sizeof(T));
    return true;
}

} // namespace bettertools::sdk
