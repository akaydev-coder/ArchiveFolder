ArchiveFolder VM test (v39a - direct double-click associations)
==============================================================

Requirements:
- Windows 10/11 x64
- 64-bit Windows PowerShell
- No TC4Shell, QTTabBar, ExplorerPatcher, Windhawk or similar Explorer hooks
- No Visual C++ installation is required; the needed x64 runtime DLLs are
  included app-local in the bin folder.

1. Extract this ZIP to a permanent local folder in the VM.
2. Open 64-bit Windows PowerShell in the extracted folder.
3. Register for the current user:

   .\register-user.ps1 -ConfirmRegistration -BinaryDirectory .\bin -Confirm:$false

4. Validate every installed registry entry and COM activation:

   .\test-registration.ps1

   Expected:
   ArchiveFolder namespace registration is valid: ...\bin\ArchiveShell.dll

New v37d test: absolute ArchiveFolder navigation
------------------------------------------------

v37c identified SHParseDisplayName(::ArchiveFolder) returning E_INVALIDARG.
Windows 7 requires a registered Desktop namespace root for that absolute name.
v37d restores the root but hides it from both Desktop menu variants; archive
files remain the only user-facing entry points. Test sample.7z first.

New v38a test: icon integration
--------------------------------

1. Open ArchiveFolder Settings. The window, taskbar entry and executable must
   show the new yellow ArchiveFolder application icon instead of the generic
   Windows application icon.

2. Open the classic Control Panel. ArchiveFolder must show the same application
   icon, and opening the applet must still launch Settings.

3. In Settings select the enabled formats and press Apply. Explorer must use
   the matching embedded icons for at least these representative files:
   - sample.7z: 7Z icon
   - sample.zip: ZIP icon
   - sample.cab: CAB icon
   - sample.tar: TAR icon
   - sample.tar.gz or sample.tgz: GZ icon
   - sample.tar.xz or sample.txz: XZ icon
   - sample.tar.zst or sample.tzst: ZST icon

   Explorer may require reopening the folder after its icon cache receives the
   association-change notification.

4. Uncheck one test format and press Apply. Its former icon association must be
   restored (or removed if none existed before ArchiveFolder). Re-enable it and
   confirm that the ArchiveFolder format icon returns.

5. Regression: Browse with ArchiveFolder, Open, Copy and drag-and-drop must
   remain functional for sample.7z and sample.cab.

New v38b regression fixes
-------------------------

1. Keep the extracted v38b folder and this v38b ZIP beside each other on the
   Desktop. Browse the outer ArchiveFolder-VM-Test-20260810-v38b.zip itself.
   If IShellBrowser rejects that absolute PIDL, ArchiveFolder must transparently
   open it through the in-Explorer SHOpenFolderAndSelectItems fallback.

2. Format icons are now also supplied by a per-format ArchiveFolder IconHandler.
   This intentionally outranks the active ProgID's DefaultIcon without changing
   the default application. Verify 7Z, ZIP, CAB and TAR first, then the remaining
   enabled formats. Cache deletion should not be required after Apply and folder
   reopening.

3. Uncheck ZIP, press Apply and verify that the previous ZIP icon handler/icon
   returns. Re-enable ZIP and verify that ArchiveFolder's ZIP icon returns.

New v39a test: TC4Shell-style double-click
-------------------------------------------

The existing format checkboxes now control Explorer integration, icon and the
per-user ArchiveFolder.Archive double-click ProgID together. The new column
reports ArchiveFolder, Other/Andere or Blocked/Gesperrt.

1. Choose an unblocked format such as TAR, keep it checked and press Apply.
   Its Double-click column must change to ArchiveFolder. Double-click sample.tar:
   it must open directly as an ArchiveFolder namespace without using the
   context-menu Browse command.

2. Check ZIP and CAB and press Apply. If their column says ArchiveFolder,
   double-click both immediately. If it says Blocked/Gesperrt, Windows UserChoice
   currently outranks the per-user ProgID; continue with step 3.

