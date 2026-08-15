# ArchiveFolder

ArchiveFolder is an open-source Windows project whose goal is to browse archives
as folders in File Explorer. Archive parsing and decompression are intentionally
kept outside `explorer.exe`.

The current milestone is a complete read-only Explorer integration. `ArchiveHost.exe`
dynamically loads a 7-Zip format DLL in its own process, enumerates its formats,
opens archives through `IInArchive`, and returns normalized entry metadata. The
Explorer extension provides navigation, native icons and columns, copy-only
transfers, extraction commands, password handling and integrity testing while
archive parsing and decompression remain outside `explorer.exe`.

## Build

Open a Visual Studio 2022 developer prompt and run:

```powershell
msbuild ArchiveFolder.sln /m /p:Configuration=Release /p:Platform=x64
```

or simply:

```powershell
.\scripts\build.ps1
```

The binaries are written below `artifacts/<Configuration>/`.

## Try the 7-Zip catalog

```powershell
artifacts\Release\ArchiveHost.exe --formats "C:\Program Files\7-Zip\7z.dll"
```

A compatible `7z.dll` exposes `GetNumberOfFormats`,
`GetHandlerProperty2`, and `CreateObject`. Loading is restricted to an absolute
path and uses safe Windows DLL search flags.

The tested upstream 7-Zip revision is recorded in
`third_party/7zip.version`. `scripts/build-7zip.ps1` checks out that exact
revision and builds the x64 format DLL with the Visual Studio toolchain.

## List an archive

Both the DLL and archive paths must be absolute:

```powershell
artifacts\Release\ArchiveHost.exe --list `
  "$PWD\artifacts\Release\7z.dll" `
  "D:\Archives\example.tar.gz"
```

The tab-separated output includes type, unpacked and packed size, encryption
state, modification time, compression method, and path. A `.tar.gz` is opened
as two layers (`gzip -> tar`) using a private temporary file; that file is
removed immediately after the inner archive has been enumerated.

Run the integration suite with:

```powershell
.\tests\run-tests.ps1
```

## Extract one entry

The read-only prototype can stream one explicitly selected entry into a new
file:

```powershell
artifacts\Release\ArchiveHost.exe --extract `
  "$PWD\artifacts\Release\7z.dll" `
  "D:\Archives\example.tar.gz" `
  "docs\readme.txt" `
  "D:\Output\readme.txt"
```

The destination directory must exist and the destination file must not. Output
is limited to 1 GiB, written to an unpredictable sibling staging file, and only
moved to the requested name after 7-Zip reports success. This command never
uses an archive-controlled path as the destination.

## Exercise IPC version 1

The development server handles one negotiated request and exits. Start it with
a random token:

```powershell
$token = [guid]::NewGuid().ToString('N')
Start-Process -WindowStyle Hidden artifacts\Release\ArchiveHost.exe `
  -ArgumentList '--serve-once', "$PWD\artifacts\Release\7z.dll", $token
artifacts\Release\ArchiveHost.exe --ipc-list $token "D:\Archives\example.7z"
```

For a chunked single-entry transfer, start a new one-request server and run:

```powershell
artifacts\Release\ArchiveHost.exe --ipc-extract $token `
  "D:\Archives\example.7z" "docs\readme.txt" "D:\Output\readme.txt"
```

This mode is an integration harness for the future native shell bridge, not a
background service. See `docs/ipc-v1.md` for the binary frame contract and
security limits.

## Status

- [x] Original archive-provider boundary
- [x] Out-of-process 7-Zip DLL loading
- [x] 7-Zip format/capability enumeration
- [x] Open archives through `IInArchive`
- [x] Enumerate ZIP, 7z, TAR and layered tar.gz metadata
- [x] Stream one selected entry to an atomic file destination
- [x] Password and multi-volume callbacks
- [x] Versioned local IPC handshake and archive listing
- [x] Sequenced 64-KiB entry streaming over IPC
- [ ] Explicit cancellation for reusable IPC sessions
- [x] Unregistered native `IShellFolder2` COM skeleton
- [x] Validated relative PIDLs and immutable snapshot enumeration
- [x] Populate and validate shell snapshots through IPC in the isolated harness
- [x] Controlled host launch, cleanup, restart, and generation tests
- [x] Asynchronous archive-path activation for the production CLSID
- [x] Per-extension `SystemFileAssociations` junction and delegated folder open
- [x] Optional-interface probes fail before activation (notification-loop guard)
- [x] Process-wide versioned snapshot cache with 32-rebind loop regression test
- [x] Absolute PIDL identity for navigable archive subdirectories
- [x] Minimal read-only `IContextMenu3` with a default Open action
- [x] Site-aware relative child navigation through the active `IShellBrowser`
- [x] Asynchronous single-file extraction and normal Windows file activation
- [x] Delayed single-file clipboard transfer with virtual file descriptors and streams
- [x] Copy-command enablement through file-only `SFGAO_CANCOPY`
- [x] Canonical copy context-menu verb backed by `OleSetClipboard`
- [x] Delayed multi-file clipboard transfer within one archive directory
- [x] Recursive single-folder clipboard transfer with relative virtual paths
- [x] Preserve archive modification times in Unicode clipboard descriptors
- [x] Copy one nonempty folder together with selected sibling files
- [x] Copy multiple selected nonempty folders with per-file collision handling
- [x] Preserve explicit empty leaf folders without nonempty-folder descriptors
- [x] Copy-only drag completion formats with explicit move rejection
- [x] Visible and typed Date Modified metadata from archive timestamps
- [x] Bounded 256-entry/1-GiB batch extraction with rollback on failure
- [x] Production-like Explorer browse/open/copy path for layered tar.gz archives
- [x] TAR and TGZ entry-point regression coverage
- [x] Layered TAR.XZ/TXZ and TAR.ZST/TZST Explorer support
- [x] Layered TAR.BZ2/TBZ2/TBZ Explorer support
- [x] Layered TAR.BR Explorer support through a pinned Brotli decoder
- [x] Initial out-of-process password prompts for encrypted ZIP and 7z archives
- [x] Reversible opt-in per-user registration scripts (`-WhatIf` tested)
- [x] Per-user Control Panel applet and settings executable for format toggles
      and local diagnostics
- [x] Native extension icons, double-click associations and reversible settings
- [x] Localized sortable columns, property stores and Shellstyle selection details
- [x] Localized inner-item and archive-background context menus
- [x] Selected-item extraction through native destination and conflict dialogs
- [x] Complete recursive archive extraction including Unicode and empty folders
- [x] Full archive integrity testing with localized success/failure reporting

See `docs/architecture.md`, `docs/ipc-v1.md`, `docs/shell-safety.md`,
`docs/registration.md`, and `docs/licensing.md` before adding third-party source
code or enabling Explorer integration.

## License

ArchiveFolder is licensed under the GNU General Public License v3.0 or later
(`GPL-3.0-or-later`). Third-party components retain their respective licenses;
see `docs/licensing.md` and the license files below `third_party/`.
