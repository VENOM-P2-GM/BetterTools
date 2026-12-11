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

// 1.26.70 layout. Read back from ClientNetworkHandlerHandleText, which is
// given the packet pointer (not the payload) and works in absolute offsets:
// it takes the address of the variant at packet+0x30, compares the type at
// packet+0x60 with 1 (Chat), reads a string at packet+0x68 and gates it on the
// bool at packet+0x80.
//
// The body is oneOf<MessageOnly, AuthorAndMessage, MessageAndParams>: the
// largest alternative is 48 bytes (two strings, or a string and a param
// vector), so the variant spans packet+0x30..0x5F, its index sits at +0x60 and
// the two strings of AuthorAndMessage are the author at +0x30 and the message
// at +0x48. A factory-default packet has every one of those slots zeroed,
// which the runtime guard re-checks before anything is written.
//
// Offsets below are payload relative: the module addresses the body as
// `packet + Packet::Size` and adds these.
// 1.26.70 TextPacket body. The upstream table above (TextPacketPayload) is 8
// bytes high for this binary: its author slot at payload +0x68 lays a 24-byte
// string over the data pointer that the destructor frees, which aborted the app
// with free(0x4d472032) ("2 GM", the tail of the author name). Read the packet
// destructor instead: it frees the data pointers of three short strings at
// payload +0x20 / +0x38 (reached through the flags at +0x18 / +0x30 in the
// reversed libc++ layout, data at +0x10), then destroys the active body
// alternative and resets an int32 at +0x98 to -1. So the body alternative sits
// one string lower than upstream says, and the index is where upstream puts it.
namespace TextPacketPayload12670 {
inline constexpr std::size_t mType = 0x58;          // uint8, 1 == Chat
inline constexpr std::size_t mAuthor = 0x60;        // std::string
inline constexpr std::size_t mMessage = 0x78;       // std::string
inline constexpr std::size_t mVariantIndex = 0x98;  // int32, -1 == no alternative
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