3. With only the intended formats checked, click Force double-click /
   Doppelklick erzwingen and accept the explicit warning. This deletes the
   protected UserChoice keys for the selected formats and cannot recreate their
   old hashes automatically. ZIP and CAB must then report ArchiveFolder and
   open by double-click.

4. Uncheck TAR and press Apply. Its normal per-user ProgID from before v39a must
   be restored (or the ArchiveFolder override removed when none existed). Its
   Browse verb and format icon must also be removed as in v38b.

5. Re-enable TAR and verify double-click, Browse with ArchiveFolder, Open, Copy,
   drag-and-drop and the format icon once more. CPU and Explorer remain stable.

1. Restore .cab to the original Windows/native CAB association. 7-Zip must not
   be the per-user or system default for this decisive test.

2. Right-click sample.cab and choose "Browse with ArchiveFolder". Expected:
   - hello.txt is visible;
   - its item menu contains ArchiveFolder's Open and Copy commands;
   - the native item command "Extrahieren..." is absent;
   - double-click opens hello.txt successfully.

3. Copy hello.txt with Ctrl+C/Ctrl+V and drag-and-drop. Then repeat the normal
   browse regression with sample.7z, sample.zip and sample.tar.

4. Optional registry check:

   (Get-Item 'Registry::HKEY_CURRENT_USER\Software\Classes\SystemFileAssociations\.cab\shell\ArchiveFolder.Browse\command').GetValue('')

   Expected: the command names explorer.exe and contains /idlist,%I,%L.
   DelegateExecute must be {64CFE446-4B0E-4CC7-9BE2-D1762C301F91}.

New v36a test: CPIO, ar, DEB and CAB
------------------------------------

1. Open Settings. The table must now contain 20 rows. These four new rows must
   be checked and report Backend = Ja/Yes:

   .ar    Unix-ar-Archiv / Unix ar archive
   .cab   Cabinet-Archiv / Cabinet archive
   .cpio  Unix-CPIO-Archiv / Unix CPIO archive
   .deb   Debian-Paket / Debian package

2. Browse sample.cpio. Expected directly:
   - hello.txt
   - zsubdir

   Open zsubdir\nested.txt. Copy hello.txt and zsubdir together using
   Ctrl+C/Ctrl+V, then repeat by drag-and-drop. Contents and modification times
   must survive; Explorer and CPU remain stable.

3. Browse sample.ar and sample.deb. Both representative ar containers must show
   hello.txt and second.txt directly. Open and copy both files from each archive.

4. Browse sample.cab. It must show hello.txt, which must open, copy and drag
   successfully with the original contents and modification time.

5. In Settings, disable only .ar, .cab, .cpio and .deb and Apply. Their Backend
   column remains Ja/Yes, but their ArchiveFolder Explorer verbs disappear.
   Re-enable all four and confirm the verbs and browsing return.

6. Finally browse sample.7z and perform one ordinary copy as a regression check.

The previous UTF-8 and frontend tests remain optional regression coverage.

Prior v35b test: UTF-8 localization hotfix
------------------------------------------

New v35b test: German character encoding
-----------------------------------------

v35b explicitly compiles both frontend components as UTF-8. On a German UI,
open Settings and verify these strings in particular:

- Alle wählen
- Keine wählen
- Installation prüfen
- Diagnoseprotokoll öffnen
- Installationsordner öffnen
- Übernehmen
- Schließen

No replacement characters or sequences such as "Ã" may appear. The Backend
column intentionally remains Ja after an extension such as .rar is unchecked:
the checkbox controls Explorer registration, while Backend reports the reader
capability independently.

The display-scaling test is optional when the VM cannot change DPI. All other
v35 tests already passed and are optional regression coverage this round.

Prior v35a test: localized and resilient settings
--------------------------------------------------

