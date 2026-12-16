#include <bettertools/sdk/SafeRead.hpp>
#include <bettertools/sdk/offsets/Render.hpp>
#include <bettertools/sdk/render/Block.hpp>
#include <bettertools/sdk/render/LevelRenderer.hpp>

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <unistd.h>

namespace {

constexpr std::size_t NameOffset =
    bettertools::sdk::offsets::BlockType::mNameInfo + bettertools::sdk::offsets::NameInfo::mFullName;
constexpr std::size_t TypeStorageSize = NameOffset + 0x30;
constexpr std::size_t BlockStorageSize = bettertools::sdk::offsets::Block::mBlockType + sizeof(void*);
constexpr std::size_t CoordinatorFirstNodeOffset =
    bettertools::sdk::offsets::LevelRenderer::mRenderChunkCoordinators +
    bettertools::sdk::offsets::HashTable::mFirstNode;
constexpr std::size_t NodeStorageSize = bettertools::sdk::offsets::HashNode::mValuePointer + sizeof(void*);
constexpr std::size_t CoordinatorStorageSize =
    bettertools::sdk::offsets::RenderChunkCoordinator::mDimensionId + sizeof(int);

struct alignas(16) ByteStorage {
    std::array<std::byte, TypeStorageSize> bytes{};
};

struct alignas(16) BlockStorage {
    std::array<std::byte, BlockStorageSize> bytes{};
};

struct alignas(16) RendererStorage {
    std::array<std::byte, CoordinatorFirstNodeOffset + sizeof(void*)> bytes{};
};

struct alignas(16) NodeStorage {
    std::array<std::byte, NodeStorageSize> bytes{};
};

struct alignas(16) CoordinatorStorage {
    std::array<std::byte, CoordinatorStorageSize> bytes{};
};

template <class T>
void store(std::byte* base, std::size_t offset, const T& value) {
    std::memcpy(base + offset, &value, sizeof(value));
}

bettertools::sdk::Block* makeBlock(BlockStorage& storage, ByteStorage& typeStorage) {
    auto* block = ::new (storage.bytes.data()) bettertools::sdk::Block;
    void* type = typeStorage.bytes.data();
    store(storage.bytes.data(), bettertools::sdk::offsets::Block::mBlockType, type);
    return block;
}

void testSafeReadMemory() {
    int source = 0x12345678;
    int result = 0;
    assert(bettertools::sdk::safeReadValue(&source, result));
    assert(result == source);
    assert(!bettertools::sdk::safeReadMemory(nullptr, &result, sizeof(result)));
    assert(!bettertools::sdk::safeReadMemory(reinterpret_cast<const void*>(1), &result, sizeof(result)));

    const long pageSize = sysconf(_SC_PAGESIZE);
    assert(pageSize > 0);
    auto* pages = static_cast<char*>(mmap(nullptr, static_cast<std::size_t>(pageSize) * 2,
                                           PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    assert(pages != MAP_FAILED);
    pages[pageSize - 1] = 'x';
    assert(mprotect(pages + pageSize, static_cast<std::size_t>(pageSize), PROT_NONE) == 0);
    char bytes[2]{};
    assert(!bettertools::sdk::safeReadMemory(pages + pageSize - 1, bytes, sizeof(bytes)));
    assert(munmap(pages, static_cast<std::size_t>(pageSize) * 2) == 0);
}

void testBlockFullNameStringView() {
    BlockStorage blockStorage;
    ByteStorage typeStorage;
    auto* block = makeBlock(blockStorage, typeStorage);
    std::string source = "minecraft:stone";
    const std::string_view view(source);
    const auto nameOffset = NameOffset;
    store(typeStorage.bytes.data(), nameOffset + bettertools::sdk::offsets::HashedString::mString, view);
    const std::uint32_t kind = 1;
    store(typeStorage.bytes.data(), nameOffset + bettertools::sdk::offsets::HashedString::mStringKind, kind);

    const auto* result = block->fullName();
    assert(result != nullptr);
    assert(*result == source);
    assert(block->fullNameView() == source);
}

void testBlockFullNameString() {
#if defined(__GLIBCXX__) && defined(_GLIBCXX_USE_CXX11_ABI) && _GLIBCXX_USE_CXX11_ABI
    BlockStorage blockStorage;
    ByteStorage typeStorage;
    auto* block = makeBlock(blockStorage, typeStorage);
    auto* stringAddress = typeStorage.bytes.data() + NameOffset + bettertools::sdk::offsets::HashedString::mString;
    auto* source = ::new (stringAddress) std::string("stone");
    const std::uint32_t kind = 0;
    store(typeStorage.bytes.data(), NameOffset + bettertools::sdk::offsets::HashedString::mStringKind, kind);

    const auto* result = block->fullName();
    assert(result != nullptr);
    assert(*result == *source);
    source->~basic_string();
#endif
}

void testBlockFullNameRejectsInvalidMemory() {
    const auto* invalidBlock = reinterpret_cast<const bettertools::sdk::Block*>(std::uintptr_t{1});
    assert(invalidBlock->fullName() == nullptr);

    BlockStorage blockStorage;
    auto* block = ::new (blockStorage.bytes.data()) bettertools::sdk::Block;
    void* invalidType = reinterpret_cast<void*>(std::uintptr_t{1});
    store(blockStorage.bytes.data(), bettertools::sdk::offsets::Block::mBlockType, invalidType);
    assert(block->fullName() == nullptr);

    BlockStorage validBlockStorage;
    ByteStorage typeStorage;
    auto* validBlock = makeBlock(validBlockStorage, typeStorage);
    const std::string_view invalidView(reinterpret_cast<const char*>(std::uintptr_t{1}), 4);
    store(typeStorage.bytes.data(), NameOffset + bettertools::sdk::offsets::HashedString::mString, invalidView);
    const std::uint32_t kind = 1;
    store(typeStorage.bytes.data(), NameOffset + bettertools::sdk::offsets::HashedString::mStringKind, kind);
    assert(validBlock->fullName() == nullptr);

#if defined(__GLIBCXX__) && defined(_GLIBCXX_USE_CXX11_ABI) && _GLIBCXX_USE_CXX11_ABI
    BlockStorage stringBlockStorage;
    ByteStorage stringTypeStorage;
    auto* stringBlock = makeBlock(stringBlockStorage, stringTypeStorage);
    const auto stringOffset = NameOffset + bettertools::sdk::offsets::HashedString::mString;
    const std::uintptr_t badData = 1;
    const std::size_t length = 4;
    const std::size_t capacity = 8;
    store(stringTypeStorage.bytes.data(), stringOffset, badData);
    store(stringTypeStorage.bytes.data(), stringOffset + 8, length);
    store(stringTypeStorage.bytes.data(), stringOffset + 16, capacity);
    store(stringTypeStorage.bytes.data(), NameOffset + bettertools::sdk::offsets::HashedString::mStringKind,
          std::uint32_t{0});
    assert(stringBlock->fullName() == nullptr);
#endif
}

void testBlockFullNameRejectsUnreadableBuffer() {
    const long pageSize = sysconf(_SC_PAGESIZE);
    assert(pageSize > 0);
    auto* pages = static_cast<char*>(mmap(nullptr, static_cast<std::size_t>(pageSize) * 2,
                                           PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    assert(pages != MAP_FAILED);
    assert(mprotect(pages + pageSize, static_cast<std::size_t>(pageSize), PROT_NONE) == 0);

    BlockStorage blockStorage;
    ByteStorage typeStorage;
    auto* block = makeBlock(blockStorage, typeStorage);
    const std::string_view view(pages + pageSize - 2, 4);
    store(typeStorage.bytes.data(), NameOffset + bettertools::sdk::offsets::HashedString::mString, view);
    const std::uint32_t kind = 1;
    store(typeStorage.bytes.data(), NameOffset + bettertools::sdk::offsets::HashedString::mStringKind, kind);
    assert(block->fullName() == nullptr);
    assert(munmap(pages, static_cast<std::size_t>(pageSize) * 2) == 0);
}

void testRenderChunkCoordinatorAccess() {
    RendererStorage rendererStorage;
    NodeStorage nodeStorage;
    CoordinatorStorage coordinatorStorage;
    auto* renderer = ::new (rendererStorage.bytes.data()) bettertools::sdk::LevelRenderer;
    auto* node = nodeStorage.bytes.data();
    auto* coordinator = ::new (coordinatorStorage.bytes.data()) bettertools::sdk::RenderChunkCoordinator;

    void* firstNode = node;
    store(rendererStorage.bytes.data(), CoordinatorFirstNodeOffset, firstNode);
    void* next = nullptr;
    store(node, bettertools::sdk::offsets::HashNode::mNext, next);
    store(node, bettertools::sdk::offsets::HashNode::mValuePointer, coordinator);
    const int dimension = 2;
    store(coordinatorStorage.bytes.data(), bettertools::sdk::offsets::RenderChunkCoordinator::mDimensionId, dimension);

    int visits = 0;
    const bool visited = renderer->forEachChunkCoordinator([&](bettertools::sdk::RenderChunkCoordinator& entry) {
        ++visits;
        assert(entry.dimensionId() == dimension);
    });
    assert(visited);
    assert(visits == 1);

    const auto* invalidCoordinator = reinterpret_cast<const bettertools::sdk::RenderChunkCoordinator*>(
        std::uintptr_t{1});
    assert(invalidCoordinator->dimensionId() == -1);
    int invalidDimension = 0;
    assert(!invalidCoordinator->tryDimensionId(invalidDimension));
}

void testRenderChunkCoordinatorRejectsInvalidNodesAndStopsCycles() {
    RendererStorage invalidRendererStorage;
    auto* invalidRenderer = ::new (invalidRendererStorage.bytes.data()) bettertools::sdk::LevelRenderer;
    void* invalidNode = reinterpret_cast<void*>(std::uintptr_t{1});
    store(invalidRendererStorage.bytes.data(), CoordinatorFirstNodeOffset, invalidNode);
    assert(!invalidRenderer->forEachChunkCoordinator([](bettertools::sdk::RenderChunkCoordinator&) {}));

    RendererStorage rendererStorage;
    NodeStorage nodeStorage;
    CoordinatorStorage coordinatorStorage;
    auto* renderer = ::new (rendererStorage.bytes.data()) bettertools::sdk::LevelRenderer;
    auto* node = nodeStorage.bytes.data();
    auto* coordinator = ::new (coordinatorStorage.bytes.data()) bettertools::sdk::RenderChunkCoordinator;
    void* firstNode = node;
    store(rendererStorage.bytes.data(), CoordinatorFirstNodeOffset, firstNode);
    store(node, bettertools::sdk::offsets::HashNode::mNext, firstNode);
    store(node, bettertools::sdk::offsets::HashNode::mValuePointer, coordinator);
    const int dimension = 0;
    store(coordinatorStorage.bytes.data(), bettertools::sdk::offsets::RenderChunkCoordinator::mDimensionId, dimension);

    int visits = 0;
    assert(renderer->forEachChunkCoordinator([&](bettertools::sdk::RenderChunkCoordinator&) { ++visits; }));
    assert(visits == 1);
}

} // namespace

int main() {
    testSafeReadMemory();
    testBlockFullNameStringView();
    testBlockFullNameString();
    testBlockFullNameRejectsInvalidMemory();
    testBlockFullNameRejectsUnreadableBuffer();
    testRenderChunkCoordinatorAccess();
    testRenderChunkCoordinatorRejectsInvalidNodesAndStopsCycles();
}
