#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <CommCtrl.h>
#include <ShlObj.h>
#include <shellapi.h>
#include "resource.h"

#include <array>
#include <filesystem>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
constexpr wchar_t kClsid[] = L"{7D338E5A-94D8-4B82-A886-5257B5B9D493}";
constexpr wchar_t kDelegate[] = L"{64CFE446-4B0E-4CC7-9BE2-D1762C301F91}";
constexpr wchar_t kIconHandler[] = L"{92C1B288-B544-49F7-9D08-DAB46AB5A311}";
constexpr wchar_t kArchiveProgId[] = L"ArchiveFolder.Archive";
enum class FormatGroup : int { Archive = 1, Package, DiskImage, FileSystem };
struct FormatEntry {
  std::wstring_view extension;
  std::wstring_view english;
  std::wstring_view german;
  FormatGroup group;
  int icon;
  bool default_enabled;
};

#define F(ext, en, de, group, icon, enabled) \
  FormatEntry{L##ext, L##en, L##de, FormatGroup::group, icon, enabled}
constexpr auto kFormats = std::to_array<FormatEntry>({
  F(".001", "Split volume", "Geteiltes Archiv", Archive, IDI_FORMAT_001, true),
  F(".7z", "7-Zip archive", "7-Zip-Archiv", Archive, IDI_FORMAT_7Z, true),
  F(".a", "Unix ar archive", "Unix-ar-Archiv", Archive, IDI_ARCHIVEFOLDER, false),
  F(".ar", "Unix ar archive", "Unix-ar-Archiv", Archive, IDI_ARCHIVEFOLDER, true),
  F(".arj", "ARJ archive", "ARJ-Archiv", Archive, IDI_FORMAT_ARJ, false),
  F(".br", "Brotli stream", "Brotli-Datenstrom", Archive, IDI_ARCHIVEFOLDER, true),
  F(".bz2", "BZip2 stream", "BZip2-Datenstrom", Archive, IDI_FORMAT_BZ2, true),
  F(".bzip2", "BZip2 stream", "BZip2-Datenstrom", Archive, IDI_FORMAT_BZ2, false),
  F(".cab", "Cabinet archive", "Cabinet-Archiv", Archive, IDI_FORMAT_CAB, true),
  F(".cpio", "Unix CPIO archive", "Unix-CPIO-Archiv", Archive, IDI_FORMAT_CPIO, true),
  F(".gz", "GZip stream", "GZip-Datenstrom", Archive, IDI_FORMAT_GZ, true),
  F(".gzip", "GZip stream", "GZip-Datenstrom", Archive, IDI_FORMAT_GZ, false),
  F(".lha", "LHA archive", "LHA-Archiv", Archive, IDI_FORMAT_LHA, false),
  F(".lzh", "LZH archive", "LZH-Archiv", Archive, IDI_FORMAT_LZH, false),
  F(".lib", "Unix ar library", "Unix-ar-Bibliothek", Archive, IDI_ARCHIVEFOLDER, false),
  F(".lzma", "LZMA stream", "LZMA-Datenstrom", Archive, IDI_ARCHIVEFOLDER, false),
  F(".rar", "RAR archive", "RAR-Archiv", Archive, IDI_FORMAT_RAR, true),
  F(".tar", "TAR archive", "TAR-Archiv", Archive, IDI_FORMAT_TAR, true),
  F(".taz", "TAR + Compress", "TAR + Compress", Archive, IDI_FORMAT_Z, false),
  F(".tbz", "TAR + BZip2", "TAR + BZip2", Archive, IDI_FORMAT_BZ2, true),
  F(".tbz2", "TAR + BZip2", "TAR + BZip2", Archive, IDI_FORMAT_BZ2, true),
  F(".tgz", "TAR + GZip", "TAR + GZip", Archive, IDI_FORMAT_GZ, true),
  F(".tpz", "TAR + GZip", "TAR + GZip", Archive, IDI_FORMAT_GZ, false),
  F(".txz", "TAR + XZ", "TAR + XZ", Archive, IDI_FORMAT_XZ, true),
  F(".tzst", "TAR + Zstandard", "TAR + Zstandard", Archive, IDI_FORMAT_ZST, true),
  F(".xz", "XZ stream", "XZ-Datenstrom", Archive, IDI_FORMAT_XZ, true),
  F(".z", "Compress stream", "Compress-Datenstrom", Archive, IDI_FORMAT_Z, false),
  F(".zip", "ZIP archive", "ZIP-Archiv", Archive, IDI_FORMAT_ZIP, true),
  F(".zipx", "Extended ZIP archive", "Erweitertes ZIP-Archiv", Archive, IDI_FORMAT_ZIP, false),
  F(".zst", "Zstandard stream", "Zstandard-Datenstrom", Archive, IDI_FORMAT_ZST, true),

  F(".apk", "Android package", "Android-Paket", Package, IDI_FORMAT_ZIP, false),
  F(".appx", "Windows app package", "Windows-App-Paket", Package, IDI_FORMAT_ZIP, false),
  F(".chm", "Compiled HTML help", "Kompilierte HTML-Hilfe", Package, IDI_ARCHIVEFOLDER, false),
  F(".deb", "Debian package", "Debian-Paket", Package, IDI_FORMAT_DEB, true),
  F(".epub", "EPUB publication", "EPUB-Publikation", Package, IDI_FORMAT_ZIP, false),
  F(".esd", "Electronic Software Download", "Windows-ESD-Abbild", Package, IDI_FORMAT_WIM, false),
  F(".ipa", "Apple application package", "Apple-App-Paket", Package, IDI_FORMAT_ZIP, false),
  F(".jar", "Java archive", "Java-Archiv", Package, IDI_FORMAT_ZIP, false),
  F(".msi", "Windows Installer package", "Windows-Installer-Paket", Package, IDI_ARCHIVEFOLDER, false),
  F(".msp", "Windows Installer patch", "Windows-Installer-Patch", Package, IDI_ARCHIVEFOLDER, false),
  F(".msm", "Windows Installer merge module", "Windows-Installer-Mergemodul", Package, IDI_ARCHIVEFOLDER, false),
  F(".nsis", "NSIS installer", "NSIS-Installer", Package, IDI_ARCHIVEFOLDER, false),
  F(".pkg", "XAR package", "XAR-Paket", Package, IDI_FORMAT_XAR, false),
  F(".ppkg", "Windows provisioning package", "Windows-Bereitstellungspaket", Package, IDI_FORMAT_WIM, false),
  F(".rpm", "RPM package", "RPM-Paket", Package, IDI_FORMAT_RPM, false),
  F(".swm", "Split Windows image", "Geteiltes Windows-Abbild", Package, IDI_FORMAT_WIM, false),
  F(".udeb", "Debian micro package", "Debian-Mikropaket", Package, IDI_FORMAT_DEB, false),
  F(".wim", "Windows Imaging", "Windows-Abbild", Package, IDI_FORMAT_WIM, true),
  F(".xar", "XAR archive", "XAR-Archiv", Package, IDI_FORMAT_XAR, false),
  F(".xip", "Signed XAR package", "Signiertes XAR-Paket", Package, IDI_FORMAT_XAR, false),
  F(".xpi", "Mozilla extension package", "Mozilla-Erweiterungspaket", Package, IDI_FORMAT_ZIP, false),

  F(".dmg", "Apple disk image", "Apple-Datenträgerabbild", DiskImage, IDI_FORMAT_DMG, false),
  F(".img", "Raw or filesystem image", "Roh- oder Dateisystemabbild", DiskImage, IDI_FORMAT_ISO, false),
  F(".iso", "ISO/UDF optical image", "Optisches ISO/UDF-Abbild", DiskImage, IDI_FORMAT_ISO, false),
  F(".ova", "Open virtualization appliance", "Open-Virtualization-Appliance", DiskImage, IDI_FORMAT_TAR, false),
  F(".qcow", "QEMU disk image", "QEMU-Datenträgerabbild", DiskImage, IDI_FORMAT_VHD, false),
  F(".qcow2", "QEMU QCOW2 disk image", "QEMU-QCOW2-Abbild", DiskImage, IDI_FORMAT_VHD, false),
  F(".qcow2c", "Compressed QCOW2 image", "Komprimiertes QCOW2-Abbild", DiskImage, IDI_FORMAT_VHD, false),
  F(".vdi", "VirtualBox disk image", "VirtualBox-Datenträgerabbild", DiskImage, IDI_FORMAT_VHD, false),
  F(".vhd", "Virtual hard disk", "Virtuelle Festplatte", DiskImage, IDI_FORMAT_VHD, false),
  F(".vhdx", "Virtual hard disk v2", "Virtuelle Festplatte v2", DiskImage, IDI_FORMAT_VHD, false),
  F(".avhdx", "Hyper-V differencing disk", "Hyper-V-Differenzdatenträger", DiskImage, IDI_FORMAT_VHD, false),
  F(".vmdk", "VMware virtual disk", "Virtuelle VMware-Festplatte", DiskImage, IDI_FORMAT_VHD, false),

  F(".apfs", "Apple APFS image", "Apple-APFS-Abbild", FileSystem, IDI_FORMAT_APFS, false),
  F(".apm", "Apple partition map", "Apple-Partitionstabelle", FileSystem, IDI_FORMAT_APM, false),
  F(".cramfs", "CramFS image", "CramFS-Abbild", FileSystem, IDI_FORMAT_SQFS, false),
  F(".ext", "Linux ext image", "Linux-ext-Abbild", FileSystem, IDI_FORMAT_SQFS, false),
  F(".ext2", "Linux ext2 image", "Linux-ext2-Abbild", FileSystem, IDI_FORMAT_SQFS, false),
  F(".ext3", "Linux ext3 image", "Linux-ext3-Abbild", FileSystem, IDI_FORMAT_SQFS, false),
  F(".ext4", "Linux ext4 image", "Linux-ext4-Abbild", FileSystem, IDI_FORMAT_SQFS, false),
  F(".fat", "FAT filesystem image", "FAT-Dateisystemabbild", FileSystem, IDI_FORMAT_FAT, false),
  F(".gpt", "GUID partition table", "GUID-Partitionstabelle", FileSystem, IDI_FORMAT_VHD, false),
  F(".hfs", "Apple HFS image", "Apple-HFS-Abbild", FileSystem, IDI_FORMAT_HFS, false),
  F(".hfsx", "Apple HFSX image", "Apple-HFSX-Abbild", FileSystem, IDI_FORMAT_HFS, false),
  F(".lpimg", "Android logical partition image", "Logisches Android-Partitionsabbild", FileSystem, IDI_FORMAT_VHD, false),
  F(".mbr", "Master boot record image", "Master-Boot-Record-Abbild", FileSystem, IDI_FORMAT_VHD, false),
  F(".ntfs", "NTFS filesystem image", "NTFS-Dateisystemabbild", FileSystem, IDI_FORMAT_NTFS, false),
  F(".simg", "Android sparse image", "Android-Sparse-Abbild", FileSystem, IDI_FORMAT_VHD, false),
  F(".squashfs", "SquashFS image", "SquashFS-Abbild", FileSystem, IDI_FORMAT_SQFS, false),
  F(".udf", "UDF filesystem image", "UDF-Dateisystemabbild", FileSystem, IDI_FORMAT_ISO, false),
});
#undef F

enum : int { kList = 100, kAll, kNone, kDefaults, kApply, kClose,
             kVerify, kLog, kFolder, kRefresh, kForce, kStatus };

bool German() {
  return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_GERMAN;
}

const wchar_t* Text(const wchar_t* english, const wchar_t* german) {
  return German() ? german : english;
}

struct RegKey final {
  HKEY value = nullptr;
  ~RegKey() { if (value != nullptr) ::RegCloseKey(value); }
  RegKey() = default;
  RegKey(const RegKey&) = delete;
  RegKey& operator=(const RegKey&) = delete;
  RegKey(RegKey&& other) noexcept : value(other.value) { other.value = nullptr; }
};

void Check(const LONG error, const char* operation) {
  if (error != ERROR_SUCCESS) {
    throw std::runtime_error(std::string(operation) + " failed: " +
                             std::to_string(error));
  }
}

RegKey CreateKey(const std::wstring& path) {
  RegKey key;
  Check(::RegCreateKeyExW(HKEY_CURRENT_USER, path.c_str(), 0, nullptr, 0,
                          KEY_READ | KEY_WRITE, nullptr, &key.value, nullptr),
        "RegCreateKeyExW");
  return key;
}

std::optional<std::wstring> ReadString(HKEY root, const std::wstring& path,
                                       const wchar_t* name = nullptr) {
  DWORD type = 0, bytes = 0;
  LONG result = ::RegGetValueW(root, path.c_str(), name,
                               RRF_RT_REG_SZ, &type, nullptr, &bytes);
  if (result == ERROR_FILE_NOT_FOUND) return std::nullopt;
  Check(result, "RegGetValueW");
  std::wstring value(bytes / sizeof(wchar_t), L'\0');
  Check(::RegGetValueW(root, path.c_str(), name, RRF_RT_REG_SZ, &type,
                       value.data(), &bytes), "RegGetValueW");
  while (!value.empty() && value.back() == L'\0') value.pop_back();
  return value;
}

std::vector<std::wstring> ReadMultiString(const std::wstring& path,
                                          const wchar_t* name) {
  DWORD type = 0, bytes = 0;
  LONG result = ::RegGetValueW(HKEY_CURRENT_USER, path.c_str(), name,
                               RRF_RT_REG_MULTI_SZ, &type, nullptr, &bytes);
  if (result == ERROR_FILE_NOT_FOUND) return {};
  Check(result, "RegGetValueW");
  std::vector<wchar_t> data(bytes / sizeof(wchar_t) + 1, L'\0');
  Check(::RegGetValueW(HKEY_CURRENT_USER, path.c_str(), name,
                       RRF_RT_REG_MULTI_SZ, &type, data.data(), &bytes),
        "RegGetValueW");
  std::vector<std::wstring> values;
  for (const wchar_t* item = data.data(); *item != L'\0';
       item += wcslen(item) + 1) values.emplace_back(item);
  return values;
}

bool HasRecord(const std::vector<std::wstring>& records,
               const std::wstring_view extension) {
  const std::wstring prefix = std::wstring(extension) + L"\t";
  for (const auto& record : records) {
    if (_wcsnicmp(record.c_str(), prefix.c_str(), prefix.size()) == 0) return true;
  }
  return false;
}

void CaptureRecord(std::vector<std::wstring>& records,
                   const std::wstring_view extension,
                   const std::wstring& registry_path) {
  if (HasRecord(records, extension)) return;
  const auto value = ReadString(HKEY_CURRENT_USER, registry_path);
  records.emplace_back(std::wstring(extension) +
      (value.has_value() ? L"\t1\t" + *value : L"\t0\t"));
}

void SetString(HKEY key, const wchar_t* name, const std::wstring_view value) {
  Check(::RegSetValueExW(key, name, 0, REG_SZ,
                         reinterpret_cast<const BYTE*>(value.data()),
                         static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))),
        "RegSetValueExW");
}

