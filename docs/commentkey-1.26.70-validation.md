# CommentKey: 1.26.70 validation

A user ran a read-only signature check in Colab on an Android arm64 library
reported as Minecraft Bedrock 1.26.70:

- File size: 343574896 bytes
- SHA-256: `0ce861be6f1cee8b7d401c858bdbe5c76b0a35c72f1186d2e794e6c4b5cbae3d`
- GNU build ID: `c49cfa3e05869104c8915406b8865945b9d9c8a7`
- Packet factory: one match, file/virtual address `0xc343bb0`
- Packet sender accessor: one match, file/virtual address `0x90c6e44`
- Send-to-server: one match, file/virtual address `0xc39da04`

The user supplied disassembly: packet ID 9 dispatches to `0xc34d2b0`, which
allocates `0xf0` bytes, starts the object at allocation + `0x18`, and calls
constructor `0xcd709c0`. The constructor initializes the variant index at
object + `0xc8` to zero. Vtable destructors dispatch the active variant using
object + `0x88`; the alternatives' destructor functions inspect one string at
variant + `0x08`, and two strings at variant + `0x08` and + `0x20`,
respectively. These observations support the experimental adapter's string
locations at object + `0x90` and `0xa8`. They do not prove protocol behavior,
field semantics, C++ object lifetime compatibility, or correctness in-game.

## Safety and status

CommentKey only installs its experimental sender when the loaded Minecraft ELF
has the build ID above **and** all three resolved signatures match the offsets
above. It also checks the default variant before preparing a packet. Other
builds fail closed; the identity checks do not prove a game build is safe or
working. Input callbacks queue messages, which are processed on a subsequent
client-update event. The queue is bounded and cleared on module disable.

The input, packet adapter, ELF note parser, and module integration have synthetic
host tests; the Android CI build succeeded. A device test shows that clicking
the button queues the message, dispatches it on client update, and returns from
sendToServer, but the user did not see the message. Delivery and chat display
remain unverified. Do not interpret the return as acceptance by the server.
If no sender is available, CommentKey will not consume bound keys or transmit
messages.

## Diagnosing a button that does nothing

The Android build logs stage and failure messages under the logcat tag
`BetterToolsCommentKey`. Logs do not include the message text or account data.
After restarting the game, entering a world, enabling CommentKey and a slot,
and pressing the button once, collect only this tag, for example:

```sh
adb logcat -s BetterToolsCommentKey:I '*:S'
```

`button: sender unavailable` requires the earlier compatibility messages from
the same launch. `button: queued` without `queue: dispatching on client update`
indicates the client-update callback did not drain the queue. `packet sender
returned; delivery unconfirmed` confirms only that the native call returned,
not that the server accepted or displayed the message. Do not share full logs
without reviewing them for private information.

## Investigating chat identity and the native send path

The current adapter explicitly constructs the authored-message alternative
with an empty author and leaves the default packet identity fields untouched.
Some Bedrock server implementations validate both the source name and XUID
against the authenticated session. For example, Dragonfly's TextHandler at
`9e625a7cfffd3c8046bbd39d47f2918509ecb27c` rejects non-matching identity fields.
This is a possible explanation, not proof of why the user's message was not
shown. Avoid testing this experimental sender on public servers until the game
chat path and identity handling are understood; do not synthesize credentials.

`tools/commentkey_find_chat_calls.py` performs read-only discovery of direct
AArch64 calls to the observed packet factory and prints nearby instructions.
Matches are candidates only, not proof of the game's normal chat flow. It
requires NumPy and Capstone and is covered by a synthetic branch-decoding test.

The user's scan found three direct calls to the factory and no `mov w0, #9`
within the chosen lookback window. This does not rule out a normal chat path:
the packet ID can be passed indirectly, or construction can be inlined. The
scanner can now print unfiltered call sites and scan additional targets with
`--all-calls --target ADDRESS`.
