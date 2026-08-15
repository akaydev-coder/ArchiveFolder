# ArchiveFolder IPC version 1

ArchiveFolder IPC is a local, little-endian, byte-stream protocol over a named
pipe. Version 1 supports capability negotiation, archive listing, and bounded
entry streaming.
It never transfers pointers, COM interfaces, Windows handles, or provider-owned
memory.

## Transport

- Pipe name: `\\.\pipe\ArchiveFolder.<random-token>`
- One local client and one server instance
- Remote clients rejected with `PIPE_REJECT_REMOTE_CLIENTS`
- Protected DACL granting access only to SYSTEM and the launching user
- Byte-mode, blocking I/O with exact-length reads
- Maximum frame payload: 8 MiB

Pipe tokens contain only ASCII letters, digits, and hyphens and are limited to
128 characters. A production shell bridge will generate a cryptographically
random token for each host generation.

## Frame header

Every frame begins with this 20-byte header:

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 4 | Magic `AFIP` (`0x50494641` little endian) |
| 4 | 2 | Protocol version (`1`) |
| 6 | 2 | Message type |
| 8 | 8 | Request ID |
| 16 | 4 | Payload byte count |

Unknown versions, invalid magic, truncated data, trailing payload data, and
payloads larger than 8 MiB terminate the session.

## Messages

The client must first send `HelloRequest` (`1`) with an empty payload. The
server echoes the request ID using `HelloResponse` (`0x8001`) and the UTF-8
identity string `ArchiveFolder/1`.

`ListRequest` (`2`) contains one length-prefixed UTF-8 absolute archive path.
`ListResponse` (`0x8002`) returns the format chain and an array of entries. Each
entry contains a UTF-8 path, presence/attribute flags, optional 64-bit sizes and
FILETIME, and a UTF-8 method name.

`OpenEntryRequest` (`3`) contains the absolute archive path, logical UTF-8 entry
path, and a requested 64-bit byte ceiling. Version 1 rejects zero or values above
1 GiB. The server acknowledges the accepted ceiling with `StreamStart`
(`0x8003`).

Entry bytes follow as `DataChunk` (`0x8004`) frames. Each payload contains a
64-bit absolute stream offset, a 32-bit chunk size, and at most 64 KiB of data.
Offsets must be contiguous and the accumulated size must remain within the
negotiated ceiling. Blocking pipe writes provide backpressure.

`EndOfStream` (`0x8005`) contains the final 64-bit byte count. The client commits
its sibling staging file only when that count matches all received chunks. A
protocol error, provider failure, lost connection, or client termination leaves
no destination file. Closing the pipe interrupts the provider callback; an
explicit reusable-session cancellation message is reserved for a later version.

`ErrorResponse` (`0xFFFF`) echoes the failed request ID and contains a bounded
UTF-8 diagnostic. Error responses contain no stack addresses or internal object
identifiers.

All strings and arrays are length-prefixed. The receiver consumes the complete
payload and rejects trailing bytes so future fields require a new negotiated
protocol version or message type.