1. Open Settings on a German Windows user interface. Window title, buttons,
   headings, status text, format descriptions and the Control Panel description
   must be German. On an English UI language the corresponding text must remain
   English. Archive extensions and product names are intentionally unchanged.

2. Open ArchiveFolder from Control Panel a second and third time while the
   first Settings window remains open.

   Expected: no duplicate Settings process or window is created. The existing
   window is restored and brought to the foreground.

3. If practical, set display scaling to 125% or 150%, sign out/in if Windows
   requires it, then reopen Settings. Text, checkboxes, list columns and buttons
   must remain sharp, visible and clickable without overlap or clipping.

4. Click "Backend aktualisieren" / "Refresh backend". ArchiveHost may appear
   briefly; all shipped rows must return Ja/Yes and the UI must stay responsive.

5. Optional failure/recovery test while Settings is open:
   - temporarily rename bin\ArchiveHost.exe;
   - refresh the backend: capability rows must become Nein/No without a hang;
   - restore ArchiveHost.exe and refresh again: all rows return Ja/Yes.

6. Recheck one .rar disable/apply/reopen/enable cycle and browse sample.7z.
   No association, Explorer, CPU or password-session regression is acceptable.

The v34 backend-status test and all archive tests are prior regression coverage
and optional this round.

Prior v34a test: backend-aware settings
----------------------------------------

1. Register and open ArchiveFolder from Control Panel as in the prior round.

2. The format table now has three visible columns:
   - Extension
   - Format
   - Backend

   Expected: every one of the 16 shipped rows has a readable description and
   Backend = Yes. The checkbox continues to represent only whether Explorer
   integration is enabled; it is not the backend capability indicator.

3. The right-hand status area must show:

   7-Zip: 26.02
   Brotli: 1.2.0

   and the correct per-user binary directory.

4. While opening Settings, ArchiveHost.exe may appear briefly to enumerate the
   actual formats exported by 7z.dll. It must terminate immediately afterward.
   ArchiveFolderSettings.exe and control.exe must never load 7z.dll themselves.

5. Disable .rar and .wim, Apply, close and reopen. Both rows must remain
   Backend = Yes but unchecked. Their Explorer verbs must be absent. Re-enable
   and Apply; the verbs and checkmarks must return.

6. Run Verify installation, open the folder and exercise sample.7z once while
   Settings remains open. No new CPU, Explorer or frontend regression is
   acceptable.

The v33 format-toggle test and all backend tests are prior regression coverage
and optional this round.

Prior v33a test: settings frontend
----------------------------------

1. Open the classic Windows Control Panel and locate "ArchiveFolder". Open it.
   If Windows does not refresh its applet list immediately, run this direct
   fallback once from the package directory:

   control.exe ".\bin\ArchiveFolder.cpl"

   Expected: ArchiveFolder Settings opens as a separate process. Closing the
   settings window must not close or destabilize Control Panel or Explorer.

2. Verify that all currently registered extensions are checked. The right side
   must show the per-user binary directory.

3. Clear only .rar and .wim, click Apply, then close and reopen Settings.

   Expected:
   - .rar and .wim remain unchecked;
   - all other formats remain checked;
   - "Browse with ArchiveFolder" is absent for .rar and .wim;
   - sample.7z and sample.zip still browse normally.

4. Check .rar and .wim again and click Apply. Reopen Settings and verify that
   both choices persisted and their Explorer integration returned.

5. Test "Select none", but do not click Apply. Close and reopen Settings.
   Expected: no association changed. This confirms that selection and applying
   are separate actions.

6. Test the three diagnostic buttons:
   - Verify installation reports success;
   - Open diagnostic log opens the current log when one exists (a normal
     Windows file-not-found message is acceptable before any log was created);
   - Open installation folder opens the package bin directory.

7. Keep Settings open while browsing and copying sample.7z once. CPU and both
   processes must remain unremarkable; the frontend must not load 7z.dll.

