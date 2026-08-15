ArchiveFolder 0.1.0 (Initial read-only release for Windows 10 x64)
============================================================

Requirements:
- Windows 10/11 x64
- 64-bit Windows PowerShell
- No TC4Shell, QTTabBar, ExplorerPatcher, Windhawk or similar Explorer hooks
- No Visual C++ installation is required; the needed x64 runtime DLLs are
  included app-local in the bin folder.

Release status:
- Initial stable read-only release
- Tested primarily on Windows 10 22H2 (build 19045) x64
- Archive creation and modification are not included yet
- The binaries are not digitally signed
- Installation is per-user and reversible through the included PowerShell
  registration scripts

When upgrading from v40a, run its unregister-user.ps1 first. v40a initially
registered all 80 catalog entries; the clean removal is required to measure
v40b's reduced 20-format registration path and avoids leaving v40a-only test
associations behind.

1. Extract this ZIP to a permanent local folder in the VM.
2. Open 64-bit Windows PowerShell in the extracted folder.
3. Register for the current user:

   .\register-user.ps1 -ConfirmRegistration -BinaryDirectory .\bin -Confirm:$false

4. Validate every installed registry entry and COM activation:

   .\test-registration.ps1

   Expected:
   ArchiveFolder namespace registration is valid: ...\bin\ArchiveShell.dll

New v41b focused regression
---------------------------

v41b changes the archive DelegateExecute command from SBSP_NEWBROWSER to
SBSP_SAMEBROWSER. Double-click and "Browse with ArchiveFolder" now ask the
active Windows 10 Explorer browser to navigate the current window/tab instead
of deliberately creating another Explorer window. Internal subdirectory
navigation already used the same-window flag and remains unchanged.

Focused test:
1. Open a normal folder containing sample.7z, sample.zip, sample.cab and
   sample.tar.gz in one Explorer window.
2. Double-click sample.7z. The same Explorer window must show its contents;
   no additional Explorer window may appear.
3. Navigate Back and use "Browse with ArchiveFolder" on sample.zip. It must
   again reuse the same window.
4. Repeat with sample.cab and sample.tar.gz, including Back/Forward navigation.
5. Enter and leave archive subdirectories. They must stay in the same window.
6. With QTTabBar enabled, confirm its configured same-window/tab policy is
   still respected and no duplicate native Explorer window appears.
7. Briefly verify Open, Copy, Extract, Extract all and Test archive to exclude
   regressions. Observe Explorer CPU and diagnostic.log for loops or crashes.

SHOpenFolderAndSelectItems remains only a defensive fallback when Explorer does
not provide an active IShellBrowser site. Normal registered double-click and
context-menu invocations are expected to take the same-window path.

Previous v41a consolidated regression
--------------------------------------

v41a consolidates the confirmed v40z read-only feature set. No new Explorer
behavior is introduced. The automated integration suite is now fully green
across the COM folder, IPC and launcher paths, layered TAR formats, extraction,
password/session recovery, menus and registration scripts. Two stale smoke
expectations were corrected: real archives may expose a real compression method
instead of the synthetic Store fallback, and every remotely loaded fixture uses
its real subdir name in compound PIDL tests.

Recommended VM regression:
1. Register v41a and run test-registration.ps1.
2. Repeat one browse/open/copy/drag scenario with sample-multi.zip.
3. Run selected Extract, Extract all and Test archive once.
4. Briefly verify sample.tar.gz, a password archive and corrupt-sample.7z.
5. Verify localized columns, Shellstyle details, icons, menus and status text.
6. Confirm stable Explorer CPU and no remaining per-test temporary directory.

If this compact parcours remains green, v41a is the frozen read-only baseline
for the upcoming transactional archive-writing milestone.

Previous v40z localization regression
--------------------------------------

v40z localizes the synthetic status items rendered inside failed or locked
archive views. German Windows now displays "Archiv konnte nicht geöffnet
werden", "Beschädigtes, unvollständiges oder nicht unterstütztes Archiv",
"Archiv entsperren" and "Kennwort erforderlich". Backend error tokens remain
language-neutral internally and in diagnostics.

