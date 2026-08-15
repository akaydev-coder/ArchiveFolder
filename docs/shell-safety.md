# Shell integration safety stages

`ArchiveShell.dll` is native x64 code intended to become the minimal bridge
loaded by File Explorer. The current prototype is deliberately unregistered and
contains no archive parser, codec, or 7-Zip dependency.

## Current stage: opt-in registered, snapshot-backed COM prototype

The DLL exports only `DllGetClassObject` and `DllCanUnloadNow`. It implements:

- `IClassFactory`
- `IShellFolder2`
- `IPersistFolder2`
- immutable item snapshots and a snapshot-backed `IEnumIDList`
- validated, fixed-size relative PIDLs containing only a generation, item ID,
  and flags
- immediate-child parsing and directory binding
- deterministic folder-first name comparison
- a standard read-only shell view
- Name, Size, Type, and Modified column declarations
- a minimal read-only context menu for folders and files
- relative child navigation through the active `IShellBrowser`
- asynchronous single-file activation through the isolated archive host

`DllRegisterServer` and `DllUnregisterServer` are intentionally absent. Explicit
per-user PowerShell scripts provide reversible opt-in registration and support
`-WhatIf`; building and running the integration harness do not register the DLL.

`ShellSmokeTest.exe` loads the DLL by absolute path in its own process. One
test-only, unregistered CLSID exposes a deterministic two-level snapshot. A
second test-only CLSID obtains a real 7z listing from `ArchiveHost.exe` over IPC
and builds the same immutable value model. A third test-only CLSID exercises the
controlled process launcher. The tests check root enumeration,
Unicode names, subfolder binding, display names, parsing, sorting, column
metadata, standard view creation, rejection of corrupted and stale-generation
PIDLs across two real host launches, failed-host cleanup, timeout cleanup,
reference counting, and the final `DllCanUnloadNow` state. The production CLSID
now begins with an empty snapshot, resolves its archive path from
`IPersistFolder2::Initialize`, and publishes the completed snapshot
asynchronously.

PIDLs never contain pointers or archive-controlled strings. Their 24-byte
payload contains a magic value, schema version, validated flags, 64-bit host
generation, and 64-bit snapshot item ID. Every consuming method resolves that
ID against its immutable snapshot, checks the generation, and verifies the item
remains an immediate child of the folder object.

The shell IPC client uses one bounded deadline for connection, handshake, and
listing. Pipe reads and writes are overlapped and cancelled on timeout. It
validates UTF-8, frame sizes, flags, absolute input paths, archive path
components, parent relationships, duplicate names, and case-insensitive name
collisions before publishing a snapshot. Missing directory entries are created
as synthetic value objects.

The controlled launcher uses `CreateProcessW` with an explicit absolute
application path and no shell parsing. It creates a 128-bit pipe token and a
64-bit nonzero generation with the Windows system RNG. The child starts
suspended, is assigned to a private kill-on-close Job object, and is resumed
only after containment succeeds. A single deadline covers launch, IPC, and
process exit; every error path closes the Job and therefore terminates a child
that has not already exited.

File activation occurs only after an explicit Open command. It reconstructs the
entry path from validated snapshot IDs, creates a GUID-named directory beneath
`%LOCALAPPDATA%\ArchiveFolder\Open`, and asks `ArchiveHost.exe` to atomically
extract exactly one entry with a 1-GiB provider limit and a 30-second process
deadline. Only after a successful host exit does the shell bridge invoke the
normal Windows file association. Temporary open copies are intentionally kept
because the associated application may continue using them; automatic stale
copy cleanup is not implemented yet.

## Promotion gates

Before recommending broad or default registration, the bridge must gain:

1. Application Verifier and page-heap smoke runs;
2. a visible error/status surface for failed background activation;
3. a signed installer or MSIX path for non-development distribution;
4. explicit user testing of the reversible context-menu registration.

The clipboard bridge supports one or more selected files from the same archive
directory or one recursively expanded selected folder through a custom
`IDataObject`. It advertises
`CFSTR_FILEDESCRIPTORW`, delayed `CFSTR_FILECONTENTS` as `TYMED_ISTREAM`, and a
copy-only preferred drop effect. Recursive file descriptors preserve the
relative tree without granting a destination shell a folder-wide replacement;
the archive host renders each requested file stream independently through an
atomic temporary file. The
descriptors include validated file sizes, Unicode names, and archive
modification times so the destination shell has the metadata needed for its
normal collision UI. Moves and delete-on-paste remain deliberately unsupported.
Multiple folders
can be selected and combined with sibling files; nonempty trees are represented
as individual collision-aware file descriptors, while only empty leaf folders
receive directory descriptors. Copy-only drag completion is accepted, and any
reported move effect is rejected. Archive modification times are exposed as a
typed Date Modified property and preserved in clipboard descriptors while the
original TC4Shell crash area is validated incrementally.

For selections containing two to 256 regular files with known aggregate size
of at most 1 GiB, the clipboard bridge renders all requested staging files in
one contained ArchiveHost process. The provider library is loaded once, every
destination must still be a new absolute file, and each entry uses the existing
atomic extraction primitive. If any later entry fails, ArchiveHost removes all
files committed earlier in that batch. Unknown-size, larger, or oversized
selections retain the isolated single-entry fallback. The same 30-second host
deadline and kill-on-close Job containment apply to both paths.

Layered gzip-, BZip2-, XZ-, and Zstandard-to-TAR archives use the same production COM
activation and copy paths as single-layer formats. The provider expands only a
recognized TAR suffix into a private temporary file, removes it after the
operation, normalizes the leading TAR `./` component into the immutable
snapshot, and applies the same validated entry reconstruction for open,
clipboard, drag, and batch requests.

TAR.BR follows the same contained path, with the pinned Brotli decoder linked
only into `ArchiveHost.exe`. Decoder output is capped before it reaches the TAR
handler, and malformed streams fail without publishing a folder snapshot.

Encrypted entries obtain their password through `ICryptoGetTextPassword` in
the out-of-process `ArchiveHost.exe`. The host displays a non-persistent Windows
credential prompt only when the 7-Zip handler requests it. Password text is not
placed in process arguments, environment variables, registry values, IPC
frames, or diagnostics. One host operation retains it only in memory, wipes its
cached buffer during teardown, and staging rollback remains active on cancel or
wrong-password failures.
