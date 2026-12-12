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

A follow-up scan found factory callers at `0xc345d6c`, `0xc349154`, and
`0xecc02a0`; the last loads packet ID `0x3a`, not 9. Direct calls to the
TextPacket default constructor `0xcd709c0` were found at `0xc34d2f8`
(the factory) and `0xc5bddd0` (a stack-allocated packet candidate). The latter
needs further analysis; a constructor call alone does not establish that the
function handles normal player chat or that its ABI is callable as a chat API.

A subsequent device-supplied disassembly shows that the candidate at
`0xc5bddd0` calls `0xcd73c80` to create another TextPacket. The identity and
semantics of that helper remain unknown. `tools/commentkey_trace_report.py`
collects a bounded read-only disassembly report for that region and its direct
call sites; it verifies the previously reported library hash first.

The bounded report's two literals (`chat.type.sleeping` and
`multiplayer.playersSkippingNight`) show the stack-allocated constructor call
is associated with sleeping/night-skip messages, so it is not evidence of the
ordinary client chat-send path. A nearby function at `0xcd73448` prepares
multiple string-shaped inputs and delegates to `0xcd73730` with type value 1;
it is a candidate authored-text factory, but its full ABI, argument semantics,
and relationship to player chat have not been verified. Do not call it based
on this static observation alone.

The user subsequently confirmed that manually typed chat messages do appear in
the same test environment. This establishes that ordinary chat works there,
not why the CommentKey packet fails. In the supplied disassembly, the candidate
at `0xcd73448` copies several string-like values, conditionally handles the
object addressed by `x2` (including a flag at offset `0x18`), and passes type
value 1 to `0xcd73730`. Its parameter types, field meanings, return ABI and
caller context are not proven by this alone. The scan found nine direct calls
to `0xcd73c80`; they must not be assumed to be normal player chat callers.

A subsequent direct-branch scan for candidate `0xcd73448` found five call
sites: `0x9aed46c`, `0xc5a1604`, `0xc5a1b14`, `0xeb8c86c`, and `0xec64a64`.
These are only static candidates; direct-call scanning does not locate indirect
calls and none of these callers is yet established as normal player chat.

The bounded caller report confirms the same library hash. At `0x9aed46c`, the
candidate is passed five inputs and an output address in `x8`; at `0xc5a1b14`,
the resulting stack object is subsequently passed to a virtual function.
Neither observation identifies the caller or the virtual function. The native
constructor at `0xcd73730` also processes two additional string-like inputs at
packet offsets `0x38` and `0x50` and an optional-like input at `0x68`/`0x80`;
the current adapter leaves these at factory defaults. Their exact semantics
and whether their values explain the missing message remain unverified.

The expanded caller report for `0x9aed46c` shows the first string-like input is
copied from the result of `0xfc00818`, while two more inputs are prepared via
other calls before the native factory. The output packet is passed via a virtual
call at `0x9aed4b4` and destroyed afterwards. This is consistent with a native
send path but does not establish the caller's identity or the virtual target.
The second caller, `0xc5a1b14`, forwards its output via a different virtual call
with additional arguments. Neither excerpt proves where manual client chat is
sent. More disassembly alone has not established which packet fields differ in
the user's failing device test.

## Temporary consented on-device comparison

For this investigation the user consented to a temporary hook on the validated
`sendToServer` address. The hook is installed only on the verified build when
CommentKey is enabled. While enabled it compares the packet vtable with the
observed TextPacket vtable and logs only the type/variant and presence markers
for selected fields, at most 64 packets per enable. It never reads or logs
string contents, account IDs, string lengths, or raw bytes. `origin=commentkey`
means a direct call from the module on that thread; `origin=other` does not
prove a manual chat message. Fields `f38`, `f50`, `f68`, `first` and `second`
are offsets/candidates, not confirmed identities. `absent`, `empty`, `present`
and `unknown` are observations under the assumed Android libc++ layout.

The hook forwards without changing packets. When CommentKey is disabled it no
longer inspects or logs packets and remains installed as a pass-through until
mod unload. Hooking an unverified native ABI carries crash and compatibility
risk. Other sender implementations may bypass this hook, and no observation
line is not proof that chat was not sent. Test only in a private world; if the
game becomes unstable disable the mod and restart the game. The current
experimental sender still does not establish message delivery.

In the user's diagnostic screenshot, the hook enabled successfully and the
CommentKey-origin packet produced `type=1 variant=1 f38=empty f50=empty
f68=absent first=empty second=present`. The sender then returned; delivery is
still unconfirmed. No `origin=other` observation is visible in the screenshot,
so it does not yet provide a manual-chat comparison. This does not establish
whether the manual path bypasses the hook or was exercised during observation.

The user then reported that sending a manual chat message while CommentKey was
enabled produced no new diagnostic line. This means the current observation
did not identify such a packet; it does not prove which path was used or why
it was missed. The `0x9aed4b4` candidate invokes vtable slot `0x18` on an object
obtained from another virtual call, whereas the diagnostic currently hooks the
specific function at `0xc39da04`. The slot's identity and target have not been
verified for the user's build and should not be hooked or called based on the
slot number alone.

The user confirmed that the device comparison was performed in a single-player
world. Manual chat appearing in that world does not by itself demonstrate a
remote-server path, nor does the unobserved manual message prove that the
candidate virtual call is responsible. Cross-version SDK declarations describe
`ClientInstanceScreenModel::sendChatMessage`, but the observed `0x9aed...`
function has not been identified as that method for this build.