Focused retest:
1. Open corrupt-sample.7z and verify the German status name and description.
2. Open a password archive and cancel the prompt; verify the German unlock
   status text, then unlock it through its default Open action.
3. Run Archiv testen on one intact archive and verify the successful localized
   result remains unchanged.

The English "Filter by..." box or "in this folder" wording supplied by a
third-party shell style/QTTabBar is outside ArchiveFolder's status item.

Previous v40y integrity test
----------------------------

v40y adds "Archiv testen" / "Test archive" beside Extract all in the archive
background context menu. The command fully decompresses every file through the
isolated ArchiveHost, removes its private temporary test directory afterwards,
and displays a localized success or failure result. The archive is never
modified and no tested files are committed to a user destination.

Focused test:
1. Open sample-multi.zip, right-click an empty area and verify both background
   commands: "Alles extrahieren..." and "Archiv testen".
2. Run Archiv testen. A localized success dialog must appear and Explorer must
   remain responsive. No destination picker is involved.
3. Repeat with sample.tar.gz and sample.7z. All must report success.
4. Open sample-password-files.7z, unlock it with its documented password, then
   run Archiv testen. It must use the unlocked session and report success.
5. Cancel an archive password prompt and inspect its status-only view. The
   background menu must not advertise unusable extraction/test commands.
6. Optional failure regression: open a disposable copy of sample-multi.zip,
   replace or truncate that copy while its view remains open, then run Archiv
   testen. A localized failure dialog is expected; Explorer must not crash or
   loop. Reopen an intact archive afterwards and verify normal operation.
7. Check %TEMP%\ArchiveFolder\Test after each completed dialog. No per-test
   GUID directory may remain (the parent directory itself may exist).

The smoke suite verifies both background commands and their stable canonical
verbs extractall and testarchive without opening interactive dialogs.

IMPORTANT: Restart Explorer after registering v40t.

1. Unregister v40s, register v40t, and restart Explorer.
2. Open sample.tar and select hello.txt. In the upper Shellstyle area (matching
   screenshots/tc4shell.jpg), verify type, size, packed/allocated size,
   encryption state and modified date now appear beneath/beside the item name.
3. Repeat with a folder, then hello.txt plus another file. Selection and totals
   must update without extraction, delays or CPU spikes.
4. Right-click hello.txt, a subfolder and a multi-selection. Visible commands
   must be Öffnen and/or Kopieren on German Windows; activation and clipboard
   behavior must remain unchanged.
5. Repeat briefly in sample.7z, sample-multi.zip and sample.cab.
6. If the Shellstyle area remains empty, collect diagnostics immediately; test
   both selecting with mouse and keyboard.
7. Confirm sorting, columns, icons, navigation, opening and copying remain
   unchanged.

New v40s focused regression
---------------------------

ArchiveFolder now exposes an immutable IPropertyStore for inner archive items
through both Windows 10 Shell paths: GetUIObjectOf and BindToStorage. Explorer's
Details pane can consume metadata without extracting content or starting an
associated application.

Single selections provide name, native type, size, compressed size, encrypted
state, ratio, modified time and method where available. Multiple file
selections provide a localized selected-item count, aggregate size and packed
size, aggregate ratio/encryption state and a common or mixed method value.
Writes and Commit are explicitly denied.

The COM suite verifies both property-store acquisition paths, completeness,
deep-copied values, read-only behavior, localized multi-selection count and the
exact aggregate size of hello.txt plus second.txt.

IMPORTANT: Restart Explorer after registering v40s.

1. Unregister v40r, register v40s, and restart Explorer.
2. Open sample-multi.zip and enable Ansicht/View > Detailbereich/Details pane
   (Alt+Shift+P on standard Windows 10 Explorer).
3. Select hello.txt alone. Verify its name, Textdokument type, size, packed
   size, date, encryption state, ratio and Deflate method where Explorer shows
   the corresponding property.
4. Select second.txt, then hello.txt plus second.txt. Verify the selection count
   and aggregate size are updated without opening or extracting either file.
5. Select subdir/zsubdir and entries inside zsubdir. The pane must update without
   hangs, CPU spikes or an extraction/password prompt.
