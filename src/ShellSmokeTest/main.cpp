#include "../ArchiveShell/archive_shell.h"

#include <ShlObj.h>
#include <propkey.h>

#include <filesystem>
#include <cstddef>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

using DllCanUnloadNowFn = HRESULT(WINAPI*)();
using DllGetClassObjectFn = HRESULT(WINAPI*)(REFCLSID, REFIID, void**);

void Require(const bool condition, const char* message) {
  if (!condition) throw std::runtime_error(message);
}

IDataObject* GetClipboardWithRetry() {
  const ULONGLONG deadline = ::GetTickCount64() + 2000;
  do {
    IDataObject* data = nullptr;
    if (::OleGetClipboard(&data) == S_OK && data != nullptr) return data;
    ::Sleep(10);
  } while (::GetTickCount64() < deadline);
  return nullptr;
}

}  // namespace

int wmain(const int argc, wchar_t* argv[]) {
  try {
    const bool ipc = argc == 7 && std::wstring_view(argv[2]) == L"--ipc";
    const bool launch = argc == 7 && std::wstring_view(argv[2]) == L"--launch";
    const bool extended_async =
        argc == 7 && std::wstring_view(argv[2]) == L"--async";
    const bool basic_async =
        argc == 7 && std::wstring_view(argv[2]) == L"--async-basic";
    const bool async = extended_async || basic_async;
    const bool expect_launch_failure =
        argc == 7 && std::wstring_view(argv[2]) == L"--expect-launch-failure";
    const bool expect_timeout =
        argc == 6 && std::wstring_view(argv[2]) == L"--expect-timeout";
    if (argc != 2 && !ipc && !launch && !async && !expect_launch_failure &&
        !expect_timeout) {
      std::wcerr << L"Usage: ShellSmokeTest.exe <absolute-ArchiveShell.dll>\n"
                    L"       ShellSmokeTest.exe <dll> --ipc <token> <archive> "
                    L"<generation> <timeout-ms>\n"
                    L"       ShellSmokeTest.exe <dll> --expect-timeout <token> "
                    L"<archive> <timeout-ms>\n"
                    L"       ShellSmokeTest.exe <dll> --launch <host> <7z.dll> "
                    L"<archive> <timeout-ms>\n"
                    L"       ShellSmokeTest.exe <dll> --async <host> <7z.dll> "
                    L"<archive> <timeout-ms>\n"
                    L"       ShellSmokeTest.exe <dll> --async-basic <host> "
                    L"<7z.dll> <archive> <timeout-ms>\n"
                    L"       ShellSmokeTest.exe <dll> --expect-launch-failure "
                    L"<host> <7z.dll> <archive> <timeout-ms>\n";
      return 2;
    }
    const std::filesystem::path path(argv[1]);
    std::filesystem::path open_test_directory;
    std::filesystem::path open_test_destination;
    Require(path.is_absolute(), "DLL path must be absolute");
    if (ipc || expect_timeout) {
      Require(std::filesystem::path(argv[4]).is_absolute(),
              "IPC archive path must be absolute");
      Require(::SetEnvironmentVariableW(L"ARCHIVEFOLDER_TEST_PIPE_TOKEN", argv[3]),
              "could not set IPC token environment");
      Require(::SetEnvironmentVariableW(L"ARCHIVEFOLDER_TEST_ARCHIVE_PATH", argv[4]),
              "could not set IPC archive environment");
      Require(::SetEnvironmentVariableW(L"ARCHIVEFOLDER_TEST_GENERATION",
                                        ipc ? argv[5] : L"99"),
              "could not set IPC generation environment");
      Require(::SetEnvironmentVariableW(L"ARCHIVEFOLDER_TEST_TIMEOUT_MS",
                                        ipc ? argv[6] : argv[5]),
              "could not set IPC timeout environment");
    }
    if (launch || async || expect_launch_failure) {
      Require(std::filesystem::path(argv[3]).is_absolute() &&
                  std::filesystem::path(argv[4]).is_absolute() &&
                  std::filesystem::path(argv[5]).is_absolute(),
              "launcher paths must be absolute");
      Require(::SetEnvironmentVariableW(L"ARCHIVEFOLDER_TEST_HOST_PATH", argv[3]),
              "could not set host path environment");
      Require(::SetEnvironmentVariableW(L"ARCHIVEFOLDER_TEST_LIBRARY_PATH", argv[4]),
              "could not set library path environment");
      Require(::SetEnvironmentVariableW(L"ARCHIVEFOLDER_TEST_ARCHIVE_PATH", argv[5]),
              "could not set launcher archive environment");
      Require(::SetEnvironmentVariableW(L"ARCHIVEFOLDER_TEST_TIMEOUT_MS", argv[6]),
              "could not set launcher timeout environment");
      if (async) {
        open_test_directory = std::filesystem::temp_directory_path() /
            (L"ArchiveFolderOpenSmoke-" +
             std::to_wstring(::GetCurrentProcessId()) + L"-" +
             std::to_wstring(::GetTickCount64()));
        Require(std::filesystem::create_directory(open_test_directory),
                "could not create file-open smoke directory");
        open_test_destination = open_test_directory / L"hello.txt";
        Require(::SetEnvironmentVariableW(
                    L"ARCHIVEFOLDER_TEST_OPEN_DESTINATION",
                    open_test_destination.c_str()),
                "could not set file-open destination environment");
      }
    }
    const HRESULT com_result = ::OleInitialize(nullptr);
    Require(SUCCEEDED(com_result), "OleInitialize failed");
    HMODULE module = ::LoadLibraryExW(path.c_str(), nullptr,
                                      LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                          LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (module == nullptr) throw std::runtime_error("LoadLibraryExW failed");

    const auto can_unload = reinterpret_cast<DllCanUnloadNowFn>(
        ::GetProcAddress(module, "DllCanUnloadNow"));
    const auto get_class = reinterpret_cast<DllGetClassObjectFn>(
        ::GetProcAddress(module, "DllGetClassObject"));
    Require(can_unload != nullptr && get_class != nullptr,
            "required COM exports are missing");
    Require(::GetProcAddress(module, "DllRegisterServer") == nullptr,
            "prototype unexpectedly exposes self-registration");
    Require(can_unload() == S_OK, "newly loaded DLL cannot unload");

    IClassFactory* browse_factory = nullptr;
    Require(get_class(archivefolder::shell::CLSID_ArchiveFolderBrowseCommand,
                      IID_IClassFactory,
                      reinterpret_cast<void**>(&browse_factory)) == S_OK &&
                browse_factory != nullptr,
            "browse-command class factory failed");
    IExecuteCommand* browse_command = nullptr;
    Require(browse_factory->CreateInstance(
                nullptr, IID_IExecuteCommand,
                reinterpret_cast<void**>(&browse_command)) == S_OK &&
                browse_command != nullptr,
            "browse-command creation failed");
    IObjectWithSelection* browse_selection = nullptr;
    IObjectWithSite* browse_site = nullptr;
    Require(browse_command->QueryInterface(
                IID_IObjectWithSelection,
                reinterpret_cast<void**>(&browse_selection)) == S_OK &&
                browse_selection != nullptr,
            "browse command lacks IObjectWithSelection");
    Require(browse_command->QueryInterface(
                IID_IObjectWithSite,
                reinterpret_cast<void**>(&browse_site)) == S_OK &&
                browse_site != nullptr,
            "browse command lacks IObjectWithSite");
    Require(browse_command->Execute() == E_UNEXPECTED,
            "browse command accepted a missing selection");
    browse_site->Release();
    browse_selection->Release();
    browse_command->Release();
    browse_factory->Release();
    Require(can_unload() == S_OK, "browse command leaked COM objects");

    IClassFactory* icon_factory = nullptr;
    Require(get_class(archivefolder::shell::CLSID_ArchiveFolderIconHandler,
                      IID_IClassFactory,
                      reinterpret_cast<void**>(&icon_factory)) == S_OK &&
                icon_factory != nullptr,
            "icon-handler class factory failed");
    IPersistFile* icon_persist = nullptr;
    Require(icon_factory->CreateInstance(
                nullptr, IID_IPersistFile,
                reinterpret_cast<void**>(&icon_persist)) == S_OK &&
                icon_persist != nullptr,
            "icon-handler creation failed");
    Require(icon_persist->Load(L"C:\\fixture.zip", STGM_READ) == S_OK,
            "icon-handler file initialization failed");
    IExtractIconW* icon_extract = nullptr;
    Require(icon_persist->QueryInterface(
                IID_IExtractIconW,
                reinterpret_cast<void**>(&icon_extract)) == S_OK &&
                icon_extract != nullptr,
            "icon handler lacks IExtractIconW");
    wchar_t icon_path[32768]{};
    int icon_index = 0;
    UINT icon_flags = 0;
    Require(icon_extract->GetIconLocation(0, icon_path,
                                          static_cast<UINT>(std::size(icon_path)),
                                          &icon_index, &icon_flags) == S_OK &&
                icon_index == -112 && icon_path[0] != L'\0',
            "ZIP icon resource mapping failed");
    icon_extract->Release();
    icon_persist->Release();
    icon_factory->Release();
    Require(can_unload() == S_OK, "icon handler leaked COM objects");

    if (expect_timeout) {
      IClassFactory* unavailable = nullptr;
      const ULONGLONG started = ::GetTickCount64();
      const HRESULT unavailable_result = get_class(
          archivefolder::shell::CLSID_ArchiveFolderIpcSmokeTest,
          IID_IClassFactory, reinterpret_cast<void**>(&unavailable));
      const ULONGLONG elapsed = ::GetTickCount64() - started;
      Require(unavailable_result == E_FAIL && unavailable == nullptr,
              "missing IPC host did not fail safely");
      const unsigned long requested = std::stoul(argv[5]);
      Require(elapsed <= requested + 1500,
              "missing IPC host exceeded its timeout budget");
      Require(can_unload() == S_OK, "failed IPC load leaked COM objects");
      Require(::FreeLibrary(module) != FALSE, "FreeLibrary failed");
      ::OleUninitialize();
      std::cout << "ArchiveShell IPC timeout smoke test passed.\n";
      return 0;
    }

    if (expect_launch_failure) {
      IClassFactory* unavailable = nullptr;
      const HRESULT unavailable_result = get_class(
          archivefolder::shell::CLSID_ArchiveFolderLaunchSmokeTest,
          IID_IClassFactory, reinterpret_cast<void**>(&unavailable));
      Require(unavailable_result == E_FAIL && unavailable == nullptr,
              "failed launched host unexpectedly produced a class factory");
      Require(can_unload() == S_OK, "failed host launch leaked COM objects");
      Require(::FreeLibrary(module) != FALSE, "FreeLibrary failed");
      ::OleUninitialize();
      std::cout << "ArchiveShell launcher failure smoke test passed.\n";
      return 0;
    }

    const CLSID requested_class =
        async ? archivefolder::shell::CLSID_ArchiveFolderAsyncSmokeTest
              : (launch ? archivefolder::shell::CLSID_ArchiveFolderLaunchSmokeTest
                        : (ipc ? archivefolder::shell::CLSID_ArchiveFolderIpcSmokeTest
                               : archivefolder::shell::CLSID_ArchiveFolderSmokeTest));
    const bool remote_snapshot = ipc || launch || async;

    IClassFactory* factory = nullptr;
    Require(get_class(requested_class,
                      IID_IClassFactory,
                      reinterpret_cast<void**>(&factory)) == S_OK &&
                factory != nullptr,
            "DllGetClassObject failed");
    Require(can_unload() == S_FALSE, "live class factory was not counted");
    Require(factory->LockServer(TRUE) == S_OK && can_unload() == S_FALSE,
            "server lock was not counted");
    Require(factory->LockServer(FALSE) == S_OK,
            "server lock could not be released");

    IShellFolder2* folder = nullptr;
    Require(factory->CreateInstance(nullptr, IID_IShellFolder2,
                                    reinterpret_cast<void**>(&folder)) == S_OK &&
                folder != nullptr,
            "IShellFolder2 creation failed");

    IPersistFolder3* persist = nullptr;
    Require(folder->QueryInterface(IID_IPersistFolder3,
                                   reinterpret_cast<void**>(&persist)) == S_OK &&
                persist != nullptr,
            "IPersistFolder3 query failed");
    CLSID class_id{};
    Require(persist->GetClassID(&class_id) == S_OK &&
                class_id == requested_class,
            "shell folder returned a different CLSID");
    IPersistIDList* persist_id_list = nullptr;
    Require(folder->QueryInterface(
                IID_IPersistIDList,
                reinterpret_cast<void**>(&persist_id_list)) == S_OK &&
                persist_id_list != nullptr,
            "IPersistIDList query failed");
    if (!remote_snapshot || async) {
      PIDLIST_ABSOLUTE virtual_root = nullptr;
      Require(::SHGetKnownFolderIDList(FOLDERID_ComputerFolder,
                                       KF_FLAG_DEFAULT, nullptr,
                                       &virtual_root) == S_OK &&
                  virtual_root != nullptr,
              "virtual root PIDL could not be acquired");
      Require(persist->InitializeEx(nullptr, virtual_root, nullptr) == S_OK,
              "virtual namespace InitializeEx was rejected");
      ::CoTaskMemFree(virtual_root);
      PERSIST_FOLDER_TARGET_INFO target_info{};
      Require(persist->GetFolderTargetInfo(&target_info) == E_NOTIMPL,
              "unexpected folder target info was advertised");
    }
    PIDLIST_ABSOLUTE initialization_pidl = nullptr;
    if (!async) {
      Require(::SHGetKnownFolderIDList(FOLDERID_Desktop, KF_FLAG_DEFAULT, nullptr,
                                       &initialization_pidl) == S_OK &&
                  initialization_pidl != nullptr,
              "desktop PIDL could not be acquired for view smoke testing");
      Require(persist->Initialize(initialization_pidl) == S_OK,
              "shell folder initialization failed");
      PIDLIST_ABSOLUTE identity_roundtrip = nullptr;
      Require(persist_id_list->GetIDList(&identity_roundtrip) == S_OK &&
                  identity_roundtrip != nullptr &&
                  ::ILIsEqual(initialization_pidl, identity_roundtrip),
              "IPersistIDList did not preserve the initialized identity");
      ::CoTaskMemFree(identity_roundtrip);
      ::CoTaskMemFree(initialization_pidl);
      initialization_pidl = nullptr;
    }
    if (async) {
      // Explorer probes namespace children for optional interfaces such as
      // IInterruptItem.  Those probes must fail without starting a host or
      // publishing a change notification.
      std::wstring archive_name(argv[5]);
      PIDLIST_RELATIVE archive_root = nullptr;
      ULONG eaten = 0;
      SFGAOF attributes = SFGAO_FOLDER | SFGAO_BROWSABLE | SFGAO_HASSUBFOLDER;
      Require(folder->ParseDisplayName(nullptr, nullptr, archive_name.data(),
                                       &eaten, &archive_root,
                                       &attributes) == S_OK &&
                  archive_root != nullptr && eaten == archive_name.size(),
              "archive path was not parsed into an archive-root PIDL");
      Require((attributes & (SFGAO_FOLDER | SFGAO_BROWSABLE)) ==
                  (SFGAO_FOLDER | SFGAO_BROWSABLE),
              "archive-root PIDL did not advertise folder browsing");
      STRRET archive_parsing_name{};
      Require(folder->GetDisplayNameOf(
                  archive_root, SHGDN_FORPARSING,
                  &archive_parsing_name) == S_OK &&
                  archive_parsing_name.uType == STRRET_WSTR &&
                  archive_parsing_name.pOleStr != nullptr &&
                  std::wstring(archive_parsing_name.pOleStr) == argv[5],
              "archive-root PIDL did not preserve its absolute parsing name");
      ::CoTaskMemFree(archive_parsing_name.pOleStr);
      Require(folder->BindToObject(
                  archive_root, nullptr, IID_IStream,
                  reinterpret_cast<void**>(&initialization_pidl)) ==
                  E_NOINTERFACE && initialization_pidl == nullptr,
              "unsupported archive-root bind did not fail fast");
      ::CoTaskMemFree(archive_root);
      ::Sleep(1000);
      IEnumIDList* probe_enumerator = nullptr;
      Require(folder->EnumObjects(nullptr,
                                  SHCONTF_FOLDERS | SHCONTF_NONFOLDERS,
                                  &probe_enumerator) == S_OK &&
                  probe_enumerator != nullptr,
              "probe-safety enumerator could not be created");
      PITEMID_CHILD unexpected_probe_item = nullptr;
      ULONG probe_fetched = 0;
      Require(probe_enumerator->Next(1, &unexpected_probe_item,
                                     &probe_fetched) == S_FALSE &&
                  probe_fetched == 0 && unexpected_probe_item == nullptr,
              "unsupported bind started archive activation");
      probe_enumerator->Release();

      const ULONGLONG direct_initialize_started = ::GetTickCount64();
      Require(::SHParseDisplayName(argv[5], nullptr, &initialization_pidl, 0,
                                   nullptr) == S_OK &&
                  initialization_pidl != nullptr,
              "archive filesystem PIDL could not be acquired");
      Require(persist->Initialize(initialization_pidl) == S_OK,
              "direct archive PIDL initialization failed");
      ::CoTaskMemFree(initialization_pidl);
      initialization_pidl = nullptr;
      PIDLIST_ABSOLUTE bound_identity = nullptr;
      Require(persist->GetCurFolder(&bound_identity) == S_OK &&
                  bound_identity != nullptr,
              "initialized archive folder has no absolute PIDL identity");
      PIDLIST_ABSOLUTE persisted_identity = nullptr;
      Require(persist_id_list->GetIDList(&persisted_identity) == S_OK &&
                  persisted_identity != nullptr &&
                  ::ILIsEqual(bound_identity, persisted_identity),
              "IPersistIDList archive identity differs from IPersistFolder2");
      ::CoTaskMemFree(persisted_identity);
      ::CoTaskMemFree(bound_identity);
      const ULONGLONG initialize_elapsed =
          ::GetTickCount64() - direct_initialize_started;
      Require(initialize_elapsed < 500,
              "direct archive initialization blocked the calling thread");
    }
    persist_id_list->Release();

    ULONG sort = 99;
    ULONG display = 99;
    Require(folder->GetDefaultColumn(0, &sort, &display) == S_OK && sort == 0 &&
                display == 0,
            "default shell columns are invalid");
    SHELLDETAILS details{};
    Require(folder->GetDetailsOf(nullptr, 0, &details) == S_OK,
            "name column header is unavailable");
    ::CoTaskMemFree(details.str.pOleStr);
    for (UINT column = 0; column < 8; ++column) {
      SHCOLUMNID column_id{};
      SHCOLSTATEF column_state{};
      SHELLDETAILS column_header{};
      Require(folder->MapColumnToSCID(column, &column_id) == S_OK &&
                  folder->GetDefaultColumnState(column, &column_state) == S_OK &&
                  folder->GetDetailsOf(nullptr, column, &column_header) == S_OK &&
                  column_header.str.uType == STRRET_WSTR &&
                  column_header.str.pOleStr != nullptr &&
                  column_header.str.pOleStr[0] != L'\0' &&
                  std::wstring(column_header.str.pOleStr).find(L'\u00c3') ==
                      std::wstring::npos &&
                  std::wstring(column_header.str.pOleStr).find(L'\ufffd') ==
                      std::wstring::npos,
              "archive column catalog is incomplete");
      if (PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_GERMAN) {
        if (column == 2) {
          Require(std::wstring(column_header.str.pOleStr) ==
                      L"Komprimierte Gr\u00f6\u00dfe",
                  "German compressed-size caption is not exact Unicode");
        }
        if (column == 5) {
          Require(std::wstring(column_header.str.pOleStr) == L"Verh\u00e4ltnis",
                  "German ratio caption is not exact Unicode");
        }
      }
      ::CoTaskMemFree(column_header.str.pOleStr);
    }
    SHCOLUMNID unavailable_column{};
    Require(folder->MapColumnToSCID(8, &unavailable_column) == E_INVALIDARG,
            "archive column catalog has no terminator");

    IShellView* view = nullptr;
    const HRESULT view_result = folder->CreateViewObject(
        nullptr, IID_IShellView, reinterpret_cast<void**>(&view));
    if (view_result != S_OK || view == nullptr) {
      throw std::runtime_error(
          "default read-only shell view was not created, HRESULT=" +
          std::to_string(static_cast<unsigned long>(view_result)));
    }
    view->Release();

    IEnumIDList* enumerator = nullptr;
    PITEMID_CHILD children[4]{};
    const ULONG expected_root_items = extended_async ? 4 : 2;
    ULONG fetched = 0;
    const ULONGLONG enumeration_deadline =
        ::GetTickCount64() + (async ? std::stoul(argv[6]) + 2000 : 1);
    for (;;) {
      Require(folder->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS,
                                  &enumerator) == S_OK &&
                  enumerator != nullptr,
              "item enumerator was not created");
      const HRESULT next_result =
          enumerator->Next(expected_root_items, children, &fetched);
      if (next_result == S_OK && fetched == expected_root_items) break;
      for (ULONG index = 0; index < fetched; ++index) {
        ::CoTaskMemFree(children[index]);
        children[index] = nullptr;
      }
      fetched = 0;
      enumerator->Release();
      enumerator = nullptr;
      if (!async || ::GetTickCount64() >= enumeration_deadline) {
        throw std::runtime_error("snapshot root did not enumerate expected items");
      }
      ::Sleep(10);
    }
    STRRET first_name{};
    STRRET second_name{};
    Require(folder->GetDisplayNameOf(children[0], SHGDN_NORMAL, &first_name) == S_OK &&
                std::wstring(first_name.pOleStr) ==
                    (remote_snapshot ? L"subdir" : L"docs"),
            "directory was not sorted first");
    Require(folder->GetDisplayNameOf(children[1], SHGDN_NORMAL, &second_name) == S_OK &&
                std::wstring(second_name.pOleStr) ==
                    (extended_async ? L"zsubdir" : L"hello.txt"),
            "second root item name is incorrect");
    ::CoTaskMemFree(first_name.pOleStr);
    ::CoTaskMemFree(second_name.pOleStr);
    if (async) {
      IContextMenu* background_menu = nullptr;
      Require(folder->CreateViewObject(
                  nullptr, IID_IContextMenu,
                  reinterpret_cast<void**>(&background_menu)) == S_OK &&
                  background_menu != nullptr,
              "archive background context menu was not created");
      HMENU background_popup = ::CreatePopupMenu();
      Require(background_popup != nullptr,
              "archive background test menu was not created");
      const HRESULT background_result = background_menu->QueryContextMenu(
          background_popup, 0, 1, 0x7fff, CMF_NORMAL);
      Require(SUCCEEDED(background_result) &&
                  HRESULT_CODE(background_result) == 2 &&
                  ::GetMenuItemCount(background_popup) == 2,
              "archive background menu lacks Extract all or Test archive");
      wchar_t extract_all_verb[20]{};
      Require(background_menu->GetCommandString(
                  0, GCS_VERBW, nullptr,
                  reinterpret_cast<LPSTR>(extract_all_verb),
                  static_cast<UINT>(std::size(extract_all_verb))) == S_OK &&
                  std::wstring(extract_all_verb) == L"extractall",
              "archive background menu lacks canonical extractall verb");
      wchar_t test_archive_verb[20]{};
      Require(background_menu->GetCommandString(
                  1, GCS_VERBW, nullptr,
                  reinterpret_cast<LPSTR>(test_archive_verb),
                  static_cast<UINT>(std::size(test_archive_verb))) == S_OK &&
                  std::wstring(test_archive_verb) == L"testarchive",
              "archive background menu lacks canonical testarchive verb");
      ::DestroyMenu(background_popup);
      background_menu->Release();
      // Explorer binds a direct descendant as one compound relative PIDL:
      // archive-root + directory.  The archive-root decoder must inspect the
      // first SHITEMID without demanding that it is also the final segment.
      std::wstring compound_archive_name(argv[5]);
      PIDLIST_RELATIVE compound_archive_root = nullptr;
      Require(folder->ParseDisplayName(
                  nullptr, nullptr, compound_archive_name.data(), nullptr,
                  &compound_archive_root, nullptr) == S_OK &&
                  compound_archive_root != nullptr,
              "compound archive-root PIDL could not be created");
      PIDLIST_RELATIVE compound_child =
          ::ILCombine(compound_archive_root, children[0]);
      Require(compound_child != nullptr,
              "compound archive descendant PIDL could not be created");
      STRRET compound_direct_name{};
      Require(folder->GetDisplayNameOf(
                  compound_child, SHGDN_NORMAL, &compound_direct_name) == S_OK &&
                  compound_direct_name.uType == STRRET_WSTR &&
                  compound_direct_name.pOleStr != nullptr &&
                  std::wstring(compound_direct_name.pOleStr) ==
                      (remote_snapshot ? L"subdir" : L"docs"),
              "compound descendant was displayed as the archive root");
      ::CoTaskMemFree(compound_direct_name.pOleStr);
      IShellFolder2* compound_folder = nullptr;
      const HRESULT compound_result = folder->BindToObject(
          compound_child, nullptr, IID_IShellFolder2,
          reinterpret_cast<void**>(&compound_folder));
      ::CoTaskMemFree(compound_child);
      Require(compound_result == S_OK && compound_folder != nullptr,
              "archive-root plus directory PIDL could not be bound");
      IPersistFolder2* compound_persist = nullptr;
      Require(compound_folder->QueryInterface(
                  IID_IPersistFolder2,
                  reinterpret_cast<void**>(&compound_persist)) == S_OK &&
                  compound_persist != nullptr,
              "compound archive descendant has no persisted identity");
      PIDLIST_ABSOLUTE compound_identity = nullptr;
      Require(compound_persist->GetCurFolder(&compound_identity) == S_OK &&
                  compound_identity != nullptr,
              "compound archive descendant returned no identity");
      compound_persist->Release();
      PIDLIST_ABSOLUTE virtual_identity = nullptr;
      Require(persist->GetCurFolder(&virtual_identity) == S_OK &&
                  virtual_identity != nullptr,
              "virtual root identity is unavailable");
      PIDLIST_ABSOLUTE expected_archive_identity =
          ::ILCombine(virtual_identity, compound_archive_root);
      ::CoTaskMemFree(virtual_identity);
      ::CoTaskMemFree(compound_archive_root);
      PIDLIST_ABSOLUTE expected_child_identity = expected_archive_identity == nullptr
          ? nullptr
          : ::ILCombine(expected_archive_identity, children[0]);
      ::CoTaskMemFree(expected_archive_identity);
      Require(expected_child_identity != nullptr &&
                  ::ILIsEqual(compound_identity, expected_child_identity),
              "compound bind duplicated or lost a PIDL segment");
      ::CoTaskMemFree(expected_child_identity);
      ::CoTaskMemFree(compound_identity);
      IEnumIDList* compound_enumerator = nullptr;
      Require(compound_folder->EnumObjects(
                  nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS,
                  &compound_enumerator) == S_OK &&
                  compound_enumerator != nullptr,
              "compound descendant view could not enumerate children");
      PITEMID_CHILD compound_visible_child = nullptr;
      ULONG compound_fetched = 0;
      Require(compound_enumerator->Next(
                  1, &compound_visible_child, &compound_fetched) == S_OK &&
                  compound_fetched == 1 && compound_visible_child != nullptr,
              "compound descendant view has no visible child");
      compound_enumerator->Release();
      STRRET compound_visible_name{};
      Require(compound_folder->GetDisplayNameOf(
                  compound_visible_child, SHGDN_NORMAL,
                  &compound_visible_name) == S_OK &&
                  compound_visible_name.uType == STRRET_WSTR &&
                  compound_visible_name.pOleStr != nullptr &&
                  compound_visible_name.pOleStr[0] != L'\0',
              "compound descendant child has no visible name");
      ::CoTaskMemFree(compound_visible_name.pOleStr);
      VARIANT compound_property_name{};
      Require(compound_folder->GetDetailsEx(
                  compound_visible_child, &PKEY_ItemNameDisplay,
                  &compound_property_name) == S_OK &&
                  compound_property_name.vt == VT_BSTR &&
                  compound_property_name.bstrVal != nullptr &&
                  compound_property_name.bstrVal[0] != L'\0',
              "compound descendant has no property-system display name");
      ::VariantClear(&compound_property_name);
      VARIANT compound_property_type{};
      Require(compound_folder->GetDetailsEx(
                  compound_visible_child, &PKEY_ItemTypeText,
                  &compound_property_type) == S_OK &&
                  compound_property_type.vt == VT_BSTR &&
                  compound_property_type.bstrVal != nullptr &&
                  compound_property_type.bstrVal[0] != L'\0',
              "compound descendant has no property-system item type");
      ::VariantClear(&compound_property_type);
      SHELLDETAILS compound_detail_name{};
      Require(compound_folder->GetDetailsOf(
                  compound_visible_child, 0, &compound_detail_name) == S_OK &&
                  compound_detail_name.str.uType == STRRET_WSTR &&
                  compound_detail_name.str.pOleStr != nullptr &&
                  compound_detail_name.str.pOleStr[0] != L'\0',
              "compound descendant has no details-view name");
      ::CoTaskMemFree(compound_detail_name.str.pOleStr);
      ::CoTaskMemFree(compound_visible_child);
      compound_folder->Release();
    }
    if (extended_async) {
      STRRET third_name{};
      Require(folder->GetDisplayNameOf(children[2], SHGDN_NORMAL,
                                       &third_name) == S_OK &&
                  std::wstring(third_name.pOleStr) == L"hello.txt",
              "first root file name is incorrect");
      ::CoTaskMemFree(third_name.pOleStr);
      STRRET fourth_name{};
      Require(folder->GetDisplayNameOf(children[3], SHGDN_NORMAL,
                                       &fourth_name) == S_OK &&
                  std::wstring(fourth_name.pOleStr) == L"second.txt",
              "second root file name is incorrect");
      ::CoTaskMemFree(fourth_name.pOleStr);
      SHELLDETAILS modified_details{};
      Require(folder->GetDetailsOf(children[2], 6, &modified_details) == S_OK &&
                  modified_details.str.uType == STRRET_WSTR &&
                  modified_details.str.pOleStr != nullptr &&
                  std::wstring(modified_details.str.pOleStr).size() >= 5,
              "visible modified-time column is unavailable");
      ::CoTaskMemFree(modified_details.str.pOleStr);
      VARIANT modified_value{};
      Require(folder->GetDetailsEx(children[2], &PKEY_DateModified,
                                   &modified_value) == S_OK &&
                  modified_value.vt == VT_DATE,
              "PKEY_DateModified property is unavailable");
      ::VariantClear(&modified_value);
    }

    const HRESULT compare = folder->CompareIDs(
        0, children[0], children[extended_async ? 2 : 1]);
    Require(SUCCEEDED(compare) && static_cast<SHORT>(HRESULT_CODE(compare)) < 0,
            "snapshot item ordering is incorrect");
    if (extended_async) {
      for (LPARAM column = 0; column < 8; ++column) {
        const HRESULT folder_first =
            folder->CompareIDs(column, children[0], children[2]);
        Require(SUCCEEDED(folder_first) &&
                    static_cast<SHORT>(HRESULT_CODE(folder_first)) < 0,
                "column sort did not keep directories before files");
        const HRESULT file_order =
            folder->CompareIDs(column, children[2], children[3]);
        Require(SUCCEEDED(file_order) &&
                    static_cast<SHORT>(HRESULT_CODE(file_order)) < 0,
                "column sort or name tie-breaker is incorrect");
      }
      const HRESULT canonical = folder->CompareIDs(
          SHCIDS_CANONICALONLY | SHCIDS_ALLFIELDS,
          children[2], children[3]);
      Require(SUCCEEDED(canonical) &&
                  static_cast<SHORT>(HRESULT_CODE(canonical)) < 0,
              "canonical item sort is incorrect");
      Require(folder->CompareIDs(8, children[2], children[3]) == E_INVALIDARG,
              "unsupported sort column was accepted");
    }

    SFGAOF folder_copy_attributes = SFGAO_CANCOPY;
    PCUITEMID_CHILD folder_attribute_item = children[0];
    Require(folder->GetAttributesOf(1, &folder_attribute_item,
                                    &folder_copy_attributes) == S_OK &&
                ((folder_copy_attributes & SFGAO_CANCOPY) != 0) == async,
            "archive directory copy support attribute is incorrect");
    SFGAOF all_folder_attributes = 0;
    Require(folder->GetAttributesOf(1, &folder_attribute_item,
                                    &all_folder_attributes) == S_OK &&
                (all_folder_attributes &
                 (SFGAO_FOLDER | SFGAO_BROWSABLE | SFGAO_HASSUBFOLDER |
                  SFGAO_FILESYSANCESTOR | SFGAO_STORAGEANCESTOR)) ==
                    (SFGAO_FOLDER | SFGAO_BROWSABLE | SFGAO_HASSUBFOLDER |
                     SFGAO_FILESYSANCESTOR | SFGAO_STORAGEANCESTOR),
            "zero-mask folder attribute query lost browsing capabilities");
    VARIANT folder_sfgao{};
    Require(folder->GetDetailsEx(children[0], &PKEY_SFGAOFlags,
                                 &folder_sfgao) == S_OK &&
                folder_sfgao.vt == VT_UI4 &&
                (folder_sfgao.ulVal & (SFGAO_FOLDER | SFGAO_BROWSABLE)) ==
                    (SFGAO_FOLDER | SFGAO_BROWSABLE) &&
                (folder_sfgao.ulVal &
                 (SFGAO_FILESYSANCESTOR | SFGAO_STORAGEANCESTOR)) ==
                    (SFGAO_FILESYSANCESTOR | SFGAO_STORAGEANCESTOR) &&
                (folder_sfgao.ulVal & SFGAO_FILESYSTEM) == 0,
            "folder property flags lost virtual browsing semantics");
    ::VariantClear(&folder_sfgao);
    SFGAOF file_copy_attributes = SFGAO_CANCOPY;
    PCUITEMID_CHILD file_attribute_item =
        children[extended_async ? 2 : 1];
    Require(folder->GetAttributesOf(1, &file_attribute_item,
                                    &file_copy_attributes) == S_OK &&
                (file_copy_attributes & SFGAO_CANCOPY) != 0,
            "archive file does not advertise copy support");
    SHELLDETAILS method_details{};
    Require(folder->GetDetailsOf(file_attribute_item, 7, &method_details) == S_OK &&
                method_details.str.uType == STRRET_WSTR &&
                method_details.str.pOleStr != nullptr &&
                method_details.str.pOleStr[0] != L'\0' &&
                (remote_snapshot ||
                 std::wstring(method_details.str.pOleStr) == L"Store"),
            "archive file compression method fallback is unavailable");
    ::CoTaskMemFree(method_details.str.pOleStr);

    const auto require_item_icon = [&](PCUITEMID_CHILD item,
                                       const char* missing_message) {
      IExtractIconW* extractor = nullptr;
      Require(folder->GetUIObjectOf(
                  nullptr, 1, &item, IID_IExtractIconW, nullptr,
                  reinterpret_cast<void**>(&extractor)) == S_OK &&
                  extractor != nullptr,
              missing_message);
      wchar_t location[32768]{};
      int icon_index = -1;
      UINT icon_flags = 0;
      Require(extractor->GetIconLocation(
                  0, location, static_cast<UINT>(std::size(location)),
                  &icon_index, &icon_flags) == S_OK &&
                  location[0] != L'\0' &&
                  (icon_flags & GIL_NOTFILENAME) == 0,
              "virtual item icon has no native icon-resource location");
      HICON large_icon = nullptr;
      HICON small_icon = nullptr;
      Require(::SHDefExtractIconW(location, icon_index, 0, &large_icon,
                                  &small_icon, MAKELONG(32, 16)) == S_OK &&
                  large_icon != nullptr && small_icon != nullptr,
              "native virtual-item icon resource cannot be extracted");
      ::DestroyIcon(large_icon);
      ::DestroyIcon(small_icon);
      extractor->Release();
    };
    require_item_icon(children[0],
                      "archive directory has no Windows folder icon");
    require_item_icon(file_attribute_item,
                      "archive file has no extension-associated icon");

    IPropertyStore* single_properties = nullptr;
    Require(folder->GetUIObjectOf(
                nullptr, 1, &file_attribute_item, IID_IPropertyStore, nullptr,
                reinterpret_cast<void**>(&single_properties)) == S_OK &&
                single_properties != nullptr,
            "single archive item has no detail property store");
    DWORD single_property_count = 0;
    Require(single_properties->GetCount(&single_property_count) == S_OK &&
                single_property_count >= 10,
            "single archive detail property store is incomplete");
    PROPVARIANT preview_details{};
    Require(single_properties->GetValue(
                PKEY_PropList_PreviewDetails, &preview_details) == S_OK &&
                preview_details.vt == VT_LPWSTR &&
                preview_details.pwszVal != nullptr &&
                std::wstring(preview_details.pwszVal).find(L"System.Size") !=
                    std::wstring::npos &&
                std::wstring(preview_details.pwszVal).find(
                    L"System.FileAllocationSize") != std::wstring::npos,
            "Shellstyle preview-details property list is unavailable");
    ::PropVariantClear(&preview_details);
    VARIANT direct_preview_details{};
    Require(folder->GetDetailsEx(file_attribute_item,
                                 &PKEY_PropList_PreviewDetails,
                                 &direct_preview_details) == S_OK &&
                direct_preview_details.vt == VT_BSTR &&
                direct_preview_details.bstrVal != nullptr &&
                std::wstring(direct_preview_details.bstrVal).find(
                    L"System.Size") != std::wstring::npos,
            "direct Shellstyle preview-details property list is unavailable");
    ::VariantClear(&direct_preview_details);
    PROPVARIANT detail_name{};
    Require(single_properties->GetValue(PKEY_ItemNameDisplay, &detail_name) ==
                S_OK && detail_name.vt == VT_LPWSTR &&
                detail_name.pwszVal != nullptr && detail_name.pwszVal[0] != L'\0',
            "single archive detail name is unavailable");
    ::PropVariantClear(&detail_name);
    PROPVARIANT rejected_value{};
    ::PropVariantInit(&rejected_value);
    Require(single_properties->SetValue(PKEY_ItemNameDisplay, rejected_value) ==
                STG_E_ACCESSDENIED &&
                single_properties->Commit() == STG_E_ACCESSDENIED,
            "archive detail property store is unexpectedly writable");
    ::PropVariantClear(&rejected_value);
    single_properties->Release();
    IPropertyStore* bound_properties = nullptr;
    Require(folder->BindToStorage(
                file_attribute_item, nullptr, IID_IPropertyStore,
                reinterpret_cast<void**>(&bound_properties)) == S_OK &&
                bound_properties != nullptr,
            "BindToStorage did not expose the child detail property store");
    bound_properties->Release();
    IPropertyStoreCache* bound_cache = nullptr;
    Require(folder->BindToObject(
                file_attribute_item, nullptr, IID_IPropertyStoreCache,
                reinterpret_cast<void**>(&bound_cache)) == S_OK &&
                bound_cache != nullptr,
            "BindToObject did not expose the selected-item property cache");
    PSC_STATE name_state = PSC_NOTINSOURCE;
    Require(bound_cache->GetState(PKEY_ItemNameDisplay, &name_state) == S_OK &&
                name_state == PSC_NORMAL,
            "selected-item property cache has no normal name state");
    bound_cache->Release();
    IPropertyStoreFactory* bound_factory = nullptr;
    Require(folder->BindToObject(
                file_attribute_item, nullptr, IID_IPropertyStoreFactory,
                reinterpret_cast<void**>(&bound_factory)) == S_OK &&
                bound_factory != nullptr,
            "BindToObject did not expose the selected-item property factory");
    IPropertyStore* factory_store = nullptr;
    Require(bound_factory->GetPropertyStore(
                GPS_DEFAULT, nullptr, IID_IPropertyStore,
                reinterpret_cast<void**>(&factory_store)) == S_OK &&
                factory_store != nullptr,
            "selected-item property factory did not create a property store");
    factory_store->Release();
    bound_factory->Release();

    if (extended_async) {
      PCUITEMID_CHILD selected_files[]{children[2], children[3]};
      IPropertyStore* aggregate_properties = nullptr;
      Require(folder->GetUIObjectOf(
                  nullptr, 2, selected_files, IID_IPropertyStore, nullptr,
                  reinterpret_cast<void**>(&aggregate_properties)) == S_OK &&
                  aggregate_properties != nullptr,
              "multiple archive items have no aggregate detail property store");
      PROPVARIANT aggregate_name{};
      Require(aggregate_properties->GetValue(
                  PKEY_ItemNameDisplay, &aggregate_name) == S_OK &&
                  aggregate_name.vt == VT_LPWSTR &&
                  aggregate_name.pwszVal != nullptr &&
                  std::wstring(aggregate_name.pwszVal).find(L"2") !=
                      std::wstring::npos,
              "aggregate archive detail selection count is unavailable");
      ::PropVariantClear(&aggregate_name);
      PROPVARIANT aggregate_size{};
      Require(aggregate_properties->GetValue(PKEY_Size, &aggregate_size) == S_OK &&
                  aggregate_size.vt == VT_UI8 && aggregate_size.uhVal.QuadPart == 60,
              "aggregate archive detail size is incorrect");
      ::PropVariantClear(&aggregate_size);
      aggregate_properties->Release();
    }

    PCUITEMID_CHILD selected_folder = children[0];
    IContextMenu* context_menu = nullptr;
    const HRESULT context_result = folder->GetUIObjectOf(
        nullptr, 1, &selected_folder, IID_IContextMenu, nullptr,
        reinterpret_cast<void**>(&context_menu));
    Require(context_result == S_OK && context_menu != nullptr,
            "folder item context menu was not created");
    HMENU menu = ::CreatePopupMenu();
    Require(menu != nullptr, "context menu test menu was not created");
    const HRESULT menu_result =
        context_menu->QueryContextMenu(menu, 0, 1, 0x7fff, CMF_NORMAL);
    Require(SUCCEEDED(menu_result) &&
                HRESULT_CODE(menu_result) == (async ? 3 : 1) &&
                ::GetMenuItemCount(menu) == (async ? 3 : 1) &&
                ::GetMenuDefaultItem(menu, FALSE, 0) == 1,
            "folder context menu commands are incorrect");
    wchar_t open_menu_text[64]{};
    Require(::GetMenuStringW(menu, 1, open_menu_text,
                             static_cast<int>(std::size(open_menu_text)),
                             MF_BYCOMMAND) > 0 &&
                std::wstring(open_menu_text) ==
                    (PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_GERMAN
                         ? L"\u00d6ffnen" : L"Open"),
            "folder context-menu caption is not localized");
    if (async) {
      wchar_t folder_copy_verb[16]{};
      Require(context_menu->GetCommandString(
                  1, GCS_VERBW, nullptr,
                  reinterpret_cast<LPSTR>(folder_copy_verb),
                  static_cast<UINT>(std::size(folder_copy_verb))) == S_OK &&
                  std::wstring(folder_copy_verb) == L"copy",
              "folder context menu has no canonical copy verb");
      wchar_t folder_extract_verb[16]{};
      Require(context_menu->GetCommandString(
                  2, GCS_VERBW, nullptr,
                  reinterpret_cast<LPSTR>(folder_extract_verb),
                  static_cast<UINT>(std::size(folder_extract_verb))) == S_OK &&
                  std::wstring(folder_extract_verb) == L"extract",
              "folder context menu has no canonical extract verb");
    }
    ::DestroyMenu(menu);
    IObjectWithSite* site_aware_menu = nullptr;
    Require(context_menu->QueryInterface(
                IID_IObjectWithSite,
                reinterpret_cast<void**>(&site_aware_menu)) == S_OK &&
                site_aware_menu != nullptr,
            "folder context menu cannot receive the Explorer browser site");
    Require(site_aware_menu->SetSite(folder) == S_OK,
            "folder context menu rejected its site");
    IShellFolder2* recovered_site = nullptr;
    Require(site_aware_menu->GetSite(
                IID_IShellFolder2,
                reinterpret_cast<void**>(&recovered_site)) == S_OK &&
                recovered_site != nullptr,
            "folder context menu did not retain its site");
    recovered_site->Release();
    site_aware_menu->SetSite(nullptr);
    site_aware_menu->Release();
    context_menu->Release();

    if (async) {
      IDataObject* folder_data = nullptr;
      Require(folder->GetUIObjectOf(
                  nullptr, 1, &selected_folder, IID_IDataObject, nullptr,
                  reinterpret_cast<void**>(&folder_data)) == S_OK &&
                  folder_data != nullptr,
              "folder delayed data object was not created");
      const CLIPFORMAT folder_descriptor_format = static_cast<CLIPFORMAT>(
          ::RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW));
      const CLIPFORMAT folder_contents_format = static_cast<CLIPFORMAT>(
          ::RegisterClipboardFormatW(CFSTR_FILECONTENTS));
      FORMATETC folder_descriptor_request{
          folder_descriptor_format, nullptr, DVASPECT_CONTENT, -1,
          TYMED_HGLOBAL};
      STGMEDIUM folder_descriptor_medium{};
      Require(folder_data->GetData(&folder_descriptor_request,
                                   &folder_descriptor_medium) == S_OK,
              "folder descriptor group was not rendered");
      const auto* folder_group = static_cast<const FILEGROUPDESCRIPTORW*>(
          ::GlobalLock(folder_descriptor_medium.hGlobal));
      Require(folder_group != nullptr && folder_group->cItems == 1 &&
                  std::wstring(folder_group->fgd[0].cFileName) ==
                      L"subdir\\unicode-\u00e4\u00f6\u00fc.txt" &&
                  (folder_group->fgd[0].dwFileAttributes &
                   FILE_ATTRIBUTE_DIRECTORY) == 0 &&
                  (folder_group->fgd[0].dwFlags & FD_UNICODE) != 0 &&
                  (folder_group->fgd[0].dwFlags & FD_WRITESTIME) != 0,
              "recursive folder descriptors are incorrect");
      ::GlobalUnlock(folder_descriptor_medium.hGlobal);
      ::ReleaseStgMedium(&folder_descriptor_medium);
      FORMATETC nested_contents_request{
          folder_contents_format, nullptr, DVASPECT_CONTENT, 0, TYMED_ISTREAM};
      STGMEDIUM nested_contents_medium{};
      Require(folder_data->GetData(&nested_contents_request,
                                   &nested_contents_medium) == S_OK &&
                  nested_contents_medium.pstm != nullptr,
              "nested delayed file stream was not rendered");
      STATSTG nested_statistics{};
      Require(nested_contents_medium.pstm->Stat(&nested_statistics,
                                                STATFLAG_NONAME) == S_OK &&
                  nested_statistics.cbSize.QuadPart == 51,
              "nested delayed file stream has the wrong size");
      ::ReleaseStgMedium(&nested_contents_medium);
      folder_data->Release();

      PCUITEMID_CHILD selected_file =
          children[extended_async ? 2 : 1];
      IContextMenu* file_menu = nullptr;
      Require(folder->GetUIObjectOf(
                  nullptr, 1, &selected_file, IID_IContextMenu, nullptr,
                  reinterpret_cast<void**>(&file_menu)) == S_OK &&
                  file_menu != nullptr,
              "file item context menu was not created");
      HMENU file_popup = ::CreatePopupMenu();
      Require(file_popup != nullptr, "file context test menu was not created");
      const HRESULT file_menu_result =
          file_menu->QueryContextMenu(file_popup, 0, 1, 0x7fff, CMF_NORMAL);
      Require(SUCCEEDED(file_menu_result) &&
                  HRESULT_CODE(file_menu_result) == 3 &&
                  ::GetMenuItemCount(file_popup) == 3,
              "file context menu does not expose Open, Copy and Extract");
      wchar_t copy_verb[16]{};
      Require(file_menu->GetCommandString(
                  1, GCS_VERBW, nullptr,
                  reinterpret_cast<LPSTR>(copy_verb),
                  static_cast<UINT>(std::size(copy_verb))) == S_OK &&
                  std::wstring(copy_verb) == L"copy",
              "file context menu has no canonical copy verb");
      wchar_t extract_verb[16]{};
      Require(file_menu->GetCommandString(
                  2, GCS_VERBW, nullptr,
                  reinterpret_cast<LPSTR>(extract_verb),
                  static_cast<UINT>(std::size(extract_verb))) == S_OK &&
                  std::wstring(extract_verb) == L"extract",
              "file context menu has no canonical extract verb");
      ::DestroyMenu(file_popup);
      CMINVOKECOMMANDINFO invoke{};
      invoke.cbSize = sizeof(invoke);
      invoke.lpVerb = MAKEINTRESOURCEA(0);
      invoke.nShow = SW_SHOWNORMAL;
      Require(file_menu->InvokeCommand(&invoke) == S_OK,
              "file item Open action was not accepted");
      const ULONGLONG open_deadline = ::GetTickCount64() + 10000;
      while (!std::filesystem::exists(open_test_destination) &&
             ::GetTickCount64() < open_deadline) {
        ::Sleep(10);
      }
      Require(std::filesystem::is_regular_file(open_test_destination) &&
                  std::filesystem::file_size(open_test_destination) == 25,
              "file item Open action did not extract the selected entry");

      invoke.lpVerb = MAKEINTRESOURCEA(1);
      Require(file_menu->InvokeCommand(&invoke) == S_OK,
              "file item Copy action did not populate the clipboard");
      IDataObject* data_object = nullptr;
      data_object = GetClipboardWithRetry();
      Require(data_object != nullptr,
              "file item delayed data object was not available on clipboard");
      const CLIPFORMAT descriptor_format = static_cast<CLIPFORMAT>(
          ::RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW));
      const CLIPFORMAT contents_format = static_cast<CLIPFORMAT>(
          ::RegisterClipboardFormatW(CFSTR_FILECONTENTS));
      FORMATETC descriptor_request{
          descriptor_format, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
      STGMEDIUM descriptor_medium{};
      Require(data_object->GetData(&descriptor_request,
                                   &descriptor_medium) == S_OK &&
                  descriptor_medium.tymed == TYMED_HGLOBAL,
              "file descriptor was not rendered");
      const auto* descriptor_group = static_cast<const FILEGROUPDESCRIPTORW*>(
          ::GlobalLock(descriptor_medium.hGlobal));
      Require(descriptor_group != nullptr && descriptor_group->cItems == 1 &&
                  std::wstring(descriptor_group->fgd[0].cFileName) ==
                      L"hello.txt" &&
                  descriptor_group->fgd[0].nFileSizeHigh == 0 &&
                  descriptor_group->fgd[0].nFileSizeLow == 25,
              "file descriptor metadata is incorrect");
      ::GlobalUnlock(descriptor_medium.hGlobal);
      ::ReleaseStgMedium(&descriptor_medium);
      FORMATETC contents_request{
          contents_format, nullptr, DVASPECT_CONTENT, 0, TYMED_ISTREAM};
      STGMEDIUM contents_medium{};
      Require(data_object->GetData(&contents_request, &contents_medium) == S_OK &&
                  contents_medium.tymed == TYMED_ISTREAM &&
                  contents_medium.pstm != nullptr,
              "delayed file contents stream was not rendered");
      char contents[25]{};
      ULONG bytes_read = 0;
      Require(contents_medium.pstm->Read(contents, sizeof(contents),
                                         &bytes_read) == S_OK &&
                  bytes_read == sizeof(contents) &&
                  std::memcmp(contents, "Hallo aus ArchiveFolder.\n",
                              sizeof(contents)) == 0,
              "delayed file contents stream returned incorrect bytes");
      ::ReleaseStgMedium(&contents_medium);
      data_object->Release();
      Require(::OleSetClipboard(nullptr) == S_OK,
              "file-open smoke clipboard could not be cleared");
      file_menu->Release();

      if (extended_async) {
      const std::filesystem::path first_clipboard_file =
          open_test_directory / L"clipboard-0-hello.txt";
      Require(std::filesystem::remove(first_clipboard_file),
              "single-file clipboard staging file was not removed");
      PCUITEMID_CHILD selected_files[]{children[2], children[3]};
      IContextMenu* multi_menu = nullptr;
      Require(folder->GetUIObjectOf(
                  nullptr, 2, selected_files, IID_IContextMenu, nullptr,
                  reinterpret_cast<void**>(&multi_menu)) == S_OK &&
                  multi_menu != nullptr,
              "multi-file context menu was not created");
      HMENU multi_popup = ::CreatePopupMenu();
      Require(multi_popup != nullptr,
              "multi-file context test menu was not created");
      const HRESULT multi_menu_result = multi_menu->QueryContextMenu(
          multi_popup, 0, 1, 0x7fff, CMF_NORMAL);
      Require(SUCCEEDED(multi_menu_result) &&
                  HRESULT_CODE(multi_menu_result) == 2 &&
                  ::GetMenuItemCount(multi_popup) == 2,
              "multi-file context menu lacks Copy or Extract");
      wchar_t multi_copy_verb[16]{};
      Require(multi_menu->GetCommandString(
                  0, GCS_VERBW, nullptr,
                  reinterpret_cast<LPSTR>(multi_copy_verb),
                  static_cast<UINT>(std::size(multi_copy_verb))) == S_OK &&
                  std::wstring(multi_copy_verb) == L"copy",
              "multi-file context menu has no canonical copy verb");
      ::DestroyMenu(multi_popup);
      invoke.lpVerb = MAKEINTRESOURCEA(0);
      Require(multi_menu->InvokeCommand(&invoke) == S_OK,
              "multi-file Copy action did not populate the clipboard");
      multi_menu->Release();
      IDataObject* multi_data = nullptr;
      multi_data = GetClipboardWithRetry();
      Require(multi_data != nullptr,
              "multi-file data object was not available on clipboard");
      STGMEDIUM multi_descriptor_medium{};
      Require(multi_data->GetData(&descriptor_request,
                                  &multi_descriptor_medium) == S_OK,
              "multi-file descriptor group was not rendered");
      const auto* multi_group = static_cast<const FILEGROUPDESCRIPTORW*>(
          ::GlobalLock(multi_descriptor_medium.hGlobal));
      Require(multi_group != nullptr && multi_group->cItems == 2 &&
                  std::wstring(multi_group->fgd[0].cFileName) == L"hello.txt" &&
                  std::wstring(multi_group->fgd[1].cFileName) == L"second.txt",
              "multi-file descriptor group is incorrect");
      ::GlobalUnlock(multi_descriptor_medium.hGlobal);
      ::ReleaseStgMedium(&multi_descriptor_medium);
      for (LONG index = 0; index < 2; ++index) {
        FORMATETC multi_contents_request{
            contents_format, nullptr, DVASPECT_CONTENT, index, TYMED_ISTREAM};
        STGMEDIUM multi_contents_medium{};
        Require(multi_data->GetData(&multi_contents_request,
                                    &multi_contents_medium) == S_OK &&
                    multi_contents_medium.pstm != nullptr,
                "multi-file delayed stream was not rendered");
        STATSTG statistics{};
        Require(multi_contents_medium.pstm->Stat(&statistics,
                                                 STATFLAG_NONAME) == S_OK &&
                    statistics.cbSize.QuadPart == (index == 0 ? 25 : 35),
                "multi-file delayed stream has the wrong size");
        ::ReleaseStgMedium(&multi_contents_medium);
      }
      multi_data->Release();
      Require(::OleSetClipboard(nullptr) == S_OK,
              "multi-file smoke clipboard could not be cleared");

      const std::filesystem::path folder_clipboard_file =
          open_test_directory / L"clipboard-0-unicode-\u00e4\u00f6\u00fc.txt";
      Require(std::filesystem::remove(folder_clipboard_file),
              "folder clipboard staging file was not removed");
      PCUITEMID_CHILD mixed_selection[]{children[0], children[2]};
      IContextMenu* mixed_menu = nullptr;
      Require(folder->GetUIObjectOf(
                  nullptr, 2, mixed_selection, IID_IContextMenu, nullptr,
                  reinterpret_cast<void**>(&mixed_menu)) == S_OK &&
                  mixed_menu != nullptr,
              "mixed folder/file context menu was not created");
      HMENU mixed_popup = ::CreatePopupMenu();
      Require(mixed_popup != nullptr,
              "mixed folder/file context test menu was not created");
      const HRESULT mixed_menu_result = mixed_menu->QueryContextMenu(
          mixed_popup, 0, 1, 0x7fff, CMF_NORMAL);
      Require(SUCCEEDED(mixed_menu_result) &&
                  HRESULT_CODE(mixed_menu_result) == 2 &&
                  ::GetMenuItemCount(mixed_popup) == 2,
              "mixed folder/file context menu lacks Copy or Extract");
      ::DestroyMenu(mixed_popup);
      mixed_menu->Release();
      IDataObject* mixed_data = nullptr;
      Require(folder->GetUIObjectOf(
                  nullptr, 2, mixed_selection, IID_IDataObject, nullptr,
                  reinterpret_cast<void**>(&mixed_data)) == S_OK &&
                  mixed_data != nullptr,
              "mixed folder/file data object was not created");
      STGMEDIUM mixed_descriptor_medium{};
      Require(mixed_data->GetData(&descriptor_request,
                                  &mixed_descriptor_medium) == S_OK,
              "mixed folder/file descriptors were not rendered");
      const auto* mixed_group = static_cast<const FILEGROUPDESCRIPTORW*>(
          ::GlobalLock(mixed_descriptor_medium.hGlobal));
      Require(mixed_group != nullptr && mixed_group->cItems == 2 &&
                  std::wstring(mixed_group->fgd[0].cFileName) ==
                      L"subdir\\unicode-\u00e4\u00f6\u00fc.txt" &&
                  std::wstring(mixed_group->fgd[1].cFileName) == L"hello.txt",
              "mixed folder/file descriptor group is incorrect");
      ::GlobalUnlock(mixed_descriptor_medium.hGlobal);
      ::ReleaseStgMedium(&mixed_descriptor_medium);
      for (LONG index = 0; index < 2; ++index) {
        FORMATETC mixed_contents_request{
            contents_format, nullptr, DVASPECT_CONTENT, index, TYMED_ISTREAM};
        STGMEDIUM mixed_contents_medium{};
        Require(mixed_data->GetData(&mixed_contents_request,
                                    &mixed_contents_medium) == S_OK &&
                    mixed_contents_medium.pstm != nullptr,
                "mixed folder/file delayed stream was not rendered");
        STATSTG statistics{};
        Require(mixed_contents_medium.pstm->Stat(&statistics,
                                                 STATFLAG_NONAME) == S_OK &&
                    statistics.cbSize.QuadPart == (index == 0 ? 51 : 25),
                "mixed folder/file delayed stream has the wrong size");
        ::ReleaseStgMedium(&mixed_contents_medium);
      }
      mixed_data->Release();

      Require(std::filesystem::remove(folder_clipboard_file) &&
                  std::filesystem::remove(
                      open_test_directory / L"clipboard-1-hello.txt"),
              "mixed-selection staging files were not removed");
      PCUITEMID_CHILD selected_folders[]{children[0], children[1]};
      IContextMenu* folder_pair_menu = nullptr;
      Require(folder->GetUIObjectOf(
                  nullptr, 2, selected_folders, IID_IContextMenu, nullptr,
                  reinterpret_cast<void**>(&folder_pair_menu)) == S_OK &&
                  folder_pair_menu != nullptr,
              "multi-folder context menu was not created");
      HMENU folder_pair_popup = ::CreatePopupMenu();
      Require(folder_pair_popup != nullptr,
              "multi-folder context test menu was not created");
      const HRESULT folder_pair_menu_result =
          folder_pair_menu->QueryContextMenu(
              folder_pair_popup, 0, 1, 0x7fff, CMF_NORMAL);
      Require(SUCCEEDED(folder_pair_menu_result) &&
                  HRESULT_CODE(folder_pair_menu_result) == 2 &&
                  ::GetMenuItemCount(folder_pair_popup) == 2,
              "multi-folder context menu lacks Copy or Extract");
      ::DestroyMenu(folder_pair_popup);
      folder_pair_menu->Release();
      IDataObject* folder_pair_data = nullptr;
      Require(folder->GetUIObjectOf(
                  nullptr, 2, selected_folders, IID_IDataObject, nullptr,
                  reinterpret_cast<void**>(&folder_pair_data)) == S_OK &&
                  folder_pair_data != nullptr,
              "multi-folder data object was not created");
      IEnumFORMATETC* set_formats = nullptr;
      Require(folder_pair_data->EnumFormatEtc(DATADIR_SET, &set_formats) ==
                  S_OK && set_formats != nullptr,
              "copy completion formats are not enumerated");
      set_formats->Release();
      const CLIPFORMAT performed_effect_format = static_cast<CLIPFORMAT>(
          ::RegisterClipboardFormatW(CFSTR_PERFORMEDDROPEFFECT));
      FORMATETC performed_effect_request{
          performed_effect_format, nullptr, DVASPECT_CONTENT, -1,
          TYMED_HGLOBAL};
      for (const DWORD effect : {DROPEFFECT_COPY, DROPEFFECT_MOVE}) {
        HGLOBAL effect_memory = ::GlobalAlloc(GHND, sizeof(DWORD));
        Require(effect_memory != nullptr,
                "performed-effect test allocation failed");
        auto* effect_value =
            static_cast<DWORD*>(::GlobalLock(effect_memory));
        Require(effect_value != nullptr,
                "performed-effect test memory could not be locked");
        *effect_value = effect;
        ::GlobalUnlock(effect_memory);
        STGMEDIUM effect_medium{};
        effect_medium.tymed = TYMED_HGLOBAL;
        effect_medium.hGlobal = effect_memory;
        const HRESULT effect_result = folder_pair_data->SetData(
            &performed_effect_request, &effect_medium, FALSE);
        Require(effect_result == (effect == DROPEFFECT_COPY ? S_OK
                                                            : E_ACCESSDENIED),
                "performed drop effect validation is incorrect");
        ::ReleaseStgMedium(&effect_medium);
      }
      STGMEDIUM folder_pair_descriptor_medium{};
      Require(folder_pair_data->GetData(&descriptor_request,
                                        &folder_pair_descriptor_medium) == S_OK,
              "multi-folder descriptors were not rendered");
      const auto* folder_pair_group = static_cast<const FILEGROUPDESCRIPTORW*>(
          ::GlobalLock(folder_pair_descriptor_medium.hGlobal));
      Require(folder_pair_group != nullptr && folder_pair_group->cItems == 3 &&
                  std::wstring(folder_pair_group->fgd[0].cFileName) ==
                      L"subdir\\unicode-\u00e4\u00f6\u00fc.txt" &&
                  std::wstring(folder_pair_group->fgd[1].cFileName) ==
                      L"zsubdir\\empty" &&
                  (folder_pair_group->fgd[1].dwFileAttributes &
                   FILE_ATTRIBUTE_DIRECTORY) != 0 &&
                  std::wstring(folder_pair_group->fgd[2].cFileName) ==
                      L"zsubdir\\nested.txt",
              "multi-folder descriptor group is incorrect");
      ::GlobalUnlock(folder_pair_descriptor_medium.hGlobal);
      ::ReleaseStgMedium(&folder_pair_descriptor_medium);
      FORMATETC empty_folder_contents_request{
          contents_format, nullptr, DVASPECT_CONTENT, 1, TYMED_ISTREAM};
      Require(folder_pair_data->QueryGetData(&empty_folder_contents_request) ==
                  DV_E_LINDEX,
              "empty folder unexpectedly exposes a contents stream");
      for (const LONG index : {LONG{0}, LONG{2}}) {
        FORMATETC folder_pair_contents_request{
            contents_format, nullptr, DVASPECT_CONTENT, index, TYMED_ISTREAM};
        STGMEDIUM folder_pair_contents_medium{};
        Require(folder_pair_data->GetData(&folder_pair_contents_request,
                                          &folder_pair_contents_medium) == S_OK &&
                    folder_pair_contents_medium.pstm != nullptr,
                "multi-folder delayed stream was not rendered");
        STATSTG statistics{};
        Require(folder_pair_contents_medium.pstm->Stat(
                    &statistics, STATFLAG_NONAME) == S_OK &&
                    statistics.cbSize.QuadPart == (index == 0 ? 51 : 22),
                "multi-folder delayed stream has the wrong size");
        ::ReleaseStgMedium(&folder_pair_contents_medium);
      }
      folder_pair_data->Release();
      } else {
        const std::filesystem::path basic_folder_file =
            open_test_directory /
            L"clipboard-0-unicode-\u00e4\u00f6\u00fc.txt";
        Require(std::filesystem::remove(basic_folder_file),
                "basic folder clipboard staging file was not removed");
        PCUITEMID_CHILD layered_selection[]{children[0], children[1]};
        IDataObject* layered_data = nullptr;
        Require(folder->GetUIObjectOf(
                    nullptr, 2, layered_selection, IID_IDataObject, nullptr,
                    reinterpret_cast<void**>(&layered_data)) == S_OK &&
                    layered_data != nullptr,
                "layered mixed-selection data object was not created");
        STGMEDIUM layered_descriptor_medium{};
        Require(layered_data->GetData(&descriptor_request,
                                      &layered_descriptor_medium) == S_OK,
                "layered mixed-selection descriptors were not rendered");
        const auto* layered_group =
            static_cast<const FILEGROUPDESCRIPTORW*>(
                ::GlobalLock(layered_descriptor_medium.hGlobal));
        Require(layered_group != nullptr && layered_group->cItems == 2 &&
                    std::wstring(layered_group->fgd[0].cFileName) ==
                        L"subdir\\unicode-\u00e4\u00f6\u00fc.txt" &&
                    std::wstring(layered_group->fgd[1].cFileName) ==
                        L"hello.txt",
                "layered mixed-selection descriptors are incorrect");
        ::GlobalUnlock(layered_descriptor_medium.hGlobal);
        ::ReleaseStgMedium(&layered_descriptor_medium);
        for (LONG layered_index = 0; layered_index < 2; ++layered_index) {
          FORMATETC layered_contents_request{
              contents_format, nullptr, DVASPECT_CONTENT, layered_index,
              TYMED_ISTREAM};
          STGMEDIUM layered_contents_medium{};
          Require(layered_data->GetData(&layered_contents_request,
                                        &layered_contents_medium) == S_OK &&
                      layered_contents_medium.pstm != nullptr,
                  "layered batch stream was not rendered");
          STATSTG layered_statistics{};
          Require(layered_contents_medium.pstm->Stat(
                      &layered_statistics, STATFLAG_NONAME) == S_OK &&
                      layered_statistics.cbSize.QuadPart ==
                          (layered_index == 0 ? 51 : 25),
                  "layered batch stream has the wrong size");
          ::ReleaseStgMedium(&layered_contents_medium);
        }
        layered_data->Release();
      }
      std::filesystem::remove_all(open_test_directory);
    }

    IShellFolder2* docs = nullptr;
    Require(folder->BindToObject(children[0], nullptr, IID_IShellFolder2,
                                 reinterpret_cast<void**>(&docs)) == S_OK &&
                docs != nullptr,
            "directory PIDL could not be bound");
    IPersistFolder2* docs_persist = nullptr;
    Require(docs->QueryInterface(IID_IPersistFolder2,
                                 reinterpret_cast<void**>(&docs_persist)) == S_OK &&
                docs_persist != nullptr,
            "bound directory has no persistent folder identity");
    PIDLIST_ABSOLUTE docs_identity = nullptr;
    Require(docs_persist->GetCurFolder(&docs_identity) == S_OK &&
                docs_identity != nullptr,
            "bound directory did not retain its absolute child PIDL");
    ::CoTaskMemFree(docs_identity);
    docs_persist->Release();
    IEnumIDList* docs_enum = nullptr;
    Require(docs->EnumObjects(nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS,
                              &docs_enum) == S_OK,
            "subdirectory enumerator could not be created");
    PITEMID_CHILD readme = nullptr;
    fetched = 0;
    Require(docs_enum->Next(1, &readme, &fetched) == S_OK && fetched == 1,
            "subdirectory item is missing");
    STRRET readme_name{};
    Require(docs->GetDisplayNameOf(readme, SHGDN_NORMAL, &readme_name) == S_OK,
            "subdirectory item name is unavailable");
    const std::wstring actual_child_name(readme_name.pOleStr);
    const std::wstring expected_child_name =
        remote_snapshot ? L"unicode-\u00e4\u00f6\u00fc.txt" : L"readme.md";
    if (actual_child_name != expected_child_name) {
      std::wcerr << L"Expected child '" << expected_child_name << L"', received '"
                 << actual_child_name << L"'.\n";
      throw std::runtime_error("subdirectory item name is incorrect");
    }
    ::CoTaskMemFree(readme_name.pOleStr);
    ::CoTaskMemFree(readme);
    docs_enum->Release();
    docs->Release();

    auto* corrupt = static_cast<std::byte*>(::CoTaskMemAlloc(children[0]->mkid.cb + 2));
    Require(corrupt != nullptr, "corrupt PIDL allocation failed");
    std::memcpy(corrupt, children[0], children[0]->mkid.cb + 2);
    corrupt[2] ^= std::byte{0xFF};
    STRRET rejected{};
    Require(folder->GetDisplayNameOf(
                reinterpret_cast<PCUITEMID_CHILD>(corrupt), SHGDN_NORMAL,
                &rejected) == E_INVALIDARG,
            "corrupt PIDL was accepted");
    ::CoTaskMemFree(corrupt);

    auto* stale = static_cast<std::byte*>(::CoTaskMemAlloc(children[0]->mkid.cb + 2));
    Require(stale != nullptr, "stale PIDL allocation failed");
    std::memcpy(stale, children[0], children[0]->mkid.cb + 2);
    stale[10] ^= std::byte{0x01};  // First byte of the embedded generation.
    STRRET stale_rejected{};
    Require(folder->GetDisplayNameOf(
                reinterpret_cast<PCUITEMID_CHILD>(stale), SHGDN_NORMAL,
                &stale_rejected) == E_INVALIDARG,
            "PIDL from another host generation was accepted");
    ::CoTaskMemFree(stale);

    if (launch) {
      IClassFactory* restarted_factory = nullptr;
      Require(get_class(archivefolder::shell::CLSID_ArchiveFolderLaunchSmokeTest,
                        IID_IClassFactory,
                        reinterpret_cast<void**>(&restarted_factory)) == S_OK &&
                  restarted_factory != nullptr,
              "restarted host did not produce a class factory");
      IShellFolder2* restarted_folder = nullptr;
      Require(restarted_factory->CreateInstance(
                  nullptr, IID_IShellFolder2,
                  reinterpret_cast<void**>(&restarted_folder)) == S_OK &&
                  restarted_folder != nullptr,
              "restarted host did not produce a shell folder");
      STRRET cross_generation{};
      Require(restarted_folder->GetDisplayNameOf(children[0], SHGDN_NORMAL,
                                                  &cross_generation) == E_INVALIDARG,
              "restarted host accepted a PIDL from the prior generation");
      restarted_folder->Release();
      restarted_factory->Release();
    }

    PIDLIST_RELATIVE parsed = nullptr;
    wchar_t parsed_name[] = L"hello.txt";
    Require(folder->ParseDisplayName(nullptr, nullptr, parsed_name, nullptr,
                                     &parsed, nullptr) == S_OK && parsed != nullptr,
            "display name could not be parsed into a PIDL");
    ::CoTaskMemFree(parsed);
    if (async) {
      const ULONGLONG rebind_started = ::GetTickCount64();
      for (int attempt = 0; attempt < 32; ++attempt) {
        IShellFolder2* rebound = nullptr;
        Require(factory->CreateInstance(
                    nullptr, IID_IShellFolder2,
                    reinterpret_cast<void**>(&rebound)) == S_OK &&
                    rebound != nullptr,
                "cached rebind folder creation failed");
        IPersistFolder3* rebound_persist = nullptr;
        Require(rebound->QueryInterface(
                    IID_IPersistFolder3,
                    reinterpret_cast<void**>(&rebound_persist)) == S_OK &&
                    rebound_persist != nullptr,
                "cached rebind persistence query failed");
        PIDLIST_ABSOLUTE rebound_pidl = nullptr;
        Require(::SHParseDisplayName(argv[5], nullptr, &rebound_pidl, 0,
                                     nullptr) == S_OK &&
                    rebound_pidl != nullptr,
                "cached rebind archive PIDL could not be acquired");
        Require(rebound_persist->Initialize(rebound_pidl) == S_OK,
                "cached archive reinitialization failed");
        ::CoTaskMemFree(rebound_pidl);
        IEnumIDList* rebound_enum = nullptr;
        Require(rebound->EnumObjects(
                    nullptr, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS,
                    &rebound_enum) == S_OK && rebound_enum != nullptr,
                "cached rebind enumerator creation failed");
        PITEMID_CHILD rebound_children[2]{};
        ULONG rebound_fetched = 0;
        Require(rebound_enum->Next(2, rebound_children, &rebound_fetched) ==
                    S_OK && rebound_fetched == 2,
                "cached rebind did not reuse the published snapshot");
        ::CoTaskMemFree(rebound_children[0]);
        ::CoTaskMemFree(rebound_children[1]);
        rebound_enum->Release();
        rebound_persist->Release();
        rebound->Release();
      }
      Require(::GetTickCount64() - rebind_started < 1500,
              "cached Explorer-style rebind stress test was too slow");
    }
    ::CoTaskMemFree(children[0]);
    ::CoTaskMemFree(children[1]);
    if (extended_async) {
      ::CoTaskMemFree(children[2]);
      ::CoTaskMemFree(children[3]);
    }
    enumerator->Release();
    persist->Release();
    folder->Release();
    factory->Release();
    const ULONGLONG unload_deadline = ::GetTickCount64() + 2000;
    while (can_unload() != S_OK && ::GetTickCount64() < unload_deadline) {
      ::Sleep(10);
    }
    Require(can_unload() == S_OK, "released COM objects remain counted");
    Require(::FreeLibrary(module) != FALSE, "FreeLibrary failed");
    ::OleUninitialize();

    std::cout << (async ? "ArchiveShell async activation smoke test passed.\n"
                        : (launch ? "ArchiveShell launcher COM smoke test passed.\n"
                                  : (ipc ? "ArchiveShell IPC COM smoke test passed.\n"
                                         : "ArchiveShell COM smoke test passed.\n")));
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "ShellSmokeTest: " << error.what() << '\n';
    return 1;
  }
}