void SetMultiString(HKEY key, const wchar_t* name,
                    const std::vector<std::wstring>& values) {
  std::vector<wchar_t> data;
  for (const auto& value : values) {
    data.insert(data.end(), value.begin(), value.end());
    data.push_back(L'\0');
  }
  data.push_back(L'\0');
  Check(::RegSetValueExW(key, name, 0, REG_MULTI_SZ,
                         reinterpret_cast<const BYTE*>(data.data()),
                         static_cast<DWORD>(data.size() * sizeof(wchar_t))),
        "RegSetValueExW");
}

std::wstring AssociationBase(const std::wstring_view extension) {
  return L"Software\\Classes\\SystemFileAssociations\\" +
         std::wstring(extension);
}

bool Enabled(const std::wstring_view extension) {
  const auto value = ReadString(HKEY_CURRENT_USER,
      AssociationBase(extension) + L"\\CLSID");
  return value.has_value() && _wcsicmp(value->c_str(), kClsid) == 0;
}

std::wstring ExtensionBase(const std::wstring_view extension) {
  return L"Software\\Classes\\" + std::wstring(extension);
}

std::wstring UserChoiceBase(const std::wstring_view extension) {
  return L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\FileExts\\" +
         std::wstring(extension) + L"\\UserChoice";
}