6. Repeat briefly in sample.7z, sample.tar and sample.cab, including TAR Store.
7. Confirm sorting, columns, icons, navigation, opening and copying remain
   unchanged.

New v40r focused regression
---------------------------

CompareIDs previously ignored Explorer's requested column and always compared
snapshot names. v40r implements native ascending/descending sorting for all
eight columns: Name, Type, Compressed size, Encrypted, Size, Ratio, Date
modified and Method. Explorer reverses the result for descending order.

Directories remain grouped before files for every ascending sort. Missing
metadata has deterministic placement, equal values fall back to the localized
natural filename order, and canonical identity comparisons remain independent
of the visible sort column. Stable property keys and persisted folder PIDLs let
Explorer retain its chosen columns, widths and sort state across archive
subfolders and revisits.

The async COM suite now tests directory grouping, both distinct values and
name tie-breaking across all eight columns, canonical comparison and rejection
of an unsupported ninth column.

IMPORTANT: Restart Explorer after registering v40r.

1. Unregister v40q, register v40r, and restart Explorer.
2. Open sample-multi.zip in Details view.
3. Click each visible column twice. Verify ascending and descending order for
   Name, Type, Compressed size, Encrypted, Size, Ratio and Date modified.
4. Enable Method/Methode and test it in both directions as well.
5. Verify folders remain grouped and equal values use names as a stable
   secondary order; no rows may jump randomly between repeated clicks.
6. Resize/reorder columns, enter zsubdir, go Back/Forward and reopen the archive.
   Verify Explorer retains the chosen layout and sort state.
7. Repeat a shorter Size/Date/Method test in sample.7z, sample.tar and sample.cab.
8. Icons, localized captions, opening, copying and CPU behaviour must remain
   unchanged.

New v40q focused regression
---------------------------

v40p proved that the source and DLL contain valid Unicode, but Windows 10 still
rendered the two private captions Komprimierte Größe and Verhältnis incorrectly
in the VM. v40q removes source-file encoding from the equation completely: all
non-ASCII code points in private Shell captions are constructed with explicit
Unicode escapes. Each caption returned to Explorer is now also written to the
diagnostic log.

On a German Windows UI the COM smoke test requires the exact UTF-16 strings
Komprimierte Größe and Verhältnis, in addition to rejecting mojibake and
replacement characters.

IMPORTANT: Restart Explorer after registering v40q.

1. Unregister v40p, register v40q, and restart Explorer.
2. Delete the old diagnostic log.
3. Open sample.7z, sample.tar and sample.cab in Details view.
4. Confirm Komprimierte Größe and Verhältnis contain correct Umlauts.
5. If either caption is still wrong, collect diagnostics immediately; the log
   now records the exact caption returned by ArchiveFolder.
6. Confirm TAR method Store and all earlier icon/navigation/copy tests remain
   correct.

New v40p focused regression
---------------------------

The v40o German archive-specific column captions were compiled without an
explicit source encoding. v40p builds ArchiveShell with /utf-8, preserving
Umlauts in Komprimierte Größe, Verschlüsselt, Verhältnis and Änderungsdatum.

7-Zip reports an empty per-entry method for plain TAR files. v40p presents
regular files without a reported method as Store; directories remain empty.
The smoke suite now rejects common mojibake/replacement characters in all eight
captions and directly verifies the Store fallback.

IMPORTANT: Restart Explorer after registering v40p.

1. Unregister v40o, register v40p, and restart Explorer.
2. Open sample.7z, sample.tar and sample.cab in Details view.
3. Confirm every German caption contains correct Umlauts and no sequences such
   as Ã, Â or replacement characters.
4. Enable Methode through the column-header menu. sample.tar files must show
   Store; its directories must keep the method cell empty.
5. Confirm the existing method values in 7z/CAB remain unchanged.
6. Icons, types, navigation, opening, copying and CPU behaviour must remain
   unchanged.

New v40o focused regression
---------------------------

ArchiveFolder now exposes a complete eight-column catalog to Explorer: Name,
Type, Compressed size, Encrypted, Size, Ratio, Date modified and Method.
Windows System property keys provide native captions and formatting wherever
available; archive-specific captions follow the current Windows UI language.
Folder and file type text is resolved through the local Windows Shell, so a
German VM shows Dateiordner/Textdokument rather than Folder/Archive item.