8. Run unregister-user.ps1 as documented below. ArchiveFolder must disappear
   from Control Panel after refresh and all frontend registration must be gone.
   Register once more if further testing is desired.

All v32 backend tests are prior regression coverage and optional this round.

Prior v32d test: archive-session recovery
-----------------------------------------

New v32d test: recovery after a missing volume
------------------------------------------------

This round focuses on recovery after the expected failure from v32c:

1. Keep all six sample-volume-password.7z.001 through .006 together.
2. Browse .001, open "Unlock archive" and enter:

   ArchiveFolder-Test-30

3. Temporarily move .003 away while the unlocked archive view remains open.
4. Try to copy hello.txt into an empty normal folder.

   Expected: no output is created and the live archive tree remains stable.

5. Restore .003, close the archive view and browse .001 again without
   restarting Explorer.

   Expected: ArchiveFolder shows "Unlock archive" and asks for the password
   again. The previous failed session must not be reused.

6. Enter the password and copy hello.txt, subdir and zsubdir together. Repeat
   with drag-and-drop into a second empty target.

   Expected: both transfers succeed completely without another prompt. No
   Explorer restart is needed; Unicode paths, empty folders, contents and
   modification times remain correct.

7. Optionally repeat the remove/fail/restore/reopen cycle once. Every reopened
   archive must recover through a fresh unlock and become fully usable again.

The remaining sections are prior regression coverage and optional this round.

Prior v32c test: live-view volume removal
-----------------------------------------

v32c keeps the namespace snapshot identity stable when Explorer reports that
a split volume changed while the archive view is open. This prevents old item
PIDLs from being interpreted against a replacement error tree.

The focused retest is step F below. Steps A-E already passed in v32b and are
optional regression coverage for this round.

Reusable password session test
------------------------------

v32b corrected the streamed data-frame decoding that made file opening,
Ctrl+C/Ctrl+V and drag-and-drop fail immediately in v32a. It also scopes the
cached authentication to live archive views instead of the Explorer process.

A. Browse sample-volume-password.7z.001 and explicitly open "Unlock archive".
   Enter:

   ArchiveFolder-Test-30

   Expected: one password prompt and the complete archive tree.

B. Without closing that archive view, perform these as separate actions:
   - open hello.txt;
   - open subdir\unicode-äöü.txt;
   - copy hello.txt using Ctrl+C/Ctrl+V;
   - copy subdir in a second Ctrl+C/Ctrl+V operation;
   - drag zsubdir into a third normal folder.

   Expected: no further password prompt in any of those actions. Contents,
   Unicode paths, empty folders and modification times must remain correct.

C. While the first archive view remains open, open a second Explorer view of
   the same unchanged archive and copy second.txt. Expected: both live views
   share the authenticated archive session; no additional prompt appears.

D. Close every Explorer view of this archive, wait briefly, then browse it
   again and open Unlock archive. Expected: the password is requested again.
   It was held only inside the previous isolated ArchiveHost process and was
   never persisted. If Explorer retains a view unusually long, restart Explorer
   once to force the same lifecycle boundary.

E. Cancel this fresh initial Unlock prompt. Expected: the locked status remains,
   no reusable session is published and no output file/folder is created.

F. Unlock again, then temporarily move sample-volume-password.7z.003 away while
   the view remains open and try a copy. Expected: the operation fails without
   a partial target. Restore the volume and reopen the archive afterward.

Observe ArchiveHost.exe, explorer.exe and the password dialog throughout.
Explorer must remain responsive and CPU use must settle after every action.

The remaining numbered tests below are prior regression coverage and optional
for this v32a round.

Prior v31a test: split ZIP
-------------------------

A. Keep sample-volume.zip.001 through sample-volume.zip.011 together. Browse
   sample-volume.zip.001 with ArchiveFolder.

   Expected directly in the root:
   - subdir
   - zsubdir
   - hello.txt
   - second.txt

