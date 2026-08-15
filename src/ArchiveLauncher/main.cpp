#include <Windows.h>
#include <shellapi.h>

#include <filesystem>
#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, wchar_t*, int) {
  int argc = 0;
  wchar_t** argv = ::CommandLineToArgvW(::GetCommandLineW(), &argc);
  if (argv == nullptr || argc != 2) {
    if (argv != nullptr) ::LocalFree(argv);
    return ERROR_INVALID_PARAMETER;
  }
  const std::filesystem::path archive(argv[1]);
  ::LocalFree(argv);
  if (archive.empty() || archive.is_relative() ||
      !std::filesystem::is_regular_file(archive)) {
    return ERROR_FILE_NOT_FOUND;
  }
  // Keep namespace binding inside explorer.exe.  Calling
  // SHOpenFolderAndSelectItems here causes Windows 7 to instantiate the shell
  // view in this short-lived launcher process.  A single composite parsing
  // name makes Explorer bind our CLSID first and then pass the archive path to
  // ArchiveFolder::ParseDisplayName, so native handlers such as CAB cannot win.
  const std::wstring target =
      L"::{7D338E5A-94D8-4B82-A886-5257B5B9D493}\\" + archive.wstring();
  const std::wstring parameters = L"/e,\"" + target + L"\"";
  const HINSTANCE launched = ::ShellExecuteW(
      nullptr, L"open", L"explorer.exe", parameters.c_str(), nullptr,
      SW_SHOWNORMAL);
  const auto value = reinterpret_cast<INT_PTR>(launched);
  return value > 32 ? 0 : static_cast<int>(value);
}