The first seven columns are enabled by default. Method is available through the
column-header context menu / More... dialog. The smoke suite enumerates every
column, validates its state and localized non-empty caption, and verifies the
catalog terminator.

IMPORTANT: Restart Explorer after registering v40o.

1. Unregister v40n, register v40o, and restart Explorer.
2. Open sample-multi.zip in Details view.
3. Confirm localized headers and values for all seven default columns.
4. Right-click the column header and confirm Method/Methode is available; add
   it and verify file methods are displayed.
5. Confirm folders show Dateiordner and .txt files show the VM's native .txt
   type name (normally Textdokument on German Windows).
6. Repeat in zsubdir and briefly in sample.7z, sample.tar and sample.cab.
7. Icons, navigation, opening, copying and CPU behaviour must remain unchanged.

New v40n focused regression
---------------------------

The v40m SOLL/IST comparison showed that returning pre-extracted HICON handles
does not reproduce Explorer's native sizing and rendering reliably. v40n now
returns the real icon resource path and resource index instead. Explorer owns
DPI scaling, transparency, size selection and icon caching just as it does for
normal filesystem items.

Folders resolve through Windows' SIID_FOLDER stock icon. Files resolve through
the current per-machine/per-user DefaultIcon association for their extension,
with SIID_DOCNOASSOC as the native fallback. The smoke test verifies that both
resource locations can be extracted by the Windows Shell.

IMPORTANT: Restart Explorer after registering v40n.

1. Unregister v40m, register v40n, and restart Explorer.
2. Compare sample-multi.zip with screenshots\soll.jpg in Details view.
3. Verify subdir/zsubdir and zsubdir\empty at small, medium and large sizes.
4. Verify hello.txt, second.txt, nested.txt and unicode-äöü.txt all use the
   current Windows .txt association icon consistently.
5. Navigation, opening, copying and CPU behaviour must remain unchanged.

New v40m focused regression
---------------------------

ArchiveFolder now supplies IExtractIconW for every normal inner item. Virtual
directories use the native Windows folder icon. Files use the icon associated
with their actual extension on the current machine; unknown extensions retain
Windows' generic file icon. Icon lookup uses file attributes only and never
extracts archive contents or starts the associated application.

The COM smoke suite verifies both large and small icon extraction for an inner
folder and an inner file.

IMPORTANT: Restart Explorer after registering v40m.

1. Unregister v40l, register v40m, and restart Explorer.
2. Open sample.7z. subdir must display the normal Windows folder icon.
3. hello.txt must display the VM's currently associated .txt icon.
4. Enter subdir. unicode-äöü.txt must display the same .txt icon.
5. Open sample-multi.zip. zsubdir and zsubdir\empty must be folder icons;
   nested.txt must use the .txt association icon.
6. Check small, list, details and large-icon views. Names, navigation, opening
   and copying must remain unchanged and CPU usage must remain normal.

New v40l focused regression
---------------------------

The v40k diagnostic log exposed the remaining blank-artifact cause: Explorer
asks the namespace root for the display name of a compound relative PIDL
(archive-root + directory/item). The archive-root decoder accepted the first
segment and silently ignored the remainder, so the request was answered as if
it referred to the archive file itself.

v40l separates permissive first-segment decoding (used only while binding) from
strict single-item decoding. GetDisplayNameOf now binds and delegates compound
PIDLs segment by segment. The automated async COM test calls the namespace root
with archive-root + directory directly and verifies that the returned name is
the directory, not the archive.

IMPORTANT: Restart Explorer after registering v40l.

1. Unregister v40k, register v40l, and restart Explorer.
2. Delete the old diagnostic log.
3. Open sample.7z and enter subdir. Only unicode-äöü.txt may appear; no blank
   artifact is allowed.
4. Open sample-multi.zip and enter zsubdir. Only empty and nested.txt may
   appear, both with visible names and the correct folder/file kind.