B. Open subdir\unicode-äöü.txt and zsubdir\nested.txt. Copy hello.txt plus both
   folders together using Ctrl+C/Ctrl+V, then repeat using drag-and-drop.
   Contents, Unicode path and modification times must survive.

C. Close the archive view, move sample-volume.zip.004 away and reopen .001.
   No partial tree may be published. Restore .004, open the archive, then move
   .004 away while the view remains open and try copying subdir from that stale
   view. Preflight must fail without creating subdir in the target.

D. Restore .004 and move only the final sample-volume.zip.011 away. Reopen
   .001. The missing ZIP end record must be rejected without a partial tree.

E. Restore all files and perform one final successful mixed copy. CPU and all
   Explorer windows must remain unremarkable.

5. Keep all four files below together in the same directory:

   sample-volume.7z.001
   sample-volume.7z.002
   sample-volume.7z.003
   sample-volume.7z.004

6. Use "Browse with ArchiveFolder" on sample-volume.7z.001.

   Expected directly in the root:
   - subdir
   - zsubdir
   - hello.txt
   - second.txt

7. Open subdir\unicode-äöü.txt and zsubdir\nested.txt.

8. Copy hello.txt and both folders with Ctrl+C/Ctrl+V into a normal folder.
   Repeat the mixed transfer by drag-and-drop. The Unicode filename, contents
   and modification times must survive.

9. First open the complete sample-volume.7z.001 once, then close its Explorer
   window. Temporarily move sample-volume.7z.003 away and reopen .001. Repeat
   once by moving both .003 and .004 away.

   Expected in both cases: ArchiveFolder must invalidate the previously cached
   tree and reject the incomplete set before publishing any entries.

   Also leave an already-open complete view open, move .003 away, then try to
   copy subdir from that stale view. The transfer preflight must fail before
   creating subdir in the target. Restore all volumes afterward.

10. Keep all six sample-volume-password.7z.001 through .006 files together and
    browse .001. It must first show "Unlock archive" without prompting during
    context-menu hover. Open Unlock archive and enter:

    ArchiveFolder-Test-30

    Expected: the same six entries as the unencrypted split archive.

11. Copy subdir into an empty normal folder. When the password prompt appears,
    leave it open for at least 45 seconds and use another Explorer window.

    Expected:
    - the prompt remains open beyond the former 30-second limit;
    - other Explorer windows remain responsive;
    - cancelling creates neither subdir nor unicode-äöü.txt in the target.

12. Repeat with zsubdir via drag-and-drop and cancel the password prompt.
    Expected: neither zsubdir nor nested.txt appears in the target.

13. In one operation, select subdir, zsubdir and hello.txt together and copy
    them to an empty target with the correct password.

    ArchiveFolder-Test-30

    Expected: exactly one prompt for this combined transfer, then complete
    contents. No second prompt may appear for the individual entries while
    Windows consumes the staged streams.

    Start a second, separate copy afterward. One new prompt for that new
    transfer is currently expected. Please distinguish this from multiple
    prompts inside the same combined transfer in the test result.

    Note: during Ctrl+C/Ctrl+V the Windows clipboard contains the virtual
    archive transfer, not password text. Pasting a password from that same
    clipboard is therefore not expected; type it for this test.

14. Regression:

    - Open sample.7z. It is intentionally unencrypted and must open directly
      without an Unlock item or password prompt.
    - Open sample-password-files.7z. It uses the older password
      ArchiveFolder-Test-29 and must prompt only through the explicit
      Unlock archive action.

15. If anything differs, collect the COM callback trace:

   .\collect-diagnostics.ps1

   If no log exists, Explorer did not reach ArchiveFolder's class factory.

If no window appears, immediately export the newest Explorer dump from:
%LOCALAPPDATA%\CrashDumps

Remove the registration before deleting or moving this folder:

   .\unregister-user.ps1 -ConfirmRemoval -Confirm:$false

This registration is per-user and does not replace default file associations.