void SetDefaultAssociation(const std::wstring_view extension) {
  auto key = CreateKey(ExtensionBase(extension));
  SetString(key.value, nullptr, kArchiveProgId);
}

void RestoreDefaultAssociation(const std::wstring_view extension,
                               const std::vector<std::wstring>& previous) {
  const auto current = ReadString(HKEY_CURRENT_USER, ExtensionBase(extension));
  if (!current.has_value() || _wcsicmp(current->c_str(), kArchiveProgId) != 0) return;
  const std::wstring prefix = std::wstring(extension) + L"\t";
  std::optional<std::wstring> restore;
  for (const auto& record : previous) {
    if (_wcsnicmp(record.c_str(), prefix.c_str(), prefix.size()) != 0) continue;
    const std::size_t second = record.find(L'\t', prefix.size());
    if (second != std::wstring::npos &&
        record.substr(prefix.size(), second - prefix.size()) == L"1") {
      restore = record.substr(second + 1);
    }
    break;
  }
  if (restore.has_value()) {
    auto key = CreateKey(ExtensionBase(extension));
    SetString(key.value, nullptr, *restore);
  } else {
    ::RegDeleteTreeW(HKEY_CURRENT_USER, ExtensionBase(extension).c_str());
  }
}

const wchar_t* DoubleClickStatus(const std::wstring_view extension) {
  const auto choice = ReadString(HKEY_CURRENT_USER, UserChoiceBase(extension),
                                 L"ProgId");
  if (choice.has_value() && _wcsicmp(choice->c_str(), kArchiveProgId) != 0) {
    return Text(L"Blocked", L"Gesperrt");
  }
  if (choice.has_value() && _wcsicmp(choice->c_str(), kArchiveProgId) == 0) {
    return L"ArchiveFolder";
  }
  const auto direct = ReadString(HKEY_CURRENT_USER, ExtensionBase(extension));
  return direct.has_value() && _wcsicmp(direct->c_str(), kArchiveProgId) == 0
             ? L"ArchiveFolder"
             : Text(L"Other", L"Andere");
}