5. Repeat with sample.tar and sample.cab, including every available subfolder.
6. Verify opening and copying one inner file and Back/Forward navigation.

New v40k focused regression
---------------------------

The complete v40j trace proves that compound PIDL navigation reaches the
correct inner nodes and enumerates the correct entries. Windows 10 nevertheless
renders those entries as blank, typeless artifacts because ArchiveFolder
delegated their core property-system values to filesystem association lookup.
Virtual descendants have no filesystem association capable of supplying them.

v40k returns ItemNameDisplay, ItemName, FileName, ItemTypeText and Size directly
from the archive snapshot. The compound-descendant regression now checks both
IShellFolder2 property values and classic details-view names inside the bound
directory. Diagnostics identify every requested property key and details
column.

IMPORTANT: Restart Explorer after registering v40k.

1. Unregister v40j, register v40k, and restart Explorer.
2. Delete the old diagnostic log.
3. Open sample.7z and enter subdir.
4. The child must visibly be named unicode-äöü.txt and have a file type.
5. Open sample-multi.zip and enter zsubdir. Both empty and nested.txt must have
   visible names; empty must render as a folder.
6. Repeat briefly with sample.tar and sample.cab.
7. Open and copy one inner file and verify Back/Forward navigation.

New v40j focused regression
---------------------------

v40i began accepting Explorer's compound archive-root + directory PIDL, but
stored the entire compound PIDL as the archive-root identity before recursively
appending the directory once more. The resulting absolute identity contained
archive/subdir/subdir. Explorer entered a malformed view whose enumerated
entries appeared as nameless file/folder artifacts and could not navigate
further.

v40j persists exactly one PIDL segment per bound folder. Its regression test
now verifies the complete absolute descendant identity, enumerates the bound
directory and requires a non-empty visible child name.

IMPORTANT: Restart Explorer after registering v40j.

1. Unregister v40i, register v40j, and restart Explorer.
2. Delete the old diagnostic log.
3. Open sample.7z and enter subdir by double-click and context-menu Open.
4. Confirm unicode-äöü.txt has its proper visible name and opens normally.
5. Repeat with sample-multi.zip, sample.tar and sample.cab.
6. Enter deeper directory levels where available and test Back/Forward.
7. Confirm ordinary file Open and copy remain functional.

New v40i focused regression
---------------------------

The v40h trace exposed the actual navigation input: when Explorer opens an
inner directory it can pass archive-root + directory as one compound relative
PIDL. ArchiveFolder's archive-root decoder incorrectly required the first
segment to be followed immediately by the PIDL terminator. It therefore
rejected every archive-root that had a child remainder before recursive
BindToObject could run.

v40i validates the first archive-root SHITEMID independently and then binds all
remaining directory segments recursively. The automated smoke suite now
contains this exact compound-PIDL regression. Diagnostics also record every
BindToObject entry, resolved directory and persisted absolute identity.

IMPORTANT: Restart Explorer after registering v40i.

1. Unregister v40h, register v40i, and restart Explorer.
2. Delete the old diagnostic log.
3. Open sample.7z and enter subdir by double-click.
4. Return with Back, then enter subdir using context-menu Open.
5. Repeat briefly with ZIP, CAB and TAR.
6. For a deeper image/archive, enter at least two directory levels and use
   Back/Forward once.
7. Confirm ordinary file Open and copy still work.

New v40h focused regression
---------------------------

v40g proved that Explorer requests and receives the correct absolute archive
parsing name. The remaining difference against the supplied TarFolder shell
framework is attribute semantics: TarFolder marks virtual directories as both
SFGAO_FILESYSANCESTOR and SFGAO_STORAGEANCESTOR. ArchiveFolder previously
omitted both, so Windows 7 could treat the entry as browsable content without
accepting it as a navigable hierarchy node.

v40h aligns both the registered namespace root and every virtual directory
with those ancestor flags. Items remain virtual and do not claim
SFGAO_FILESYSTEM. Attribute diagnostics now include node ID and item name, so
archive-root and inner-directory queries can be distinguished unambiguously.

IMPORTANT: Restart Explorer after registering v40h.

