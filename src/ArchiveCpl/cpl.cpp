#include <Windows.h>
#include <Cpl.h>
#include "resource.h"

#include <filesystem>
#include <string>
#include <vector>

namespace {
HINSTANCE g_instance = nullptr;

bool German() {
  return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_GERMAN;
}

void LaunchSettings(HWND parent) {
  std::vector<wchar_t> module(32768);
  const DWORD copied = ::GetModuleFileNameW(g_instance, module.data(),
                                             static_cast<DWORD>(module.size()));
  if (copied == 0 || copied >= module.size()) return;
  const auto executable = std::filesystem::path(module.data()).parent_path() /
                          L"ArchiveFolderSettings.exe";
  SHELLEXECUTEINFOW execute{};
  execute.cbSize = sizeof(execute);
  execute.fMask = SEE_MASK_FLAG_NO_UI;
  execute.hwnd = parent;
  execute.lpFile = executable.c_str();
  execute.nShow = SW_SHOWNORMAL;
  ::ShellExecuteExW(&execute);
}
}  // namespace

BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, void*) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_instance = instance;
    ::DisableThreadLibraryCalls(instance);
  }
  return TRUE;
}

extern "C" LONG CALLBACK CPlApplet(HWND window, UINT message,
                                     LPARAM first, LPARAM second) {
  switch (message) {
    case CPL_INIT: return TRUE;
    case CPL_GETCOUNT: return 1;
    case CPL_INQUIRE: {
      auto* info = reinterpret_cast<CPLINFO*>(second);
      info->idIcon = IDI_ARCHIVEFOLDER;
      info->idName = 0;
      info->idInfo = 0;
      info->lData = 0;
      return 0;
    }
    case CPL_NEWINQUIRE: {
      auto* info = reinterpret_cast<NEWCPLINFOW*>(second);
      info->dwSize = sizeof(*info);
      info->dwFlags = 0;
      info->dwHelpContext = 0;
      info->lData = 0;
      info->hIcon = ::LoadIconW(g_instance, MAKEINTRESOURCEW(IDI_ARCHIVEFOLDER));
      wcscpy_s(info->szName, L"ArchiveFolder");
      wcscpy_s(info->szInfo, German()
          ? L"Archivformate und Explorer-Integration"
          : L"Archive formats and Explorer integration");
      info->szHelpFile[0] = L'\0';
      return 0;
    }
    case CPL_DBLCLK:
      if (first == 0) LaunchSettings(window);
      return 0;
    case CPL_STARTWPARMSW:
      if (first == 0) LaunchSettings(window);
      return TRUE;
    default: return 0;
  }
}