int IconResource(const std::wstring_view extension) {
  for (const auto& format : kFormats) {
    if (extension == format.extension) return format.icon;
  }
  return IDI_ARCHIVEFOLDER;
}

std::wstring IconLocation(const std::wstring_view extension,
                          const std::filesystem::path& binary_root) {
  return L"\"" + (binary_root / L"ArchiveFolderSettings.exe").wstring() +
         L"\",-" + std::to_wstring(IconResource(extension));
}

void Enable(const std::wstring_view extension,
            const std::filesystem::path& binary_root) {
  auto clsid = CreateKey(AssociationBase(extension) + L"\\CLSID");
  SetString(clsid.value, nullptr, kClsid);
  auto verb = CreateKey(AssociationBase(extension) +
                        L"\\shell\\ArchiveFolder.Browse");
  SetString(verb.value, nullptr, L"Browse with ArchiveFolder");
  SetString(verb.value, L"MultiSelectModel", L"Single");
  auto command = CreateKey(AssociationBase(extension) +
                           L"\\shell\\ArchiveFolder.Browse\\command");
  wchar_t windows[MAX_PATH]{};
  ::GetWindowsDirectoryW(windows, MAX_PATH);
  SetString(command.value, nullptr,
            L"\"" + std::wstring(windows) + L"\\explorer.exe\" /idlist,%I,%L");
  SetString(command.value, L"DelegateExecute", kDelegate);
  auto icon = CreateKey(AssociationBase(extension) + L"\\DefaultIcon");
  SetString(icon.value, nullptr, IconLocation(extension, binary_root));
  auto handler = CreateKey(AssociationBase(extension) + L"\\ShellEx\\IconHandler");
  SetString(handler.value, nullptr, kIconHandler);
}

void Disable(const std::wstring_view extension,
             const std::vector<std::wstring>& previous,
             const std::vector<std::wstring>& previous_icons,
             const std::vector<std::wstring>& previous_icon_handlers,
             const std::filesystem::path& binary_root) {
  const std::wstring base = AssociationBase(extension);
  ::RegDeleteTreeW(HKEY_CURRENT_USER,
                   (base + L"\\shell\\ArchiveFolder.Browse").c_str());
  const std::wstring prefix = std::wstring(extension) + L"\t";
  if (Enabled(extension)) {
    std::optional<std::wstring> restore;
    for (const auto& record : previous) {
      if (_wcsnicmp(record.c_str(), prefix.c_str(), prefix.size()) != 0) continue;
      const std::size_t second = record.find(L'\t', prefix.size());
      if (second != std::wstring::npos &&
          record.substr(prefix.size(), second - prefix.size()) == L"1") {
        restore = record.substr(second + 1);
      }
      break;
    }
    if (restore.has_value()) {
      auto key = CreateKey(base + L"\\CLSID");
      SetString(key.value, nullptr, *restore);
    } else {
      ::RegDeleteTreeW(HKEY_CURRENT_USER, (base + L"\\CLSID").c_str());
    }
  }
  const std::wstring icon_path = base + L"\\DefaultIcon";
  const auto current_icon = ReadString(HKEY_CURRENT_USER, icon_path);
  if (current_icon.has_value() &&
      _wcsicmp(current_icon->c_str(),
               IconLocation(extension, binary_root).c_str()) == 0) {
    std::optional<std::wstring> restore_icon;
    for (const auto& record : previous_icons) {
      if (_wcsnicmp(record.c_str(), prefix.c_str(), prefix.size()) != 0) continue;
      const std::size_t second = record.find(L'\t', prefix.size());
      if (second != std::wstring::npos &&
          record.substr(prefix.size(), second - prefix.size()) == L"1") {
        restore_icon = record.substr(second + 1);
      }
      break;
    }
    if (restore_icon.has_value()) {
      auto icon = CreateKey(icon_path);
      SetString(icon.value, nullptr, *restore_icon);
    } else {
      ::RegDeleteTreeW(HKEY_CURRENT_USER, icon_path.c_str());
    }
  }
  const std::wstring handler_path = base + L"\\ShellEx\\IconHandler";
  const auto current_handler = ReadString(HKEY_CURRENT_USER, handler_path);
  if (current_handler.has_value() &&
      _wcsicmp(current_handler->c_str(), kIconHandler) == 0) {
    std::optional<std::wstring> restore_handler;
    for (const auto& record : previous_icon_handlers) {
      if (_wcsnicmp(record.c_str(), prefix.c_str(), prefix.size()) != 0) continue;
      const std::size_t second = record.find(L'\t', prefix.size());
      if (second != std::wstring::npos &&
          record.substr(prefix.size(), second - prefix.size()) == L"1") {
        restore_handler = record.substr(second + 1);
      }
      break;
    }
    if (restore_handler.has_value()) {
      auto handler = CreateKey(handler_path);
      SetString(handler.value, nullptr, *restore_handler);
    } else {
      ::RegDeleteTreeW(HKEY_CURRENT_USER, handler_path.c_str());
    }
  }
}