1. Unregister v40g, register v40h, and restart Explorer.
2. Delete the old diagnostic log.
3. Open sample.7z and enter subdir by double-click.
4. Return with Back, then enter it using context-menu Open.
5. Repeat briefly with ZIP, CAB and TAR.
6. If navigation still fails, collect diagnostics immediately after the
   double-click. The GetAttributesOf line must include item=subdir.

New v40g focused regression
---------------------------

v40f proved that Explorer accepts and uses IPersistIDList, but it still never
submitted the selected inner directory to BindToObject. GetDisplayNameOf was
returning only the visible filename even when Explorer requested a canonical
SHGDN_FORPARSING name. For an archive-root PIDL that discarded the absolute
archive path, so a later child identity could collapse back to the root.

v40g preserves the absolute archive path for parsing requests and constructs
canonical child parsing names from the current namespace PIDL. Normal visible
labels remain unchanged. Diagnostic logging now records every parsing-name
request, its flags, parent lookup result and returned name.

IMPORTANT: Restart Explorer after registering v40g.

1. Unregister v40f, register v40g, and restart Explorer.
2. Delete the old diagnostic log.
3. Open sample.7z and enter subdir by double-click.
4. Return with Back, then enter it using context-menu Open.
5. Repeat with ZIP, CAB and TAR.
6. Confirm ordinary file Open and copy operations remain functional.
7. If a directory still does not open, collect diagnostics immediately after
   one attempted double-click; retain the new GetDisplayNameOf lines.

New v40f focused regression
---------------------------

The v40e log proved that Explorer repeatedly queried IPersistIDList while
recreating the archive root, but ArchiveFolder exposed only IPersistFolder3.
Both the TarFolder and ADFView reference namespace implementations expose both
contracts. v40f adds IPersistIDList and keeps its PIDL identity synchronized
with IPersistFolder2/3.

IMPORTANT: Restart Explorer after registering v40f so that the new in-process
DLL is loaded.

1. Unregister v40e, register v40f, and restart Explorer.
2. Delete the old diagnostic log.
3. Open sample.7z, then enter subdir by double-click and context-menu Open.
4. Return with Back and enter subdir again.
5. Repeat with ZIP, CAB, TAR and one nested compressed TAR archive.
6. Repeat with the UDF ISO and readable VMDK partition where available.
7. Confirm ordinary file Open and copy operations remain functional.
8. If navigation still fails, collect diagnostics immediately after one
   double-click. The log now records IPersistIDList SetIDList/GetIDList calls.

New v40e focused regression
---------------------------

v40d confirmed that Explorer correctly asks whether inner archive folders are
filesystem objects and ArchiveFolder correctly answers no. The missing step was
association lookup for those virtual folders: without it Explorer could not
resolve the standard Folder Open verb and never dispatched navigation.

v40e exposes PKEY_SFGAOFlags and forwards other association property requests
through AssocGetDetailsOfPropKey. Inner folders remain virtual, read-only and
browsable while inheriting the standard Folder association.

IMPORTANT: ArchiveShell.dll runs inside explorer.exe. After registering v40e,
restart Explorer before testing; otherwise Windows continues executing the
previous DLL already loaded in memory.

1. Unregister the previous package, register v40e, then restart Explorer.
2. Delete the old diagnostic log if present.
3. Open sample.7z and double-click subdir. Return with Back and repeat using
   context-menu Open.
4. Repeat with ZIP, CAB, TAR and a nested compressed TAR archive.
5. Repeat within the UDF ISO and the readable flat VMDK/NTFS partition.
6. Confirm file Open, Ctrl+C/Ctrl+V and copy-only drag/drop still work.
7. Watch CPU usage and collect diagnostics if any folder fails.

New v40d focused regression
---------------------------

Explorer may call GetAttributesOf with an input mask of zero to request all
supported attributes. Earlier builds intersected that zero with the result and
therefore returned zero: folders remained visible but lost SFGAO_FOLDER and
SFGAO_BROWSABLE, so no double-click navigation was dispatched at all.

