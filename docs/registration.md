# Per-user Explorer registration

ArchiveFolder ships reversible opt-in scripts. They never run during build or
tests, require an explicit confirmation switch, write only below
`HKEY_CURRENT_USER`, and do not replace the default application for any file
type.

The registration adds a **Browse with ArchiveFolder** verb and a per-user shell
junction below `SystemFileAssociations\.<extension>\CLSID` for a conservative
set of archive extensions. The verb uses Windows' folder `DelegateExecute`
handler, the same arrangement used by the built-in CompressedFolder. Explorer
therefore resolves the selected file as an actual namespace junction and passes
its filesystem PIDL to `IPersistFolder::Initialize`. It does not depend on
Explorer's fragile command-line parsing and does not replace a file type's
default ProgID or `UserChoice`. Microsoft documents `SystemFileAssociations` as
the stable, lower-priority location for shared verbs and association metadata:

- <https://learn.microsoft.com/windows/win32/shell/app-registration#registering-verbs-and-other-file-association-information>
- <https://learn.microsoft.com/windows/win32/shell/reg-shell-exts>
- <https://learn.microsoft.com/windows/win32/shell/nse-implement>

Explorer can instantiate the folder repeatedly while reacting to a namespace
change notification. ArchiveFolder therefore caches snapshots process-wide by
normalized archive path, size, modification time, host and codec library. Only
the first instance can launch `ArchiveHost` and publish `SHCNE_UPDATEDIR`;
subsequent instances reuse the same immutable snapshot without notifying again.
The cache is capped at 64 archive versions per Explorer process.

## Preview without changing the registry

```powershell
.\scripts\register-user.ps1 -ConfirmRegistration -WhatIf
.\scripts\unregister-user.ps1 -ConfirmRemoval -WhatIf
```

## Register for the current user

Build Release first, keep that binary directory in place, and then run:

```powershell
.\scripts\register-user.ps1 -ConfirmRegistration
```

PowerShell presents its own high-impact confirmation in addition to the
required switch. Extensions can be restricted explicitly:

```powershell
.\scripts\register-user.ps1 -ConfirmRegistration `
  -Extensions '.7z', '.zip', '.tar', '.gz'
```

The script registers the native x64 DLL with `ThreadingModel=Apartment`, marks
the namespace root as a browsable folder with subfolders, registers the
Browsable Shell Extension component category and an ArchiveFolder-owned ProgID,
records the exact extensions it added, and sends `SHCNE_ASSOCCHANGED`. It does
not call `regsvr32`, because the DLL intentionally has no self-registration
exports.

Validate the live COM registration without opening Explorer:

```powershell
.\scripts\test-registration.ps1
```

## Remove registration

```powershell
.\scripts\unregister-user.ps1 -ConfirmRemoval
```

The removal script deletes ArchiveFolder's CLSID, marker, owned ProgID, and named
browse verb. For every per-user extension CLSID it changed, it first verifies
that the value is still owned by ArchiveFolder and then restores the captured
prior value (or removes only its own override). It leaves extension defaults,
other ProgIDs, default verbs, and other applications untouched. Explorer processes that already loaded a DLL may retain it until
their normal exit; signing out is the cleanest way to end such an existing
process before moving or deleting the binaries.

## Prototype boundary

This remains a read-only prototype. Copy/paste, drag-and-drop, write support,
password prompts, and multi-volume archives are not registered or advertised.
The scripts have been syntax- and `-WhatIf`-tested, but this development run did
not activate the live Explorer registration automatically.
