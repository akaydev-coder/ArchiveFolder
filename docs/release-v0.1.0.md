# ArchiveFolder 0.1.0 – Initial Read-only Release

ArchiveFolder integrates supported archive formats as navigable folders in
Windows File Explorer while keeping archive parsing and decompression outside
`explorer.exe`.

## Highlights

- Native Explorer navigation, including same-window and QTTabBar workflows
- ZIP, 7z, TAR, CAB and the registered multi-format 7-Zip catalog
- Layered TAR.GZ, TAR.XZ, TAR.ZST, TAR.BZ2 and TAR.BR archives
- Password-protected and split/multi-volume archives
- File and folder opening, copy/paste and copy-only drag-and-drop
- Selected-item and complete archive extraction with native conflict handling
- Archive integrity testing
- Unicode paths, empty directories, timestamps, icons and localized metadata
- Per-user Control Panel settings and reversible registration

## Platform

- Primary tested target: Windows 10 22H2 x64, build 19045
- Windows 11 x64 is accepted by the package but has not received the same VM
  test depth as Windows 10
- Visual C++ does not need to be installed; the required runtime is app-local

## Installation

1. Extract the release ZIP to a permanent local directory.
2. Open 64-bit Windows PowerShell in that directory.
3. Run:

   ```powershell
   .\register-user.ps1 -ConfirmRegistration -BinaryDirectory .\bin -Confirm:$false
   ```

4. Validate the installation:

   ```powershell
   .\test-registration.ps1
   ```

The included `unregister-user.ps1` reverses the per-user registration.

## Important limitations

- This release is read-only: creating, adding, deleting, renaming or moving
  entries inside archives is not implemented yet.
- The binaries are not digitally signed, so Windows may display a security
  warning depending on local policy.
- Explorer extensions should be tested without competing archive shell
  extensions when diagnosing a problem.

## Verification

Asset: `ArchiveFolder-0.1.0-win10-x64.zip`

SHA-256: `C10103F6012E647FE26B721AA52B3A698351475959452331829E65E3BF81D640`

## Licensing

ArchiveFolder is GPL-3.0-or-later. Bundled third-party components retain their
respective licenses; the package includes the applicable 7-Zip and Brotli
notices.
