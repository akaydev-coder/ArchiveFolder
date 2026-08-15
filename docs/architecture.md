# Architecture

## Safety boundary

```text
explorer.exe
  ArchiveShell.dll       small native COM bridge; no codecs
          |
          | versioned IPC
          v
  ArchiveHost.exe        untrusted archive parsing boundary
          |
          +-- SevenZipProvider
          +-- future optional providers
```

An archive or codec fault must terminate `ArchiveHost.exe`, not File Explorer.
The shell bridge embeds the host generation in each PIDL, so a PIDL from another
generation is rejected without dereferencing stale memory.

## Provider boundary

`ArchiveCore` owns engine-neutral value types. A provider reports formats and,
in later milestones, will expose these operations:

1. Probe an input stream without trusting the file extension.
2. Open an archive and return an opaque generation-bound handle.
3. Enumerate normalized entries with stable IDs.
4. Open an entry as a sequential stream.
5. Optionally create or update an archive.

The Explorer bridge never receives pointers owned by a provider.

The current unregistered shell prototype represents entries as immutable value
snapshots. Relative PIDLs contain only a versioned 64-bit generation, 64-bit
item ID, and validated flags; names and metadata are resolved from the snapshot inside each
`IShellFolder2` instance. Directory objects share the snapshot and bind to a
different node ID, so no provider or archive memory is referenced by Explorer.
An isolated end-to-end harness already populates this snapshot through IPC. A
controlled launcher starts each one-request host with an unpredictable pipe
token and generation. It places the suspended child in a kill-on-close Job
object before execution and applies one deadline to launch, IPC, and exit. The
The production CLSID resolves the filesystem path in
`IPersistFolder2::Initialize`, returns immediately with an empty snapshot, and
publishes the completed immutable snapshot atomically from a background worker.
`SHCNE_UPDATEDIR` asks Explorer to enumerate again after publication. The
worker contributes to `DllCanUnloadNow`, so a compliant COM unload cannot remove
the DLL while its code is executing.

## IPC generation 1

The first concrete IPC contract is documented in `ipc-v1.md`. It uses a
per-launch named-pipe token, a local DACL for the current user and SYSTEM, a
versioned 20-byte frame header, request IDs, strict UTF-8 and an 8 MiB payload
ceiling. The messages perform a handshake, serialize archive listings, and
transfer entry content as separately sequenced 64 KiB chunks. Blocking pipe
writes provide backpressure, while client-side atomic staging prevents partial
files from becoming visible.

## First integration

The initial `SevenZipProvider` loads a 7-Zip format DLL dynamically. This keeps
7-Zip replaceable and satisfies the LGPL-friendly shared-library boundary. The
host queries the DLL's exported format table instead of hard-coding extensions.
It creates handlers through `CreateObject`, presents a restricted read-only
Windows file stream, and reads item properties through `IInArchive`.

Layered TAR compression is represented explicitly. For recognized gzip, BZip2,
XZ, and Zstandard TAR suffixes, the 7-Zip outer handler expands its sole item into a
private temporary file and the TAR handler enumerates that result. Supported
suffixes are `.tar.gz`/`.tgz`, `.tar.bz2`/`.tbz2`/`.tbz`,
`.tar.xz`/`.txz`, and `.tar.zst`/`.tzst`. No archive-controlled path is used for the temporary file,
and an arbitrary single-stream file is never treated as a TAR layer merely
because its compression format matches.

The upstream 7-Zip format bundle does not provide a Brotli handler. Recognized
`.tar.br` files are therefore decoded by the pinned official Google Brotli C
decoder linked statically into `ArchiveHost.exe`. The bounded output is written
to the same private temporary-file mechanism and then enumerated by the 7-Zip
TAR handler. Brotli code never runs inside `explorer.exe`.

The host prototype exposes a narrower single-entry operation. The caller
provides both an exact logical entry path and an absolute destination filename.
Archive paths are normalized only for lookup and never joined to the destination.
The output stream enforces a 1 GiB quota and writes with `CREATE_NEW` to a random
sibling staging file. A successful operation is committed with `MoveFileExW`;
failure removes the staging file. Existing destinations are never replaced.

The LZMA SDK is not the main engine: it contains a reduced 7z implementation and
compression primitives. The full 7-Zip format DLL is required for broad archive
coverage.

## Reference-source policy

- `adfview_src` is behavioral reference material only. No ADF support is in scope.
- `namespaceexplorer_src` is a reference for a future diagnostic tool.
- `tarfolder_src` and `regfolder_src` demonstrate expected Shell behavior, but
  production COM code should be independently hardened and kept minimal.