std::filesystem::path BinaryDirectory() {
  const auto value = ReadString(HKEY_CURRENT_USER, L"Software\\ArchiveFolder",
                                L"BinaryDirectory");
  if (!value.has_value()) throw std::runtime_error("ArchiveFolder is not registered");
  return *value;
}

void NotifyShell() {
  ::SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

std::set<std::wstring> QueryBackendFormats(const std::filesystem::path& root) {
  SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
  HANDLE read_pipe = nullptr, write_pipe = nullptr;
  if (!::CreatePipe(&read_pipe, &write_pipe, &security, 0)) return {};
  ::SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);
  const auto host = root / L"ArchiveHost.exe";
  const auto library = root / L"7z.dll";
  std::wstring command = L"\"" + host.wstring() + L"\" --formats \"" +
                         library.wstring() + L"\"";
  std::vector<wchar_t> mutable_command(command.begin(), command.end());
  mutable_command.push_back(L'\0');
  STARTUPINFOW startup{sizeof(startup)};
  startup.dwFlags = STARTF_USESTDHANDLES;
  startup.hStdOutput = write_pipe;
  startup.hStdError = write_pipe;
  startup.hStdInput = ::GetStdHandle(STD_INPUT_HANDLE);
  PROCESS_INFORMATION process{};
  const BOOL created = ::CreateProcessW(host.c_str(), mutable_command.data(),
      nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, root.c_str(),
      &startup, &process);
  ::CloseHandle(write_pipe);
  if (!created) { ::CloseHandle(read_pipe); return {}; }
  std::string output;
  std::array<char, 4096> buffer{};
  const ULONGLONG deadline = ::GetTickCount64() + 10000;
  for (;;) {
    DWORD available = 0;
    if (!::PeekNamedPipe(read_pipe, nullptr, 0, nullptr, &available, nullptr)) break;
    if (available != 0) {
      DWORD read = 0;
      if (!::ReadFile(read_pipe, buffer.data(),
                      (std::min)(available, static_cast<DWORD>(buffer.size())),
                      &read, nullptr) || read == 0) break;
      output.append(buffer.data(), read);
      continue;
    }
    if (::WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0) break;
    if (::GetTickCount64() >= deadline) {
      ::TerminateProcess(process.hProcess, ERROR_TIMEOUT);
      ::WaitForSingleObject(process.hProcess, 1000);
      break;
    }
    ::Sleep(10);
  }
  ::CloseHandle(read_pipe);
  ::WaitForSingleObject(process.hProcess, 10000);
  DWORD exit_code = 1;
  ::GetExitCodeProcess(process.hProcess, &exit_code);
  ::CloseHandle(process.hThread);
  ::CloseHandle(process.hProcess);
  if (exit_code != 0) return {};
  const int wide_size = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
      output.data(), static_cast<int>(output.size()), nullptr, 0);
  if (wide_size <= 0) return {};
  std::wstring wide(static_cast<std::size_t>(wide_size), L'\0');
  ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, output.data(),
                        static_cast<int>(output.size()), wide.data(), wide_size);
  std::set<std::wstring> formats;
  std::wistringstream lines(wide);
  std::wstring line;
  while (std::getline(lines, line)) {
    std::vector<std::wstring> fields;
    std::size_t start = 0;
    for (;;) {
      const auto end = line.find(L'\t', start);
      fields.push_back(line.substr(start, end == std::wstring::npos ? end : end - start));
      if (end == std::wstring::npos) break;
      start = end + 1;
    }
    if (fields.size() < 4 || fields[0] != L"sevenzip") continue;
    std::wistringstream extensions(fields[3]);
    std::wstring extension;
    while (std::getline(extensions, extension, L',')) {
      for (auto& character : extension) character = static_cast<wchar_t>(towlower(character));
      formats.insert(L"." + extension);
    }
  }
  formats.insert(L".br");  // Built-in isolated Brotli provider.
  return formats;
}

bool BackendSupports(const std::set<std::wstring>& formats,
                     const std::wstring_view extension) {
  if (formats.contains(std::wstring(extension))) return true;
  if (extension == L".tgz") return formats.contains(L".gz");
  if (extension == L".tpz") return formats.contains(L".gz");
  if (extension == L".tbz" || extension == L".tbz2") return formats.contains(L".bz2");
  if (extension == L".txz") return formats.contains(L".xz");
  if (extension == L".tzst") return formats.contains(L".zst");
  if (extension == L".taz") return formats.contains(L".z");
  return false;
}