1. Open sample.7z and double-click subdir. Repeat using context-menu Open.
2. Repeat with ZIP, CAB, TAR and a nested compressed TAR archive.
3. Repeat within the UDF ISO and the readable flat VMDK/NTFS partition.
4. Test Back/Forward navigation and at least two nested folder levels.
5. Confirm file Open, Ctrl+C/Ctrl+V and copy-only drag/drop still work.
6. Watch CPU usage and collect diagnostics if any folder still fails. New log
   entries show the requested and returned attribute masks for direct proof.

New v40c regression test
------------------------

v40b proved that Explorer supplies archive-root and inner-folder segments in
one PIDL. ArchiveFolder activated the archive root but silently discarded the
remaining segments. v40c binds every segment recursively.

1. Open sample.7z by direct double-click. Double-click subdir, then return with
   Back. Repeat using the folder's context-menu Open command.

2. Repeat with sample.zip, sample.cab, sample.tar and one nested compressed TAR.
   Both root folders and deeper nested folders must open normally.

3. Open the UDF ISO from v40b. Enter several directories and open/copy a small
   file. The full UDF tree must remain visible.

4. Open the flat VMDK which displayed the Microsoft reserved and NTFS basic
   data partitions. Enter the NTFS partition and traverse at least two folder
   levels. Copy a small file if one is available; the image remains read-only.

5. Observe CPU usage during navigation. There must be no rebind loop, hang or
   repeated jump back to the archive root. Then run the established copy,
   drag/drop and ordinary archive regression checks.

New v40b regression test
------------------------

1. Registration now installs only the 20 proven default formats initially.
   Measure the registration command subjectively; it should complete much
   faster than v40a. The complete 80-format catalog remains visible in
   Settings and additional formats are registered only when Apply is pressed.

2. Open sample.7z, sample.zip, sample.cab and one nested TAR format. In every
   archive double-click its first directory and use Open from its context menu.
   The view must enter the directory instead of remaining at the archive root.

3. Repeat directory navigation from both an Explorer window opened by direct
   double-click and one opened by Browse with ArchiveFolder. Test root and a
   nested directory, and watch CPU usage for loops or hangs.

4. Open the same UDF-based ISO used with v40a. ArchiveFolder now tries the UDF
   handler before the ISO9660 compatibility view. The real filesystem tree
   should replace the one-file "This disc contains a UDF file system" view.

5. VMDK support is supplied by 7-Zip and does not cover every VMware variant.
   "Backend: Yes" means the handler exists, not that every VMDK sub-format is
   accepted. Record the exact VMDK creation/product type for failed samples.

6. In Settings enable one previously inactive image type and Apply, then
   disable it and Apply again. Its prior default application, icon and handler
   must be restored. This verifies the new lazy association backup.

New v40a test: Format Catalog 2.0
---------------------------------

The Settings list is now grouped into Archives/Streams, Packages/Containers,
Disk Images and Filesystems/Partitions. The backend column is populated from
the formats actually reported by the bundled 7-Zip library.

1. Open ArchiveFolder Settings and confirm that all four groups are visible.
   In particular locate .iso, .vhd, .vhdx, .vmdk, .vdi and .qcow2. Their
   Backend column must say Yes/Ja.

2. Press Defaults/Standard. Only the proven everyday archive formats should be
   checked. Press Select all/Alle wählen: the complete power-user catalog must
   become checked. Press Select none/Keine wählen and confirm the reverse.

3. Select .iso, .vhd, .vmdk and .qcow2, then Apply/Übernehmen. Their matching
   archive/disk-image icons and direct double-click association must be active.
   VMDK/VDI/QCOW use the common virtual-disk icon until dedicated artwork is
   available.

4. Open a known-good ISO and, if available, a known-good VMDK. Browse folders,
   open a small contained file and copy it using Ctrl+C/Ctrl+V and drag/drop.
   The image itself remains read-only. Observe Explorer CPU and responsiveness.

5. Uncheck the tested formats and Apply. Their previous icon, IconHandler,
   Browse association and default application must be restored. This must also
   work when v40a is installed over v39a; new format associations are preserved
   individually during the upgrade.

6. Regression: sample.7z, sample.zip, sample.cab, nested TAR compression,
   password prompts, conflict handling and copy-only drag/drop must behave as
   before.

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
