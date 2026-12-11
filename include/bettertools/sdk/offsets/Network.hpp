#pragma once

#include <cstddef>
#include <cstdint>

namespace bettertools::sdk::offsets {

namespace WebRTCNetworkPeer {
inline constexpr std::size_t mCurrentPing = 0x60;
inline constexpr std::size_t mPingSamples = 0xA0;
}

namespace Packet {
inline constexpr std::size_t Size = 0x30;
inline constexpr std::size_t mHandlerDispatcher = 0x20;
}

namespace ResourcePacksInfoPacket {
inline constexpr std::size_t mResourcePackRequired = 0x30;
inline constexpr std::size_t mForceDisableVibrantVisuals = 0x33;
}

namespace ResourcePackStackPacket {
inline constexpr std::size_t mResourcePackRequired = 0x68;
}

namespace PlayerListEntry {
inline constexpr std::size_t Size = 0xB8;
inline constexpr std::size_t mUuid = 0x08;
inline constexpr std::size_t mName = 0x20;
inline constexpr std::size_t mSkin = 0x88;
inline constexpr std::size_t mVariantIndex = 0xB0;
inline constexpr std::int32_t AddVariant = 1;
inline constexpr std::int32_t RemoveVariant = 0;
}

namespace PlayerListPacket {
inline constexpr std::size_t mEntriesBegin = 0x30;
inline constexpr std::size_t mEntriesEnd = 0x38;
}

// 1.26.70 layout, read back from ClientNetworkHandlerHandleText (the routine
// that consumes an incoming TextPacket). It loads the message string with its
// flags byte at +0x30 (size at +0x38), compares the type at +0x60 with 1
// (Chat), reads the author string at +0x68 (size at +0x70) and gates the
// author on the flag at +0x80. The 0x38 gap between the variant body and the
// author string holds the rest of the 48-byte variant plus its index.
namespace TextPacketPayload12670 {
inline constexpr std::size_t mMessage = 0x30;    // std::string
inline constexpr std::size_t mType = 0x60;       // uint32, 1 == Chat
inline constexpr std::size_t mAuthor = 0x68;     // std::string
inline constexpr std::size_t mHasAuthor = 0x80;  // bool
inline constexpr std::size_t StringSize = 24;
}

// Pre-1.26.70 layout this module was originally written against.
namespace TextPacketPayload {
inline constexpr std::size_t mBody = 0x60;
inline constexpr std::size_t mVariantIndex = 0x98;
namespace AuthorAndMessage {
inline constexpr std::size_t mType = 0x60;
inline constexpr std::size_t mAuthor = 0x68;
inline constexpr std::size_t mMessage = 0x80;
}
namespace MessageOnly {
inline constexpr std::size_t mType = 0x60;
inline constexpr std::size_t mMessage = 0x68;
}
}

// ChatPacket (id 361) was added in 1.26.70 for player chat routed through
// Mojang Managed Chat. Its payload is the SignedChat block followed by the
// optional room id and the optional formatting block.
//
// Every field of SignedChat is a libc++ std::string (24 bytes) and the group is
// stored in wire order. The layout is verified at runtime before it is written:
// the packet factory returns a fresh, default-constructed packet, so a build
// whose layout differs shows up as a non-empty field instead of silent memory
// corruption.
namespace ChatPacketPayload {
inline constexpr std::size_t OnlineStringSize = 24;
namespace SignedChat {
inline constexpr std::size_t mKeyId = 0x00;
inline constexpr std::size_t mSenderId = 0x18;
inline constexpr std::size_t mMessageId = 0x30;
inline constexpr std::size_t mScanText = 0x48;
inline constexpr std::size_t mRedactedText = 0x60;
inline constexpr std::size_t mAuthorName = 0x78;
inline constexpr std::size_t mSignature = 0x90;
inline constexpr std::size_t FieldCount = 7;
}
inline constexpr std::size_t mRoomId = 0xA8;      // optional<std::string>
inline constexpr std::size_t mRoomIdSize = 0x20;  // libc++ optional<std::string>
inline constexpr std::size_t mFormatting = 0xC8;  // optional<ChatFormatting>

static_assert(SignedChat::mSenderId == SignedChat::mKeyId + OnlineStringSize);
static_assert(SignedChat::mMessageId == SignedChat::mSenderId + OnlineStringSize);
static_assert(SignedChat::mScanText == SignedChat::mMessageId + OnlineStringSize);
static_assert(SignedChat::mRedactedText == SignedChat::mScanText + OnlineStringSize);
static_assert(SignedChat::mAuthorName == SignedChat::mRedactedText + OnlineStringSize);
static_assert(SignedChat::mSignature == SignedChat::mAuthorName + OnlineStringSize);
static_assert(mRoomId == SignedChat::mSignature + OnlineStringSize);
static_assert(mFormatting == mRoomId + mRoomIdSize);
}

namespace CommandRequestPacketPayload {
inline constexpr std::size_t mCommand = 0;
inline constexpr std::size_t mOrigin = 24;
inline constexpr std::size_t mInternalSource = 84;
}

namespace CommandOriginData {
inline constexpr std::size_t mType = 0;
}

namespace ChangeDimensionPacketPayload {
inline constexpr std::size_t mDimensionId = 0;
}

namespace SetTitlePacketPayload {
inline constexpr std::size_t mType = 0;
inline constexpr std::size_t mTitleText = 8;
}

namespace ModalFormRequestPacketPayload {
inline constexpr std::size_t mFormId = 0x0;
inline constexpr std::size_t mFormJson = 0x8;
}

namespace ModalFormResponsePacketPayload {
inline constexpr std::size_t mFormId = 0x0;
inline constexpr std::size_t mJsonValue = 0x8;
inline constexpr std::size_t mJsonValueType = 0x10;
inline constexpr std::size_t mJsonResponseHasValue = 0x18;
inline constexpr std::size_t mCancelReason = 0x20;
inline constexpr std::size_t Size = 0x24;
}

}