class App final {
 public:
  explicit App(HWND window) : window_(window), scale_(::GetDpiForWindow(window) / 96.0) {
    CreateControls(); Load();
  }

  void Command(const int id) {
    try {
      switch (id) {
        case kAll: SetChecks(true); break;
        case kNone: SetChecks(false); break;
        case kDefaults: SetDefaults(); break;
        case kApply: Apply(); break;
        case kClose: ::DestroyWindow(window_); break;
        case kVerify: Verify(); break;
        case kLog: OpenLog(); break;
        case kFolder: OpenFolder(); break;
        case kRefresh: Load(); break;
        case kForce: ForceDefaults(); break;
      }
    } catch (const std::exception& error) {
      const std::wstring message = L"Operation failed (" +
                                   std::to_wstring(::GetLastError()) + L").\n" +
                                   std::wstring(error.what(), error.what() + strlen(error.what()));
      ::MessageBoxW(window_, message.c_str(), L"ArchiveFolder", MB_ICONERROR);
    }
  }

 private:
  HWND Add(const wchar_t* type, const wchar_t* text, DWORD style,
           int x, int y, int width, int height, int id) {
    HWND control = ::CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
        S(x), S(y), S(width), S(height), window_,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        ::GetModuleHandleW(nullptr), nullptr);
    ::SendMessageW(control, WM_SETFONT,
                   reinterpret_cast<WPARAM>(::GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return control;
  }

  void CreateControls() {
    Add(L"STATIC", Text(L"Explorer archive formats", L"Explorer-Archivformate"),
        0, 18, 14, 300, 20, 0);
    list_ = Add(WC_LISTVIEWW, L"", LVS_REPORT |
                LVS_SINGLESEL | WS_BORDER | WS_TABSTOP, 18, 38, 382, 330, kList);
    ListView_SetExtendedListViewStyle(list_, LVS_EX_CHECKBOXES | LVS_EX_FULLROWSELECT);
    ListView_EnableGroupView(list_, TRUE);
    const struct { FormatGroup id; const wchar_t* english; const wchar_t* german; } groups[] = {
      {FormatGroup::Archive, L"Archives and streams", L"Archive und Datenströme"},
      {FormatGroup::Package, L"Packages and containers", L"Pakete und Container"},
      {FormatGroup::DiskImage, L"Disk images", L"Datenträgerabbilder"},
      {FormatGroup::FileSystem, L"Filesystems and partitions", L"Dateisysteme und Partitionen"},
    };
    for (const auto& group : groups) {
      LVGROUP value{};
      value.cbSize = sizeof(value);
      value.mask = LVGF_GROUPID | LVGF_HEADER;
      value.iGroupId = static_cast<int>(group.id);
      value.pszHeader = const_cast<wchar_t*>(German() ? group.german : group.english);
      ListView_InsertGroup(list_, -1, &value);
    }
    LVCOLUMNW column{}; column.mask = LVCF_WIDTH | LVCF_TEXT;
    column.cx = S(70); column.pszText = const_cast<wchar_t*>(Text(L"Extension", L"Endung"));
    ListView_InsertColumn(list_, 0, &column);
    column.cx = S(145); column.pszText = const_cast<wchar_t*>(L"Format");
    ListView_InsertColumn(list_, 1, &column);
    column.cx = S(60); column.pszText = const_cast<wchar_t*>(L"Backend");
    ListView_InsertColumn(list_, 2, &column);
    column.cx = S(100); column.pszText = const_cast<wchar_t*>(
        Text(L"Double-click", L"Doppelklick"));
    ListView_InsertColumn(list_, 3, &column);
    for (int index = 0; index < static_cast<int>(kFormats.size()); ++index) {
      const auto& format = kFormats[index];
      LVITEMW item{}; item.mask = LVIF_TEXT | LVIF_GROUPID; item.iItem = index;
      item.iGroupId = static_cast<int>(format.group);
      item.pszText = const_cast<wchar_t*>(format.extension.data());
      ListView_InsertItem(list_, &item);
      ListView_SetItemText(list_, index, 1,
          const_cast<wchar_t*>((German() ? format.german : format.english).data()));
    }
    Add(L"BUTTON", Text(L"Select all", L"Alle wählen"), WS_TABSTOP, 18, 378, 92, 27, kAll);
    Add(L"BUTTON", Text(L"Select none", L"Keine wählen"), WS_TABSTOP, 118, 378, 92, 27, kNone);
    Add(L"BUTTON", Text(L"Defaults", L"Standard"), WS_TABSTOP, 218, 378, 100, 27, kDefaults);
    Add(L"STATIC", Text(L"Diagnostics", L"Diagnose"), 0, 424, 14, 250, 20, 0);
    Add(L"BUTTON", Text(L"Verify installation", L"Installation prüfen"), WS_TABSTOP, 424, 38, 210, 30, kVerify);
    Add(L"BUTTON", Text(L"Open diagnostic log", L"Diagnoseprotokoll öffnen"), WS_TABSTOP, 424, 78, 210, 30, kLog);
    Add(L"BUTTON", Text(L"Open installation folder", L"Installationsordner öffnen"), WS_TABSTOP, 424, 118, 210, 30, kFolder);
    Add(L"BUTTON", Text(L"Refresh backend", L"Backend aktualisieren"), WS_TABSTOP, 424, 158, 210, 30, kRefresh);
    Add(L"BUTTON", Text(L"Force double-click", L"Doppelklick erzwingen"), WS_TABSTOP, 424, 198, 210, 30, kForce);
    status_ = Add(L"STATIC", L"", SS_LEFT, 424, 242, 250, 118, kStatus);
    Add(L"BUTTON", Text(L"Apply", L"Übernehmen"), WS_TABSTOP | BS_DEFPUSHBUTTON, 462, 378, 90, 27, kApply);
    Add(L"BUTTON", Text(L"Close", L"Schließen"), WS_TABSTOP, 562, 378, 90, 27, kClose);
  }

  void Load() {
    std::set<std::wstring> formats;
    std::filesystem::path root;
    try {
      root = BinaryDirectory();
      formats = QueryBackendFormats(root);
    } catch (...) {}
    for (int i = 0; i < static_cast<int>(kFormats.size()); ++i)
    {
      const auto extension = kFormats[i].extension;
      ListView_SetCheckState(list_, i, Enabled(extension));
      ListView_SetItemText(list_, i, 2, const_cast<wchar_t*>(
          BackendSupports(formats, extension) ? Text(L"Yes", L"Ja") : Text(L"No", L"Nein")));
      ListView_SetItemText(list_, i, 3,
          const_cast<wchar_t*>(DoubleClickStatus(extension)));
    }
    try {
      const auto seven_zip = ReadString(HKEY_CURRENT_USER,
          L"Software\\ArchiveFolder", L"SevenZipVersion").value_or(L"unknown");
      const auto brotli = ReadString(HKEY_CURRENT_USER,
          L"Software\\ArchiveFolder", L"BrotliVersion").value_or(L"unknown");
      const std::wstring text = std::wstring(Text(L"Per-user configuration", L"Konfiguration pro Benutzer")) +
          L"\n\n7-Zip: " + seven_zip + L"\nBrotli: " + brotli + L"\n\n" +
          Text(L"Binary directory:", L"Binärverzeichnis:") + L"\n" + root.wstring();
      ::SetWindowTextW(status_, text.c_str());
    } catch (...) {
      ::SetWindowTextW(status_, Text(L"ArchiveFolder is not registered for this user.",
                                     L"ArchiveFolder ist für diesen Benutzer nicht registriert."));
    }
  }

  void SetChecks(bool checked) {
    for (int i = 0; i < static_cast<int>(kFormats.size()); ++i)
      ListView_SetCheckState(list_, i, checked);
  }

  void SetDefaults() {
    for (int i = 0; i < static_cast<int>(kFormats.size()); ++i)
      ListView_SetCheckState(list_, i, kFormats[i].default_enabled);
  }

  void Apply() {
    auto previous = ReadMultiString(L"Software\\ArchiveFolder",
                                           L"PreviousClsidAssociations");
    auto previous_icons = ReadMultiString(L"Software\\ArchiveFolder",
                                                 L"PreviousIconAssociations");
    auto previous_icon_handlers = ReadMultiString(
        L"Software\\ArchiveFolder", L"PreviousIconHandlerAssociations");
    auto previous_defaults = ReadMultiString(
        L"Software\\ArchiveFolder", L"PreviousDefaultAssociations");
    const auto binary_root = BinaryDirectory();
    std::vector<std::wstring> selected;
    for (int i = 0; i < static_cast<int>(kFormats.size()); ++i) {
      const auto extension = kFormats[i].extension;
      if (ListView_GetCheckState(list_, i)) {
        const auto association = AssociationBase(extension);
        CaptureRecord(previous, extension, association + L"\\CLSID");
        CaptureRecord(previous_icons, extension, association + L"\\DefaultIcon");
        CaptureRecord(previous_icon_handlers, extension,
                      association + L"\\ShellEx\\IconHandler");
        CaptureRecord(previous_defaults, extension, ExtensionBase(extension));
        Enable(extension, binary_root);
        SetDefaultAssociation(extension);
        selected.emplace_back(extension);
      } else {
        Disable(extension, previous, previous_icons,
                previous_icon_handlers, binary_root);
        RestoreDefaultAssociation(extension, previous_defaults);
      }
    }
    auto marker = CreateKey(L"Software\\ArchiveFolder");
    SetMultiString(marker.value, L"RegisteredExtensions", selected);
    SetMultiString(marker.value, L"PreviousClsidAssociations", previous);
    SetMultiString(marker.value, L"PreviousIconAssociations", previous_icons);
    SetMultiString(marker.value, L"PreviousIconHandlerAssociations",
                   previous_icon_handlers);
    SetMultiString(marker.value, L"PreviousDefaultAssociations",
                   previous_defaults);
    NotifyShell();
    Load();
    ::SetWindowTextW(status_, Text(L"Settings applied. Explorer associations were refreshed.",
                                   L"Einstellungen übernommen. Explorer-Zuordnungen wurden aktualisiert."));
  }

  void ForceDefaults() {
    const int answer = ::MessageBoxW(
        window_,
        Text(L"This removes Windows UserChoice for the selected formats. "
             L"The protected UserChoice hash cannot be restored automatically. Continue?",
             L"Dadurch wird Windows-UserChoice für die ausgewählten Formate entfernt. "
             L"Der geschützte UserChoice-Hash kann nicht automatisch wiederhergestellt werden. Fortfahren?"),
        Text(L"Force double-click", L"Doppelklick erzwingen"),
        MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2);
    if (answer != IDYES) return;
    for (int i = 0; i < static_cast<int>(kFormats.size()); ++i) {
      if (!ListView_GetCheckState(list_, i)) continue;
      const auto extension = kFormats[i].extension;
      const LONG removed = ::RegDeleteTreeW(
          HKEY_CURRENT_USER, UserChoiceBase(extension).c_str());
      if (removed != ERROR_SUCCESS && removed != ERROR_FILE_NOT_FOUND) {
        Check(removed, "RegDeleteTreeW(UserChoice)");
      }
      SetDefaultAssociation(extension);
    }
    NotifyShell();
    Load();
    ::SetWindowTextW(status_, Text(
        L"Selected double-click associations were forced.",
        L"Ausgewählte Doppelklick-Zuordnungen wurden erzwungen."));
  }

  void Verify() {
    const auto root = BinaryDirectory();
    std::wstring missing;
    for (const auto* name : {L"ArchiveShell.dll", L"ArchiveHost.exe", L"7z.dll",
                             L"ArchiveFolderLauncher.exe",
                             L"ArchiveFolderSettings.exe", L"ArchiveFolder.cpl"}) {
      if (!std::filesystem::is_regular_file(root / name)) missing += L"\n- " + std::wstring(name);
    }
    if (missing.empty()) {
      ::MessageBoxW(window_, Text(L"Installation and COM path are available.",
                                  L"Installation und COM-Pfad sind verfügbar."),
                    Text(L"ArchiveFolder diagnostics", L"ArchiveFolder-Diagnose"), MB_ICONINFORMATION);
    } else {
      ::MessageBoxW(window_, (L"Missing files:" + missing).c_str(),
                    L"ArchiveFolder diagnostics", MB_ICONWARNING);
    }
  }

  void OpenLog() {
    wchar_t local[32768]{};
    DWORD size = ::GetEnvironmentVariableW(L"LOCALAPPDATA", local, 32768);
    if (size == 0 || size >= 32768) throw std::runtime_error("LOCALAPPDATA unavailable");
    const auto log = std::filesystem::path(local) / L"ArchiveFolder" / L"diagnostic.log";
    ::ShellExecuteW(window_, L"open", log.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  }

  void OpenFolder() {
    const auto root = BinaryDirectory();
    ::ShellExecuteW(window_, L"open", root.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  }

  HWND window_ = nullptr;
  HWND list_ = nullptr;
  HWND status_ = nullptr;
  double scale_ = 1.0;
  int S(const int value) const { return static_cast<int>(value * scale_ + 0.5); }
};

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  auto* app = reinterpret_cast<App*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_CREATE) {
    try {
      app = new App(window);
      ::SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
      return 0;
    } catch (...) { return -1; }
  }
  if (message == WM_COMMAND && app != nullptr) {
    app->Command(LOWORD(wparam)); return 0;
  }
  if (message == WM_DESTROY) {
    delete app;
    ::SetWindowLongPtrW(window, GWLP_USERDATA, 0);
    ::PostQuitMessage(0); return 0;
  }
  return ::DefWindowProcW(window, message, wparam, lparam);
}
}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, wchar_t*, int show) {
  using SetDpiFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
  if (const auto user = ::GetModuleHandleW(L"user32.dll")) {
    if (const auto set_dpi = reinterpret_cast<SetDpiFn>(
            ::GetProcAddress(user, "SetProcessDpiAwarenessContext"))) {
      set_dpi(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    }
  }
  HANDLE instance_mutex = ::CreateMutexW(nullptr, FALSE,
                                          L"Local\\ArchiveFolder.Settings");
  if (instance_mutex != nullptr && ::GetLastError() == ERROR_ALREADY_EXISTS) {
    if (HWND existing = ::FindWindowW(L"ArchiveFolder.Settings", nullptr)) {
      ::ShowWindow(existing, SW_RESTORE);
      ::SetForegroundWindow(existing);
    }
    ::CloseHandle(instance_mutex);
    return 0;
  }
  INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_LISTVIEW_CLASSES};
  ::InitCommonControlsEx(&controls);
  WNDCLASSEXW type{sizeof(type)};
  type.lpfnWndProc = WindowProc;
  type.hInstance = instance;
  type.hIcon = static_cast<HICON>(::LoadImageW(
      instance, MAKEINTRESOURCEW(IDI_ARCHIVEFOLDER), IMAGE_ICON, 32, 32,
      LR_DEFAULTCOLOR));
  type.hCursor = ::LoadCursorW(nullptr, IDC_ARROW);
  type.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  type.lpszClassName = L"ArchiveFolder.Settings";
  type.hIconSm = static_cast<HICON>(::LoadImageW(
      instance, MAKEINTRESOURCEW(IDI_ARCHIVEFOLDER), IMAGE_ICON, 16, 16,
      LR_DEFAULTCOLOR));
  if (!::RegisterClassExW(&type)) return 1;
  const UINT dpi = ::GetDpiForSystem();
  const auto scaled = [dpi](const int value) {
    return ::MulDiv(value, static_cast<int>(dpi), 96);
  };
  HWND window = ::CreateWindowExW(WS_EX_APPWINDOW, type.lpszClassName,
      Text(L"ArchiveFolder Settings", L"ArchiveFolder-Einstellungen"),
      WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
      WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, scaled(700), scaled(455), nullptr, nullptr,
      instance, nullptr);
  if (window == nullptr) return 1;
  ::ShowWindow(window, show);
  ::UpdateWindow(window);
  MSG message{};
  while (::GetMessageW(&message, nullptr, 0, 0) > 0) {
    ::TranslateMessage(&message);
    ::DispatchMessageW(&message);
  }
  if (instance_mutex != nullptr) ::CloseHandle(instance_mutex);
  return static_cast<int>(message.wParam);
}
