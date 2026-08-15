#include "archive_shell.h"
#include "shell_host_launcher.h"
#include "shell_ipc_client.h"
#include "shell_snapshot.h"

#include <ShlObj.h>
#include <ShlGuid.h>
#include <Shlwapi.h>
#include <shellapi.h>
#include <servprov.h>
#include <propkey.h>
#include <propsys.h>
#include <propvarutil.h>

#include <atomic>
#include <cstring>
#include <cwchar>
#include <deque>
#include <filesystem>
#include <functional>
#include <limits>
#include <mutex>
#include <new>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

std::atomic<long> g_object_count{0};
std::atomic<long> g_server_locks{0};
HINSTANCE g_module = nullptr;

void Trace(const std::wstring_view message) noexcept {
  try {
    const DWORD required =
        ::GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
    if (required == 0 || required > 32768) return;
    std::vector<wchar_t> local_app_data(required);
    const DWORD copied = ::GetEnvironmentVariableW(
        L"LOCALAPPDATA", local_app_data.data(), required);
    if (copied == 0 || copied >= required) return;
    const std::filesystem::path directory =
        std::filesystem::path(local_app_data.data()) / L"ArchiveFolder";
    if (!::CreateDirectoryW(directory.c_str(), nullptr) &&
        ::GetLastError() != ERROR_ALREADY_EXISTS) {
      return;
    }
    const std::filesystem::path path = directory / L"diagnostic.log";
    HANDLE file = ::CreateFileW(
        path.c_str(), FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    const std::wstring line =
        L"[pid=" + std::to_wstring(::GetCurrentProcessId()) + L" tid=" +
        std::to_wstring(::GetCurrentThreadId()) + L" tick=" +
        std::to_wstring(::GetTickCount64()) + L"] " +
        std::wstring(message) + L"\r\n";
    const int byte_count = ::WideCharToMultiByte(
        CP_UTF8, 0, line.data(), static_cast<int>(line.size()), nullptr, 0,
        nullptr, nullptr);
    if (byte_count > 0) {
      std::vector<char> utf8(static_cast<std::size_t>(byte_count));
      if (::WideCharToMultiByte(CP_UTF8, 0, line.data(),
                                static_cast<int>(line.size()), utf8.data(),
                                byte_count, nullptr, nullptr) == byte_count) {
        DWORD written = 0;
        static_cast<void>(::WriteFile(file, utf8.data(),
                                      static_cast<DWORD>(utf8.size()),
                                      &written, nullptr));
      }
    }
    ::CloseHandle(file);
  } catch (...) {
  }
}

std::wstring GuidText(const GUID& guid) {
  wchar_t text[40]{};
  return ::StringFromGUID2(guid, text, static_cast<int>(std::size(text))) > 0
             ? std::wstring(text)
             : L"{invalid-guid}";
}

std::wstring FormatModifiedTime(const FILETIME& utc) {
  FILETIME local{};
  SYSTEMTIME system{};
  if (!::FileTimeToLocalFileTime(&utc, &local) ||
      !::FileTimeToSystemTime(&local, &system)) {
    return {};
  }
  wchar_t date[64]{};
  wchar_t time[64]{};
  if (::GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &system,
                        nullptr, date, static_cast<int>(std::size(date)),
                        nullptr) == 0 ||
      ::GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &system,
                        nullptr, time,
                        static_cast<int>(std::size(time))) == 0) {
    return {};
  }
  return std::wstring(date) + L" " + time;
}

HRESULT SetString(STRRET* result, const std::wstring_view text) {
  if (result == nullptr) return E_POINTER;
  const std::size_t bytes = (text.size() + 1) * sizeof(wchar_t);
  auto* copy = static_cast<wchar_t*>(::CoTaskMemAlloc(bytes));
  if (copy == nullptr) return E_OUTOFMEMORY;
  std::memcpy(copy, text.data(), text.size() * sizeof(wchar_t));
  copy[text.size()] = L'\0';
  result->uType = STRRET_WSTR;
  result->pOleStr = copy;
  return S_OK;
}

// Archive-specific columns use one private property set; standard columns use
// Windows System.* keys so Explorer supplies its native localized captions and
// formatting.
constexpr GUID kArchiveColumnFormat = {
    0x6f12f4a1, 0x5367, 0x4dda, {0x91, 0x2a, 0x7b, 0x79, 0x42, 0xa4, 0x51, 0x31}};
constexpr PROPERTYKEY kPackedSizeKey{kArchiveColumnFormat, 2};
constexpr PROPERTYKEY kCompressionRatioKey{kArchiveColumnFormat, 3};
constexpr PROPERTYKEY kCompressionMethodKey{kArchiveColumnFormat, 4};

bool GermanUiLanguage() noexcept {
  return PRIMARYLANGID(::GetUserDefaultUILanguage()) == LANG_GERMAN;
}

std::wstring PropertyCaption(const PROPERTYKEY& key,
                             const std::wstring_view fallback) {
  IPropertyDescription* description = nullptr;
  if (SUCCEEDED(::PSGetPropertyDescription(
          key, IID_IPropertyDescription,
          reinterpret_cast<void**>(&description))) &&
      description != nullptr) {
    wchar_t* display = nullptr;
    const HRESULT result = description->GetDisplayName(&display);
    description->Release();
    if (SUCCEEDED(result) && display != nullptr) {
      std::wstring caption(display);
      ::CoTaskMemFree(display);
      if (!caption.empty()) return caption;
    }
  }
  return std::wstring(fallback);
}

std::wstring NativeItemType(const std::wstring& name, const bool directory) {
  SHFILEINFOW info{};
  const wchar_t* lookup = directory ? L"ArchiveFolder" : name.c_str();
  const DWORD attributes =
      directory ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
  if (::SHGetFileInfoW(lookup, attributes, &info, sizeof(info),
                       SHGFI_TYPENAME | SHGFI_USEFILEATTRIBUTES) != 0 &&
      info.szTypeName[0] != L'\0') {
    return info.szTypeName;
  }
  return GermanUiLanguage()
             ? (directory ? L"Dateiordner" : L"Datei")
             : (directory ? L"File folder" : L"File");
}

std::wstring ShellItemDisplayName(
    const archivefolder::shell::ShellItem& item) {
  if (!item.is_status) return item.name;
  if (item.id == archivefolder::shell::kPasswordStatusItemId) {
    return GermanUiLanguage() ? L"Archiv entsperren" : L"Unlock archive";
  }
  return GermanUiLanguage() ? L"Archiv konnte nicht ge\u00f6ffnet werden"
                            : L"Archive could not be opened";
}

std::wstring ShellItemTypeText(
    const archivefolder::shell::ShellItem& item) {
  if (!item.is_status) return NativeItemType(item.name, item.is_directory);
  if (item.id == archivefolder::shell::kPasswordStatusItemId) {
    return GermanUiLanguage() ? L"Kennwort erforderlich"
                              : L"Password required";
  }
  return GermanUiLanguage()
             ? L"Besch\u00e4digtes, unvollst\u00e4ndiges oder nicht unterst\u00fctztes Archiv"
             : L"Corrupt, incomplete, or unsupported archive";
}

std::wstring ArchiveMethodText(
    const archivefolder::shell::ShellItem& entry) {
  if (!entry.method.empty()) return entry.method;
  // Container formats such as plain TAR can report no per-entry compression
  // method through 7-Zip. A regular stored file is nevertheless meaningful to
  // the user and matches the terminology used by archive tools.
  return entry.is_directory || entry.is_status ? L"" : L"Store";
}

std::wstring RequiredEnvironment(const wchar_t* name) {
  const DWORD required = ::GetEnvironmentVariableW(name, nullptr, 0);
  if (required == 0) throw std::runtime_error("IPC smoke environment is missing");
  std::vector<wchar_t> value(required);
  const DWORD copied = ::GetEnvironmentVariableW(name, value.data(), required);
  if (copied == 0 || copied >= required) {
    throw std::runtime_error("IPC smoke environment could not be read");
  }
  return {value.data(), copied};
}

std::shared_ptr<const archivefolder::shell::ShellSnapshot> IpcSmokeSnapshot() {
  const std::wstring token = RequiredEnvironment(L"ARCHIVEFOLDER_TEST_PIPE_TOKEN");
  const std::wstring archive = RequiredEnvironment(L"ARCHIVEFOLDER_TEST_ARCHIVE_PATH");
  const std::wstring generation_text =
      RequiredEnvironment(L"ARCHIVEFOLDER_TEST_GENERATION");
  const std::wstring timeout_text =
      RequiredEnvironment(L"ARCHIVEFOLDER_TEST_TIMEOUT_MS");
  std::size_t generation_end = 0;
  std::size_t timeout_end = 0;
  const std::uint64_t generation = std::stoull(generation_text, &generation_end);
  const unsigned long timeout = std::stoul(timeout_text, &timeout_end);
  if (generation_end != generation_text.size() || generation == 0 ||
      timeout_end != timeout_text.size() || timeout > std::numeric_limits<DWORD>::max()) {
    throw std::invalid_argument("IPC smoke environment contains invalid numbers");
  }
  return archivefolder::shell::LoadSnapshotFromIpc(
      token, std::filesystem::path(archive), generation,
      static_cast<DWORD>(timeout));
}

std::shared_ptr<const archivefolder::shell::ShellSnapshot> LaunchSmokeSnapshot() {
  const std::wstring host = RequiredEnvironment(L"ARCHIVEFOLDER_TEST_HOST_PATH");
  const std::wstring library =
      RequiredEnvironment(L"ARCHIVEFOLDER_TEST_LIBRARY_PATH");
  const std::wstring archive = RequiredEnvironment(L"ARCHIVEFOLDER_TEST_ARCHIVE_PATH");
  const std::wstring timeout_text =
      RequiredEnvironment(L"ARCHIVEFOLDER_TEST_TIMEOUT_MS");
  std::size_t timeout_end = 0;
  const unsigned long timeout = std::stoul(timeout_text, &timeout_end);
  if (timeout_end != timeout_text.size() ||
      timeout > std::numeric_limits<DWORD>::max()) {
    throw std::invalid_argument("launcher smoke timeout is invalid");
  }
  return archivefolder::shell::LaunchHostAndLoadSnapshot(
      std::filesystem::path(host), std::filesystem::path(library),
      std::filesystem::path(archive), static_cast<DWORD>(timeout));
}

struct ActivationConfig final {
  std::filesystem::path host_path;
  std::filesystem::path library_path;
  DWORD timeout_milliseconds = 5000;
  std::optional<std::filesystem::path> open_test_destination;
};

struct SnapshotState;

struct FileOpenRequest final {
  ActivationConfig activation;
  std::filesystem::path archive_path;
  std::wstring entry_path;
  std::wstring file_name;
  std::optional<std::uint64_t> size;
  std::wstring clipboard_path;
  bool is_directory = false;
  std::optional<FILETIME> modified_time;
  bool encrypted = false;
  bool requires_preflight = false;
  std::shared_ptr<archivefolder::shell::ArchiveHostSession> session;
  std::weak_ptr<SnapshotState> snapshot_state;
};

bool IsFirstSplitVolumePath(const std::filesystem::path& path) {
  std::wstring name = path.filename().wstring();
  if (!name.empty()) {
    ::CharLowerBuffW(name.data(), static_cast<DWORD>(name.size()));
  }
  return name.ends_with(L".7z.001") || name.ends_with(L".zip.001");
}

std::wstring SnapshotEntryPath(
    const archivefolder::shell::ShellSnapshot& snapshot,
    std::uint64_t id) {
  std::vector<std::wstring> parts;
  for (std::size_t depth = 0; id != 0; ++depth) {
    if (depth >= 4096) {
      throw std::invalid_argument("archive item hierarchy is too deep");
    }
    const auto* item = snapshot.find(id);
    if (item == nullptr) {
      throw std::invalid_argument("archive item hierarchy is incomplete");
    }
    parts.push_back(item->name);
    id = item->parent_id;
  }
  std::wstring path;
  for (auto part = parts.rbegin(); part != parts.rend(); ++part) {
    if (!path.empty()) path.push_back(L'\\');
    path += *part;
  }
  if (path.empty() || path.size() > 32767) {
    throw std::invalid_argument("archive item path is invalid");
  }
  return path;
}

std::filesystem::path ModuleDirectory() {
  std::vector<wchar_t> path(512);
  for (;;) {
    const DWORD copied = ::GetModuleFileNameW(g_module, path.data(),
                                               static_cast<DWORD>(path.size()));
    if (copied == 0) throw std::runtime_error("ArchiveShell module path is unavailable");
    if (copied + 1 < path.size()) {
      return std::filesystem::path(std::wstring(path.data(), copied)).parent_path();
    }
    if (path.size() >= 32768) throw std::length_error("ArchiveShell module path is too long");
    path.resize((std::min)(path.size() * 2, std::size_t{32768}));
  }
}

ActivationConfig AsyncSmokeConfig() {
  const std::wstring timeout_text =
      RequiredEnvironment(L"ARCHIVEFOLDER_TEST_TIMEOUT_MS");
  std::size_t timeout_end = 0;
  const unsigned long timeout = std::stoul(timeout_text, &timeout_end);
  if (timeout_end != timeout_text.size() ||
      timeout > std::numeric_limits<DWORD>::max()) {
    throw std::invalid_argument("async smoke timeout is invalid");
  }
  ActivationConfig config{
      RequiredEnvironment(L"ARCHIVEFOLDER_TEST_HOST_PATH"),
      RequiredEnvironment(L"ARCHIVEFOLDER_TEST_LIBRARY_PATH"),
      static_cast<DWORD>(timeout)};
  const DWORD destination_size = ::GetEnvironmentVariableW(
      L"ARCHIVEFOLDER_TEST_OPEN_DESTINATION", nullptr, 0);
  if (destination_size != 0 && destination_size <= 32768) {
    std::vector<wchar_t> destination(destination_size);
    const DWORD copied = ::GetEnvironmentVariableW(
        L"ARCHIVEFOLDER_TEST_OPEN_DESTINATION", destination.data(),
        destination_size);
    if (copied != 0 && copied < destination_size) {
      config.open_test_destination =
          std::filesystem::path(destination.data());
    }
  }
  return config;
}

struct SnapshotState final {
  explicit SnapshotState(
      std::shared_ptr<const archivefolder::shell::ShellSnapshot> initial)
      : snapshot(std::move(initial)) {}

  std::atomic<std::shared_ptr<const archivefolder::shell::ShellSnapshot>>
      snapshot;
  std::atomic<std::shared_ptr<archivefolder::shell::ArchiveHostSession>> session;
  std::atomic<bool> invalidated = false;
  std::mutex activation_lock;
  bool activation_started = false;
};

struct SnapshotCache final {
  std::mutex lock;
  std::unordered_map<std::wstring, std::weak_ptr<SnapshotState>> entries;
  std::deque<std::wstring> insertion_order;
};

SnapshotCache& ProcessSnapshotCache() {
  // Intentionally process-lifetime storage. Avoiding static destruction inside
  // DllMain is preferable for an Explorer in-process extension.
  static auto* cache = new SnapshotCache();
  return *cache;
}

std::wstring CachePathText(const std::filesystem::path& path) {
  std::wstring text = path.lexically_normal().wstring();
  if (!text.empty()) {
    ::CharLowerBuffW(text.data(), static_cast<DWORD>(text.size()));
  }
  return text;
}

std::wstring ArchiveViewKey(const std::filesystem::path& archive_path,
                            const ActivationConfig& activation) {
  // A live namespace view must keep one immutable snapshot identity even when
  // Explorer observes filesystem changes underneath it. Volume integrity is
  // revalidated by ArchiveHost before every transfer. Because the cache stores
  // weak references, a newly opened view gets a fresh listing once all prior
  // views have released this state.
  return CachePathText(archive_path) + L"|" +
         CachePathText(activation.host_path) + L"|" +
         CachePathText(activation.library_path);
}

std::pair<std::shared_ptr<SnapshotState>, bool> AcquireArchiveState(
    const std::filesystem::path& archive_path,
    const ActivationConfig& activation) {
  const std::wstring key = ArchiveViewKey(archive_path, activation);
  auto& cache = ProcessSnapshotCache();
  std::lock_guard lock(cache.lock);
  const auto existing = cache.entries.find(key);
  if (existing != cache.entries.end()) {
    if (auto state = existing->second.lock();
        state && !state->invalidated.load(std::memory_order_acquire)) {
      return {std::move(state), true};
    }
    cache.entries.erase(existing);
    std::erase(cache.insertion_order, key);
  }

  auto state = std::make_shared<SnapshotState>(
      archivefolder::shell::EmptySnapshot());
  cache.entries.emplace(key, std::weak_ptr<SnapshotState>(state));
  cache.insertion_order.push_back(key);
  constexpr std::size_t kMaximumCachedArchives = 64;
  while (cache.insertion_order.size() > kMaximumCachedArchives) {
    const std::wstring oldest = std::move(cache.insertion_order.front());
    cache.insertion_order.pop_front();
    cache.entries.erase(oldest);
  }
  return {std::move(state), false};
}

class SnapshotSource final {
 public:
  SnapshotSource(std::shared_ptr<const archivefolder::shell::ShellSnapshot> snapshot,
                 std::optional<ActivationConfig> activation)
      : state_(std::make_shared<SnapshotState>(std::move(snapshot))),
        activation_(std::move(activation)) {}

  [[nodiscard]] std::shared_ptr<const archivefolder::shell::ShellSnapshot>
  current() const noexcept {
    return state_.load(std::memory_order_acquire)->snapshot.load(
        std::memory_order_acquire);
  }

  [[nodiscard]] std::shared_ptr<SnapshotSource> fork_empty() const {
    return std::make_shared<SnapshotSource>(
        archivefolder::shell::EmptySnapshot(), activation_);
  }

  [[nodiscard]] std::optional<FileOpenRequest> file_open_request(
      const std::uint64_t id) const {
    if (!activation_.has_value()) return std::nullopt;
    const auto archive_path = archive_path_.load(std::memory_order_acquire);
    if (archive_path == nullptr) return std::nullopt;
    const auto snapshot = current();
    const auto* item = snapshot->find(id);
    if (item == nullptr || item->is_directory || item->is_status) {
      return std::nullopt;
    }
    FileOpenRequest request{*activation_, *archive_path,
                           SnapshotEntryPath(*snapshot, id), item->name,
                           item->size, item->name, false,
                           item->modified_time, item->encrypted,
                           item->encrypted ||
                               IsFirstSplitVolumePath(*archive_path)};
    request.session = state_.load(std::memory_order_acquire)->session.load(
        std::memory_order_acquire);
    request.snapshot_state = state_.load(std::memory_order_acquire);
    return request;
  }

  [[nodiscard]] std::optional<std::vector<FileOpenRequest>>
  folder_copy_requests(const std::uint64_t id) const {
    if (!activation_.has_value()) return std::nullopt;
    const auto archive_path = archive_path_.load(std::memory_order_acquire);
    if (archive_path == nullptr) return std::nullopt;
    const auto snapshot = current();
    const auto* root = snapshot->find(id);
    if (root == nullptr || !root->is_directory) return std::nullopt;
    std::vector<FileOpenRequest> requests;
    const auto append = [&](const auto& self, const std::uint64_t item_id,
                            const std::wstring& clipboard_path,
                            const std::size_t depth) -> void {
      if (depth >= 4096) {
        throw std::invalid_argument("archive folder hierarchy is too deep");
      }
      const auto* item = snapshot->find(item_id);
      if (item == nullptr) {
        throw std::invalid_argument("archive folder hierarchy is incomplete");
      }
      if (!item->is_directory) {
        requests.push_back(FileOpenRequest{
            *activation_, *archive_path,
            SnapshotEntryPath(*snapshot, item_id), item->name, item->size,
            clipboard_path, false, item->modified_time, item->encrypted,
            item->encrypted || IsFirstSplitVolumePath(*archive_path)});
        requests.back().session = state_.load(std::memory_order_acquire)->session.load(
            std::memory_order_acquire);
        requests.back().snapshot_state = state_.load(std::memory_order_acquire);
        return;
      }
      const std::size_t descendants_before = requests.size();
      for (const std::uint64_t child_id : snapshot->children(
               item_id, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS)) {
        const auto* child = snapshot->find(child_id);
        if (child == nullptr) {
          throw std::invalid_argument("archive folder child is unavailable");
        }
        self(self, child_id, clipboard_path + L"\\" + child->name,
             depth + 1);
      }
      if (requests.size() == descendants_before) {
        requests.push_back(FileOpenRequest{
            *activation_, *archive_path,
            SnapshotEntryPath(*snapshot, item_id), item->name, std::nullopt,
            clipboard_path, true, item->modified_time});
      }
    };
    append(append, id, root->name, 0);
    return requests;
  }

  [[nodiscard]] std::optional<std::vector<FileOpenRequest>>
  folder_contents_requests(const std::uint64_t id) const {
    if (!activation_.has_value()) return std::nullopt;
    const auto snapshot = current();
    std::vector<FileOpenRequest> requests;
    for (const std::uint64_t child_id : snapshot->children(
             id, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS)) {
      const auto* child = snapshot->find(child_id);
      if (child == nullptr || child->is_status) continue;
      if (child->is_directory) {
        auto folder = folder_copy_requests(child_id);
        if (!folder.has_value()) return std::nullopt;
        requests.insert(requests.end(),
                        std::make_move_iterator(folder->begin()),
                        std::make_move_iterator(folder->end()));
      } else {
        auto file = file_open_request(child_id);
        if (!file.has_value()) return std::nullopt;
        requests.push_back(std::move(*file));
      }
    }
    return requests.empty() ? std::nullopt
                            : std::optional<std::vector<FileOpenRequest>>(
                                  std::move(requests));
  }

  HRESULT activate(const std::filesystem::path& archive_path,
                   PIDLIST_ABSOLUTE notification_pidl) {
    if (!activation_.has_value()) {
      if (notification_pidl != nullptr) ::CoTaskMemFree(notification_pidl);
      return S_OK;
    }
    std::shared_ptr<SnapshotState> state;
    bool cache_hit = false;
    try {
      auto acquired = AcquireArchiveState(archive_path, *activation_);
      state = std::move(acquired.first);
      cache_hit = acquired.second;
      state_.store(state, std::memory_order_release);
      archive_path_.store(
          std::make_shared<const std::filesystem::path>(archive_path),
          std::memory_order_release);
    } catch (...) {
      if (notification_pidl != nullptr) ::CoTaskMemFree(notification_pidl);
      return E_FAIL;
    }
    {
      std::lock_guard lock(state->activation_lock);
      if (state->activation_started) {
        if (notification_pidl != nullptr) ::CoTaskMemFree(notification_pidl);
        Trace(L"activation reused cached archive snapshot");
        return S_FALSE;
      }
      state->activation_started = true;
    }
    Trace(cache_hit ? L"activation claimed existing archive cache entry"
                    : L"activation created archive cache entry");
    ++g_object_count;
    try {
      const ActivationConfig config = *activation_;
      std::thread([state = std::move(state), config, archive_path,
                   notification_pidl]() noexcept {
        try {
          auto snapshot = archivefolder::shell::LaunchHostAndLoadSnapshot(
              config.host_path, config.library_path, archive_path,
              config.timeout_milliseconds);
          state->snapshot.store(std::move(snapshot), std::memory_order_release);
          Trace(L"activation worker published archive snapshot");
          if (notification_pidl != nullptr) {
            ::SHChangeNotify(SHCNE_UPDATEDIR,
                             SHCNF_IDLIST | SHCNF_FLUSHNOWAIT,
                             notification_pidl, nullptr);
          }
        } catch (const std::exception& error) {
          const std::string_view message(error.what());
          state->snapshot.store(
              message.find("password required") != std::string_view::npos
                  ? archivefolder::shell::PasswordRequiredSnapshot()
                  : archivefolder::shell::FailureSnapshot(),
              std::memory_order_release);
          Trace(message.find("password required") != std::string_view::npos
                    ? L"activation worker published password-required snapshot"
                    : L"activation worker failed; status snapshot published");
          if (notification_pidl != nullptr) {
            ::SHChangeNotify(SHCNE_UPDATEDIR,
                             SHCNF_IDLIST | SHCNF_FLUSHNOWAIT,
                             notification_pidl, nullptr);
          }
        }
        if (notification_pidl != nullptr) ::CoTaskMemFree(notification_pidl);
        --g_object_count;
      }).detach();
      return S_OK;
    } catch (...) {
      if (notification_pidl != nullptr) ::CoTaskMemFree(notification_pidl);
      --g_object_count;
      return E_FAIL;
    }
  }

  HRESULT unlock(PIDLIST_ABSOLUTE notification_pidl) {
    const auto archive_path = archive_path_.load(std::memory_order_acquire);
    if (!activation_.has_value() || archive_path == nullptr) {
      if (notification_pidl != nullptr) ::CoTaskMemFree(notification_pidl);
      return E_UNEXPECTED;
    }
    ++g_object_count;
    try {
      const ActivationConfig config = *activation_;
      const auto state = state_.load(std::memory_order_acquire);
      std::thread([state, config, archive_path,
                   notification_pidl]() noexcept {
        try {
          auto unlocked = archivefolder::shell::LaunchInteractiveHostSession(
              config.host_path, config.library_path, *archive_path,
              (std::max)(config.timeout_milliseconds, DWORD{300000}));
          state->session.store(std::move(unlocked.session), std::memory_order_release);
          state->snapshot.store(std::move(unlocked.snapshot), std::memory_order_release);
          Trace(L"interactive unlock published archive snapshot");
          if (notification_pidl != nullptr) {
            ::SHChangeNotify(SHCNE_UPDATEDIR,
                             SHCNF_IDLIST | SHCNF_FLUSHNOWAIT,
                             notification_pidl, nullptr);
          }
        } catch (const std::exception&) {
          Trace(L"interactive unlock cancelled or failed");
        }
        if (notification_pidl != nullptr) ::CoTaskMemFree(notification_pidl);
        --g_object_count;
      }).detach();
      return S_OK;
    } catch (...) {
      if (notification_pidl != nullptr) ::CoTaskMemFree(notification_pidl);
      --g_object_count;
      return E_FAIL;
    }
  }

 private:
  std::atomic<std::shared_ptr<SnapshotState>> state_;
  std::atomic<std::shared_ptr<const std::filesystem::path>> archive_path_;
  std::optional<ActivationConfig> activation_;
};

bool RequestStateInvalidated(const FileOpenRequest& request) {
  const auto state = request.snapshot_state.lock();
  return state != nullptr &&
         state->invalidated.load(std::memory_order_acquire);
}

void InvalidateRequestSession(const FileOpenRequest& request) {
  const auto state = request.snapshot_state.lock();
  if (state == nullptr) return;
  const auto current = state->session.load(std::memory_order_acquire);
  if (request.session != nullptr && current == request.session) {
    state->session.store(nullptr, std::memory_order_release);
  }
  state->invalidated.store(true, std::memory_order_release);
  Trace(L"archive session invalidated after extraction failure");
}

class SnapshotEnum final : public IEnumIDList {
 public:
  SnapshotEnum(std::shared_ptr<const archivefolder::shell::ShellSnapshot> snapshot,
               std::vector<std::uint64_t> ids)
      : snapshot_(std::move(snapshot)), ids_(std::move(ids)) {
    ++g_object_count;
  }

  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == IID_IEnumIDList) {
      *object = static_cast<IEnumIDList*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  STDMETHODIMP Next(const ULONG count, PITEMID_CHILD* items,
                    ULONG* fetched) override {
    if (items == nullptr || (count != 1 && fetched == nullptr)) return E_POINTER;
    ULONG produced = 0;
    while (produced < count && position_ < ids_.size()) {
      const auto* item = snapshot_->find(ids_[position_++]);
      items[produced] = item == nullptr
                            ? nullptr
                            : archivefolder::shell::CreateItemPidl(*item,
                                                                   *snapshot_);
      if (items[produced] == nullptr) {
        while (produced != 0) ::CoTaskMemFree(items[--produced]);
        if (fetched != nullptr) *fetched = 0;
        return E_OUTOFMEMORY;
      }
      ++produced;
    }
    if (fetched != nullptr) *fetched = produced;
    return produced == count ? S_OK : S_FALSE;
  }
  STDMETHODIMP Skip(const ULONG count) override {
    const std::size_t available = ids_.size() - position_;
    const std::size_t skipped = (std::min)(available, static_cast<std::size_t>(count));
    position_ += skipped;
    return skipped == count ? S_OK : S_FALSE;
  }
  STDMETHODIMP Reset() override { position_ = 0; return S_OK; }
  STDMETHODIMP Clone(IEnumIDList** output) override {
    if (output == nullptr) return E_POINTER;
    auto* clone = new (std::nothrow) SnapshotEnum(snapshot_, ids_);
    if (clone != nullptr) clone->position_ = position_;
    *output = clone;
    return *output == nullptr ? E_OUTOFMEMORY : S_OK;
  }

 private:
  ~SnapshotEnum() { --g_object_count; }
  std::atomic<ULONG> references_{1};
  std::shared_ptr<const archivefolder::shell::ShellSnapshot> snapshot_;
  std::vector<std::uint64_t> ids_;
  std::size_t position_ = 0;
};

std::wstring SafeTemporaryName(std::wstring name) {
  for (wchar_t& character : name) {
    if (character < 32 || std::wstring_view(L"<>:\"/\\|?*").find(character) !=
                              std::wstring_view::npos) {
      character = L'_';
    }
  }
  while (!name.empty() && (name.back() == L' ' || name.back() == L'.')) {
    name.back() = L'_';
  }
  if (name.empty()) name = L"archive-item";
  return name;
}

std::filesystem::path CreateOpenDestination(const std::wstring_view file_name) {
  const DWORD required = ::GetEnvironmentVariableW(L"LOCALAPPDATA", nullptr, 0);
  if (required == 0 || required > 32768) {
    throw std::runtime_error("LOCALAPPDATA is unavailable");
  }
  std::vector<wchar_t> local_app_data(required);
  const DWORD copied = ::GetEnvironmentVariableW(
      L"LOCALAPPDATA", local_app_data.data(), required);
  if (copied == 0 || copied >= required) {
    throw std::runtime_error("LOCALAPPDATA could not be read");
  }
  const std::filesystem::path root =
      std::filesystem::path(local_app_data.data()) / L"ArchiveFolder" / L"Open";
  std::filesystem::create_directories(root);
  GUID guid{};
  if (FAILED(::CoCreateGuid(&guid))) {
    throw std::runtime_error("temporary directory ID could not be created");
  }
  wchar_t text[40]{};
  if (::StringFromGUID2(guid, text, static_cast<int>(std::size(text))) == 0) {
    throw std::runtime_error("temporary directory ID could not be formatted");
  }
  const std::filesystem::path directory = root / text;
  if (!std::filesystem::create_directory(directory)) {
    throw std::runtime_error("temporary directory could not be created");
  }
  return directory / SafeTemporaryName(std::wstring(file_name));
}

HRESULT BeginFileOpen(FileOpenRequest request) {
  ++g_object_count;
  try {
    std::thread([request = std::move(request)]() noexcept {
      const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
      try {
        const bool test_activation =
            request.activation.open_test_destination.has_value();
        const std::filesystem::path destination = test_activation
            ? *request.activation.open_test_destination
            : CreateOpenDestination(request.file_name);
        Trace(L"file activation extracting entry: " + request.entry_path);
        if (request.session) {
          try {
            request.session->extract(request.entry_path, destination);
          } catch (...) {
            InvalidateRequestSession(request);
            throw;
          }
        } else {
          if (RequestStateInvalidated(request)) {
            throw std::runtime_error("archive session is invalidated");
          }
          archivefolder::shell::LaunchHostAndExtractEntry(
              request.activation.host_path, request.activation.library_path,
              request.archive_path, request.entry_path, destination, 300000);
        }
        if (test_activation) {
          Trace(L"file activation test extracted entry without opening it");
          if (SUCCEEDED(com)) ::CoUninitialize();
          --g_object_count;
          return;
        }
        SHELLEXECUTEINFOW execute{};
        execute.cbSize = sizeof(execute);
        execute.fMask = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        execute.lpFile = destination.c_str();
        execute.nShow = SW_SHOWNORMAL;
        if (!::ShellExecuteExW(&execute)) {
          Trace(L"file activation ShellExecuteExW failed error=" +
                std::to_wstring(::GetLastError()));
        } else {
          Trace(L"file activation opened extracted entry");
        }
      } catch (...) {
        Trace(L"file activation failed");
      }
      if (SUCCEEDED(com)) ::CoUninitialize();
      --g_object_count;
    }).detach();
    return S_OK;
  } catch (...) {
    --g_object_count;
    return E_FAIL;
  }
}

std::optional<std::filesystem::path> SelectExtractionFolder(HWND owner) {
  IFileOpenDialog* dialog = nullptr;
  if (FAILED(::CoCreateInstance(CLSID_FileOpenDialog, nullptr,
                                CLSCTX_INPROC_SERVER, IID_IFileOpenDialog,
                                reinterpret_cast<void**>(&dialog))) ||
      dialog == nullptr) {
    return std::nullopt;
  }
  DWORD options = 0;
  HRESULT result = dialog->GetOptions(&options);
  if (SUCCEEDED(result)) {
    result = dialog->SetOptions(options | FOS_PICKFOLDERS |
                                FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
  }
  if (SUCCEEDED(result)) {
    result = dialog->SetTitle(GermanUiLanguage()
                                  ? L"Zielordner zum Extrahieren ausw\u00e4hlen"
                                  : L"Select extraction destination");
  }
  if (SUCCEEDED(result)) result = dialog->Show(owner);
  IShellItem* selected = nullptr;
  if (SUCCEEDED(result)) result = dialog->GetResult(&selected);
  wchar_t* path = nullptr;
  if (SUCCEEDED(result) && selected != nullptr) {
    result = selected->GetDisplayName(SIGDN_FILESYSPATH, &path);
  }
  std::optional<std::filesystem::path> destination;
  if (SUCCEEDED(result) && path != nullptr && path[0] != L'\0') {
    destination = std::filesystem::path(path);
  }
  if (path != nullptr) ::CoTaskMemFree(path);
  if (selected != nullptr) selected->Release();
  dialog->Release();
  return destination;
}

HRESULT BeginSelectionExtraction(std::vector<FileOpenRequest> requests,
                                 std::filesystem::path destination) {
  if (requests.empty() || destination.empty()) return E_INVALIDARG;
  ++g_object_count;
  try {
    std::thread([requests = std::move(requests),
                 destination = std::move(destination)]() noexcept {
      const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
      try {
        GUID guid{};
        if (FAILED(::CoCreateGuid(&guid))) throw std::runtime_error("GUID");
        wchar_t guid_text[40]{};
        if (::StringFromGUID2(guid, guid_text,
                              static_cast<int>(std::size(guid_text))) == 0) {
          throw std::runtime_error("GUID text");
        }
        const std::filesystem::path staging =
            std::filesystem::temp_directory_path() / L"ArchiveFolder" /
            L"Extract" / guid_text;
        std::filesystem::create_directories(staging);
        std::vector<archivefolder::shell::EntryExtraction> batch;
        for (const auto& request : requests) {
          const std::filesystem::path relative(request.clipboard_path);
          if (relative.empty() || relative.is_absolute() ||
              relative.lexically_normal().wstring().starts_with(L"..")) {
            throw std::runtime_error("unsafe extraction path");
          }
          const std::filesystem::path output = staging / relative;
          if (request.is_directory) {
            std::filesystem::create_directories(output);
          } else {
            std::filesystem::create_directories(output.parent_path());
            batch.push_back({request.entry_path, output});
          }
        }
        if (!batch.empty()) {
          const auto& request = requests.front();
          if (request.session != nullptr) {
            try {
              request.session->extract(batch);
            } catch (...) {
              InvalidateRequestSession(request);
              throw;
            }
          } else if (batch.size() == 1) {
            archivefolder::shell::LaunchHostAndExtractEntry(
                request.activation.host_path, request.activation.library_path,
                request.archive_path, batch.front().entry_path,
                batch.front().destination_path, 300000);
          } else {
            archivefolder::shell::LaunchHostAndExtractEntries(
                request.activation.host_path, request.activation.library_path,
                request.archive_path, batch, 300000);
          }
        }
        IFileOperation* operation = nullptr;
        if (FAILED(::CoCreateInstance(CLSID_FileOperation, nullptr,
                                      CLSCTX_INPROC_SERVER,
                                      IID_IFileOperation,
                                      reinterpret_cast<void**>(&operation))) ||
            operation == nullptr) {
          throw std::runtime_error("IFileOperation");
        }
        IShellItem* target = nullptr;
        HRESULT result = ::SHCreateItemFromParsingName(
            destination.c_str(), nullptr, IID_IShellItem,
            reinterpret_cast<void**>(&target));
        std::unordered_set<std::wstring> roots;
        for (const auto& request : requests) {
          const std::filesystem::path relative(request.clipboard_path);
          const auto root = *relative.begin();
          if (!roots.insert(root.wstring()).second) continue;
          IShellItem* source = nullptr;
          if (SUCCEEDED(result)) {
            result = ::SHCreateItemFromParsingName(
                (staging / root).c_str(), nullptr, IID_IShellItem,
                reinterpret_cast<void**>(&source));
          }
          if (SUCCEEDED(result)) result = operation->CopyItem(
              source, target, nullptr, nullptr);
          if (source != nullptr) source->Release();
          if (FAILED(result)) break;
        }
        if (SUCCEEDED(result)) result = operation->PerformOperations();
        BOOL aborted = FALSE;
        if (SUCCEEDED(result)) operation->GetAnyOperationsAborted(&aborted);
        if (target != nullptr) target->Release();
        operation->Release();
        std::error_code cleanup_error;
        std::filesystem::remove_all(staging, cleanup_error);
        Trace(SUCCEEDED(result) && !aborted
                  ? L"selection extraction completed"
                  : L"selection extraction cancelled or failed");
      } catch (const std::exception& error) {
        std::wstring reason;
        const int required = ::MultiByteToWideChar(
            CP_UTF8, 0, error.what(), -1, nullptr, 0);
        if (required > 1) {
          std::vector<wchar_t> converted(static_cast<std::size_t>(required));
          if (::MultiByteToWideChar(CP_UTF8, 0, error.what(), -1,
                                    converted.data(), required) != 0) {
            reason.assign(converted.data());
          }
        }
        Trace(L"selection extraction failed: " + reason);
      } catch (...) {
        Trace(L"selection extraction failed: unknown exception");
      }
      if (SUCCEEDED(com)) ::CoUninitialize();
      --g_object_count;
    }).detach();
    return S_OK;
  } catch (...) {
    --g_object_count;
    return E_FAIL;
  }
}

HRESULT BeginArchiveTest(std::vector<FileOpenRequest> requests) {
  if (requests.empty()) return E_INVALIDARG;
  ++g_object_count;
  try {
    std::thread([requests = std::move(requests)]() noexcept {
      const HRESULT com = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
      std::filesystem::path staging;
      std::wstring failure;
      try {
        GUID guid{};
        if (FAILED(::CoCreateGuid(&guid))) throw std::runtime_error("GUID");
        wchar_t guid_text[40]{};
        if (::StringFromGUID2(guid, guid_text,
                              static_cast<int>(std::size(guid_text))) == 0) {
          throw std::runtime_error("GUID text");
        }
        staging = std::filesystem::temp_directory_path() /
                  L"ArchiveFolder" / L"Test" / guid_text;
        std::filesystem::create_directories(staging);
        std::vector<archivefolder::shell::EntryExtraction> files;
        for (const auto& request : requests) {
          const std::filesystem::path relative(request.clipboard_path);
          if (relative.empty() || relative.is_absolute() ||
              relative.lexically_normal().wstring().starts_with(L"..")) {
            throw std::runtime_error("unsafe archive entry path");
          }
          const auto output = staging / relative;
          if (request.is_directory) {
            std::filesystem::create_directories(output);
          } else {
            std::filesystem::create_directories(output.parent_path());
            files.push_back({request.entry_path, output});
          }
        }
        if (!files.empty()) {
          const auto& request = requests.front();
          if (request.session != nullptr) {
            try {
              request.session->extract(files);
            } catch (...) {
              InvalidateRequestSession(request);
              throw;
            }
          } else {
            for (std::size_t offset = 0; offset < files.size();) {
              const std::size_t count =
                  (std::min)(std::size_t{256}, files.size() - offset);
              if (count == 1) {
                const auto& file = files[offset];
                archivefolder::shell::LaunchHostAndExtractEntry(
                    request.activation.host_path,
                    request.activation.library_path, request.archive_path,
                    file.entry_path, file.destination_path, 300000);
              } else {
                std::vector<archivefolder::shell::EntryExtraction> chunk(
                    files.begin() + static_cast<std::ptrdiff_t>(offset),
                    files.begin() + static_cast<std::ptrdiff_t>(offset + count));
                archivefolder::shell::LaunchHostAndExtractEntries(
                    request.activation.host_path,
                    request.activation.library_path, request.archive_path,
                    chunk, 300000);
              }
              offset += count;
            }
          }
        }
        Trace(L"archive integrity test completed entries=" +
              std::to_wstring(files.size()));
      } catch (const std::exception& error) {
        const int required = ::MultiByteToWideChar(
            CP_UTF8, 0, error.what(), -1, nullptr, 0);
        if (required > 1) {
          std::vector<wchar_t> converted(static_cast<std::size_t>(required));
          if (::MultiByteToWideChar(CP_UTF8, 0, error.what(), -1,
                                    converted.data(), required) != 0) {
            failure.assign(converted.data());
          }
        }
        Trace(L"archive integrity test failed: " + failure);
      } catch (...) {
        failure = GermanUiLanguage() ? L"Unbekannter Fehler"
                                     : L"Unknown error";
        Trace(L"archive integrity test failed: unknown exception");
      }
      if (!staging.empty()) {
        std::error_code ignored;
        std::filesystem::remove_all(staging, ignored);
      }
      const bool success = failure.empty();
      const std::wstring message = success
          ? (GermanUiLanguage()
                 ? L"Das Archiv wurde erfolgreich getestet. Es wurden keine Fehler gefunden."
                 : L"The archive was tested successfully. No errors were found.")
          : ((GermanUiLanguage() ? L"Das Archiv konnte nicht fehlerfrei getestet werden.\n\n"
                                 : L"The archive integrity test failed.\n\n") +
             failure);
      ::MessageBoxW(nullptr, message.c_str(), L"ArchiveFolder",
                    MB_OK | (success ? MB_ICONINFORMATION : MB_ICONERROR) |
                        MB_TASKMODAL);
      if (SUCCEEDED(com)) ::CoUninitialize();
      --g_object_count;
    }).detach();
    return S_OK;
  } catch (...) {
    --g_object_count;
    return E_FAIL;
  }
}

class ArchiveDataObject final : public IDataObject {
 public:
  explicit ArchiveDataObject(std::vector<FileOpenRequest> requests)
      : requests_(std::move(requests)),
        file_descriptor_(static_cast<CLIPFORMAT>(
            ::RegisterClipboardFormatW(CFSTR_FILEDESCRIPTORW))),
        file_contents_(static_cast<CLIPFORMAT>(
            ::RegisterClipboardFormatW(CFSTR_FILECONTENTS))),
        preferred_effect_(static_cast<CLIPFORMAT>(
            ::RegisterClipboardFormatW(CFSTR_PREFERREDDROPEFFECT))),
        performed_effect_(static_cast<CLIPFORMAT>(
            ::RegisterClipboardFormatW(CFSTR_PERFORMEDDROPEFFECT))),
        logical_effect_(static_cast<CLIPFORMAT>(
            ::RegisterClipboardFormatW(CFSTR_LOGICALPERFORMEDDROPEFFECT))),
        paste_succeeded_(static_cast<CLIPFORMAT>(
            ::RegisterClipboardFormatW(CFSTR_PASTESUCCEEDED))) {
    ++g_object_count;
  }

  bool valid() const noexcept {
    if (requests_.empty() || requests_.size() > UINT_MAX ||
        file_descriptor_ == 0 || file_contents_ == 0 ||
        preferred_effect_ == 0 || performed_effect_ == 0 ||
        logical_effect_ == 0 || paste_succeeded_ == 0) {
      return false;
    }
    std::unordered_set<std::wstring> paths;
    for (const auto& request : requests_) {
      if (request.clipboard_path.empty() ||
          request.clipboard_path.size() >= MAX_PATH) {
        return false;
      }
      std::wstring key = request.clipboard_path;
      ::CharLowerBuffW(key.data(), static_cast<DWORD>(key.size()));
      if (!paths.insert(std::move(key)).second) return false;
    }
    return true;
  }

  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == IID_IDataObject) {
      *object = static_cast<IDataObject*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  STDMETHODIMP GetData(FORMATETC* format, STGMEDIUM* medium) override {
    if (format == nullptr || medium == nullptr) return E_POINTER;
    Trace(L"ArchiveDataObject::GetData format=" +
          std::to_wstring(format->cfFormat) + L" lindex=" +
          std::to_wstring(format->lindex) + L" tymed=" +
          std::to_wstring(format->tymed));
    std::memset(medium, 0, sizeof(*medium));
    const HRESULT supported = QueryGetData(format);
    if (FAILED(supported)) return supported;
    if (format->cfFormat == file_descriptor_) {
      if (std::any_of(requests_.begin(), requests_.end(),
                      [](const FileOpenRequest& request) {
                        return request.requires_preflight &&
                               !request.is_directory;
                      })) {
        try {
          EnsureAllFilesExtracted();
        } catch (...) {
          Trace(L"ArchiveDataObject encrypted preflight failed before descriptors");
          return E_FAIL;
        }
      }
      const std::size_t bytes = offsetof(FILEGROUPDESCRIPTORW, fgd) +
          requests_.size() * sizeof(FILEDESCRIPTORW);
      HGLOBAL memory = ::GlobalAlloc(GHND, bytes);
      if (memory == nullptr) return E_OUTOFMEMORY;
      auto* group = static_cast<FILEGROUPDESCRIPTORW*>(::GlobalLock(memory));
      if (group == nullptr) {
        ::GlobalFree(memory);
        return E_OUTOFMEMORY;
      }
      group->cItems = static_cast<UINT>(requests_.size());
      for (std::size_t index = 0; index < requests_.size(); ++index) {
        FILEDESCRIPTORW& descriptor = group->fgd[index];
        const FileOpenRequest& request = requests_[index];
        descriptor.dwFlags = FD_ATTRIBUTES | FD_PROGRESSUI |
                             static_cast<DWORD>(FD_UNICODE);
        descriptor.dwFileAttributes = request.is_directory
                                          ? FILE_ATTRIBUTE_DIRECTORY
                                          : FILE_ATTRIBUTE_NORMAL;
        if (!request.is_directory && request.size.has_value()) {
          descriptor.dwFlags |= FD_FILESIZE;
          ULARGE_INTEGER size{};
          size.QuadPart = *request.size;
          descriptor.nFileSizeHigh = size.HighPart;
          descriptor.nFileSizeLow = size.LowPart;
        }
        if (request.modified_time.has_value()) {
          descriptor.dwFlags |= FD_WRITESTIME;
          descriptor.ftLastWriteTime = *request.modified_time;
        }
        if (wcsncpy_s(descriptor.cFileName, request.clipboard_path.c_str(),
                      _TRUNCATE) != 0) {
          ::GlobalUnlock(memory);
          ::GlobalFree(memory);
          return E_INVALIDARG;
        }
      }
      ::GlobalUnlock(memory);
      medium->tymed = TYMED_HGLOBAL;
      medium->hGlobal = memory;
      return S_OK;
    }
    if (format->cfFormat == preferred_effect_) {
      HGLOBAL memory = ::GlobalAlloc(GHND, sizeof(DWORD));
      if (memory == nullptr) return E_OUTOFMEMORY;
      auto* effect = static_cast<DWORD*>(::GlobalLock(memory));
      if (effect == nullptr) {
        ::GlobalFree(memory);
        return E_OUTOFMEMORY;
      }
      *effect = DROPEFFECT_COPY;
      ::GlobalUnlock(memory);
      medium->tymed = TYMED_HGLOBAL;
      medium->hGlobal = memory;
      return S_OK;
    }
    try {
      const std::filesystem::path extracted =
          EnsureExtracted(static_cast<std::size_t>(format->lindex));
      IStream* stream = nullptr;
      const HRESULT result = ::SHCreateStreamOnFileEx(
          extracted.c_str(), STGM_READ | STGM_SHARE_DENY_NONE,
          FILE_ATTRIBUTE_NORMAL, FALSE, nullptr, &stream);
      if (FAILED(result)) return result;
      medium->tymed = TYMED_ISTREAM;
      medium->pstm = stream;
      Trace(L"ArchiveDataObject supplied delayed FILECONTENTS stream");
      return S_OK;
    } catch (...) {
      Trace(L"ArchiveDataObject delayed extraction failed");
      return E_FAIL;
    }
  }
  STDMETHODIMP GetDataHere(FORMATETC*, STGMEDIUM*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP QueryGetData(FORMATETC* format) override {
    if (format == nullptr) return E_POINTER;
    Trace(L"ArchiveDataObject::QueryGetData format=" +
          std::to_wstring(format->cfFormat) + L" lindex=" +
          std::to_wstring(format->lindex) + L" tymed=" +
          std::to_wstring(format->tymed));
    if (format->dwAspect != DVASPECT_CONTENT) return DV_E_DVASPECT;
    if (format->cfFormat == file_descriptor_ ||
        format->cfFormat == preferred_effect_) {
      if (format->lindex != -1) return DV_E_LINDEX;
      return (format->tymed & TYMED_HGLOBAL) != 0 ? S_OK : DV_E_TYMED;
    }
    if (format->cfFormat == file_contents_) {
      if (format->lindex < 0 ||
          static_cast<std::size_t>(format->lindex) >= requests_.size() ||
          requests_[static_cast<std::size_t>(format->lindex)].is_directory) {
        return DV_E_LINDEX;
      }
      return (format->tymed & TYMED_ISTREAM) != 0 ? S_OK : DV_E_TYMED;
    }
    return DV_E_FORMATETC;
  }
  STDMETHODIMP GetCanonicalFormatEtc(FORMATETC*, FORMATETC* output) override {
    if (output == nullptr) return E_POINTER;
    output->ptd = nullptr;
    return DATA_S_SAMEFORMATETC;
  }
  STDMETHODIMP SetData(FORMATETC* format, STGMEDIUM* medium,
                       BOOL release) override {
    if (format == nullptr || medium == nullptr) return E_POINTER;
    if (format->dwAspect != DVASPECT_CONTENT || format->lindex != -1 ||
        (format->cfFormat != performed_effect_ &&
         format->cfFormat != logical_effect_ &&
         format->cfFormat != paste_succeeded_)) {
      return DV_E_FORMATETC;
    }
    if (medium->tymed != TYMED_HGLOBAL || medium->hGlobal == nullptr ||
        ::GlobalSize(medium->hGlobal) < sizeof(DWORD)) {
      return DV_E_TYMED;
    }
    const auto* effect = static_cast<const DWORD*>(
        ::GlobalLock(medium->hGlobal));
    if (effect == nullptr) return E_FAIL;
    const DWORD value = *effect;
    ::GlobalUnlock(medium->hGlobal);
    if (value != DROPEFFECT_NONE && value != DROPEFFECT_COPY) {
      Trace(L"ArchiveDataObject rejected non-copy performed effect=" +
            std::to_wstring(value));
      return E_ACCESSDENIED;
    }
    Trace(L"ArchiveDataObject accepted copy performed effect=" +
          std::to_wstring(value));
    if (release) ::ReleaseStgMedium(medium);
    return S_OK;
  }
  STDMETHODIMP EnumFormatEtc(DWORD direction,
                             IEnumFORMATETC** enumerator) override {
    if (enumerator == nullptr) return E_POINTER;
    *enumerator = nullptr;
    Trace(L"ArchiveDataObject::EnumFormatEtc direction=" +
          std::to_wstring(direction));
    if (direction == DATADIR_SET) {
      FORMATETC formats[]{
          {performed_effect_, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
          {logical_effect_, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
          {paste_succeeded_, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}};
      return ::SHCreateStdEnumFmtEtc(static_cast<UINT>(std::size(formats)),
                                     formats, enumerator);
    }
    if (direction != DATADIR_GET) return E_NOTIMPL;
    FORMATETC formats[]{
        {file_descriptor_, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL},
        {file_contents_, nullptr, DVASPECT_CONTENT, 0, TYMED_ISTREAM},
        {preferred_effect_, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL}};
    return ::SHCreateStdEnumFmtEtc(static_cast<UINT>(std::size(formats)),
                                   formats, enumerator);
  }
  STDMETHODIMP DAdvise(FORMATETC*, DWORD, IAdviseSink*, DWORD*) override {
    return OLE_E_ADVISENOTSUPPORTED;
  }
  STDMETHODIMP DUnadvise(DWORD) override {
    return OLE_E_ADVISENOTSUPPORTED;
  }
  STDMETHODIMP EnumDAdvise(IEnumSTATDATA**) override {
    return OLE_E_ADVISENOTSUPPORTED;
  }

 private:
  void EnsureAllFilesExtracted() {
    for (std::size_t index = 0; index < requests_.size(); ++index) {
      if (!requests_[index].is_directory) {
        static_cast<void>(EnsureExtracted(index));
      }
    }
  }

  std::filesystem::path ExtractionDestination(const std::size_t index) const {
    const FileOpenRequest& request = requests_[index];
    return request.activation.open_test_destination.has_value()
        ? request.activation.open_test_destination->parent_path() /
              (L"clipboard-" + std::to_wstring(index) + L"-" +
               SafeTemporaryName(request.file_name))
        : CreateOpenDestination(request.file_name);
  }

  std::filesystem::path EnsureExtracted(const std::size_t index) {
    std::lock_guard lock(extraction_lock_);
    if (index >= requests_.size() || requests_[index].is_directory) {
      throw std::invalid_argument("directory has no file contents stream");
    }
    if (extracted_.empty()) extracted_.resize(requests_.size());
    if (!extracted_[index].empty()) return extracted_[index];
    const FileOpenRequest& request = requests_[index];
    std::vector<archivefolder::shell::EntryExtraction> batch;
    std::vector<std::size_t> batch_indexes;
    std::uint64_t total_size = 0;
    bool batch_eligible = requests_.size() <= 256;
    for (std::size_t request_index = 0;
         batch_eligible && request_index < requests_.size(); ++request_index) {
      const auto& candidate = requests_[request_index];
      if (candidate.is_directory) continue;
      if (!candidate.size.has_value() ||
          *candidate.size > (1ULL << 30) - total_size ||
          candidate.archive_path != request.archive_path ||
          candidate.activation.host_path != request.activation.host_path ||
          candidate.activation.library_path != request.activation.library_path ||
          candidate.session != request.session) {
        batch_eligible = false;
        break;
      }
      total_size += *candidate.size;
      batch_indexes.push_back(request_index);
    }
    if (batch_eligible && batch_indexes.size() >= 2) {
      batch.reserve(batch_indexes.size());
      for (const std::size_t batch_index : batch_indexes) {
        const std::filesystem::path destination =
            ExtractionDestination(batch_index);
        batch.push_back({requests_[batch_index].entry_path, destination});
      }
      Trace(L"ArchiveDataObject batch rendering entries=" +
            std::to_wstring(batch.size()));
      if (request.session) {
        try {
          request.session->extract(batch);
        } catch (...) {
          InvalidateRequestSession(request);
          throw;
        }
      } else {
        if (RequestStateInvalidated(request)) {
          throw std::runtime_error("archive session is invalidated");
        }
        archivefolder::shell::LaunchHostAndExtractEntries(
            request.activation.host_path, request.activation.library_path,
            request.archive_path, batch, 300000);
      }
      for (std::size_t batch_position = 0;
           batch_position < batch.size(); ++batch_position) {
        extracted_[batch_indexes[batch_position]] =
            batch[batch_position].destination_path;
      }
      return extracted_[index];
    }
    const std::filesystem::path destination = ExtractionDestination(index);
    Trace(L"ArchiveDataObject rendering delayed entry: " +
          request.entry_path);
    if (request.session) {
      try {
        request.session->extract(request.entry_path, destination);
      } catch (...) {
        InvalidateRequestSession(request);
        throw;
      }
    } else {
      if (RequestStateInvalidated(request)) {
        throw std::runtime_error("archive session is invalidated");
      }
      archivefolder::shell::LaunchHostAndExtractEntry(
          request.activation.host_path, request.activation.library_path,
          request.archive_path, request.entry_path, destination, 300000);
    }
    extracted_[index] = destination;
    return extracted_[index];
  }

  ~ArchiveDataObject() { --g_object_count; }
  std::atomic<ULONG> references_{1};
  std::vector<FileOpenRequest> requests_;
  CLIPFORMAT file_descriptor_ = 0;
  CLIPFORMAT file_contents_ = 0;
  CLIPFORMAT preferred_effect_ = 0;
  CLIPFORMAT performed_effect_ = 0;
  CLIPFORMAT logical_effect_ = 0;
  CLIPFORMAT paste_succeeded_ = 0;
  std::mutex extraction_lock_;
  std::vector<std::filesystem::path> extracted_;
};

class ItemContextMenu final : public IContextMenu3, public IObjectWithSite {
 public:
  ItemContextMenu(PCUIDLIST_RELATIVE relative, PCIDLIST_ABSOLUTE target,
                  std::optional<std::vector<FileOpenRequest>> requests =
                      std::nullopt)
      : relative_(::ILClone(relative)), target_(::ILCloneFull(target)),
        file_open_(std::move(requests)) {
    ++g_object_count;
  }

  explicit ItemContextMenu(std::vector<FileOpenRequest> requests)
      : file_open_(std::move(requests)) {
    ++g_object_count;
  }

  ItemContextMenu(std::vector<FileOpenRequest> requests, const bool extract_all)
      : file_open_(std::move(requests)), extract_all_(extract_all) {
    ++g_object_count;
  }

  explicit ItemContextMenu(std::function<HRESULT()> unlock)
      : unlock_(std::move(unlock)) {
    ++g_object_count;
  }

  bool valid() const noexcept {
    return (file_open_.has_value() && !file_open_->empty()) ||
           (relative_ != nullptr && target_ != nullptr) ||
           static_cast<bool>(unlock_);
  }

  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == IID_IContextMenu ||
        iid == IID_IContextMenu2 || iid == IID_IContextMenu3) {
      *object = static_cast<IContextMenu3*>(this);
    } else if (iid == IID_IObjectWithSite) {
      *object = static_cast<IObjectWithSite*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  STDMETHODIMP SetSite(IUnknown* site) override {
    if (site != nullptr) site->AddRef();
    if (site_ != nullptr) site_->Release();
    site_ = site;
    Trace(site_ == nullptr ? L"ItemContextMenu site cleared"
                           : L"ItemContextMenu received Explorer site");
    return S_OK;
  }
  STDMETHODIMP GetSite(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    return site_ == nullptr ? E_FAIL : site_->QueryInterface(iid, object);
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  STDMETHODIMP QueryContextMenu(HMENU menu, UINT index, UINT first,
                                UINT last, UINT flags) override {
    Trace(L"ItemContextMenu::QueryContextMenu flags=" +
          std::to_wstring(flags));
    if (menu == nullptr) return E_INVALIDARG;
    if ((flags & CMF_NOVERBS) != 0) return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 0);
    if (first > last) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    const bool can_open = static_cast<bool>(unlock_) || relative_ != nullptr ||
        (file_open_.has_value() && file_open_->size() == 1 &&
         !file_open_->front().is_directory);
    UINT commands = 0;
    if (extract_all_) {
      if (!::InsertMenuW(menu, index, MF_BYPOSITION | MF_STRING, first,
                         GermanUiLanguage() ? L"Alles extrahieren..."
                                             : L"Extract all...")) {
        return HRESULT_FROM_WIN32(::GetLastError());
      }
      if (first + 1 > last ||
          !::InsertMenuW(menu, index + 1, MF_BYPOSITION | MF_STRING,
                         first + 1,
                         GermanUiLanguage() ? L"Archiv testen"
                                             : L"Test archive")) {
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
      }
      return MAKE_HRESULT(SEVERITY_SUCCESS, 0, 2);
    }
    if (can_open) {
      if (!::InsertMenuW(menu, index, MF_BYPOSITION | MF_STRING, first,
                         GermanUiLanguage() ? L"\u00d6ffnen" : L"Open")) {
        return HRESULT_FROM_WIN32(::GetLastError());
      }
      ::SetMenuDefaultItem(menu, first, FALSE);
      ++commands;
    }
    if (file_open_.has_value()) {
      if (first + commands > last ||
          !::InsertMenuW(menu, index + commands, MF_BYPOSITION | MF_STRING,
                         first + commands,
                         GermanUiLanguage() ? L"Kopieren" : L"Copy")) {
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
      }
      ++commands;
      if (first + commands > last ||
          !::InsertMenuW(menu, index + commands,
                         MF_BYPOSITION | MF_STRING, first + commands,
                         GermanUiLanguage() ? L"Extrahieren..."
                                             : L"Extract...")) {
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
      }
      ++commands;
    }
    return MAKE_HRESULT(SEVERITY_SUCCESS, 0, commands);
  }
  STDMETHODIMP InvokeCommand(CMINVOKECOMMANDINFO* command) override {
    if (command == nullptr || command->cbSize < sizeof(CMINVOKECOMMANDINFO)) {
      return E_INVALIDARG;
    }
    enum class Command { kInvalid, kOpen, kCopy, kExtract, kTest } selected = Command::kInvalid;
    const bool can_open = static_cast<bool>(unlock_) || relative_ != nullptr ||
        (file_open_.has_value() && file_open_->size() == 1 &&
         !file_open_->front().is_directory);
    if (extract_all_) {
      if ((HIWORD(command->lpVerb) == 0 && LOWORD(command->lpVerb) == 0) ||
          (HIWORD(command->lpVerb) != 0 && command->lpVerb != nullptr &&
           _stricmp(command->lpVerb, "extractall") == 0)) {
        selected = Command::kExtract;
      } else if ((HIWORD(command->lpVerb) == 0 &&
                  LOWORD(command->lpVerb) == 1) ||
                 (HIWORD(command->lpVerb) != 0 &&
                  command->lpVerb != nullptr &&
                  _stricmp(command->lpVerb, "testarchive") == 0)) {
        selected = Command::kTest;
      } else if ((command->fMask & CMIC_MASK_UNICODE) != 0 &&
                 command->cbSize >= sizeof(CMINVOKECOMMANDINFOEX)) {
        const auto* extended =
            reinterpret_cast<const CMINVOKECOMMANDINFOEX*>(command);
        if (extended->lpVerbW != nullptr &&
            _wcsicmp(extended->lpVerbW, L"extractall") == 0) {
          selected = Command::kExtract;
        } else if (extended->lpVerbW != nullptr &&
                   _wcsicmp(extended->lpVerbW, L"testarchive") == 0) {
          selected = Command::kTest;
        }
      }
    } else if (HIWORD(command->lpVerb) == 0) {
      const UINT verb = LOWORD(command->lpVerb);
      const UINT copy_command = can_open ? 1U : 0U;
      const UINT extract_command = copy_command + 1U;
      if (verb == 0 && can_open) {
        selected = Command::kOpen;
      } else if (file_open_.has_value() && verb == copy_command) {
        selected = Command::kCopy;
      } else if (file_open_.has_value() && verb == extract_command) {
        selected = Command::kExtract;
      }
    } else if ((command->fMask & CMIC_MASK_UNICODE) != 0 &&
               command->cbSize >= sizeof(CMINVOKECOMMANDINFOEX)) {
      const auto* extended =
          reinterpret_cast<const CMINVOKECOMMANDINFOEX*>(command);
      if (extended->lpVerbW != nullptr &&
          (_wcsicmp(extended->lpVerbW, L"open") == 0 ||
           _wcsicmp(extended->lpVerbW, L"explore") == 0) &&
          can_open) {
        selected = Command::kOpen;
      } else if (extended->lpVerbW != nullptr && file_open_.has_value() &&
                 _wcsicmp(extended->lpVerbW, L"copy") == 0) {
        selected = Command::kCopy;
      } else if (extended->lpVerbW != nullptr && file_open_.has_value() &&
                 _wcsicmp(extended->lpVerbW, L"extract") == 0) {
        selected = Command::kExtract;
      }
    } else {
      if (command->lpVerb != nullptr &&
          (_stricmp(command->lpVerb, "open") == 0 ||
           _stricmp(command->lpVerb, "explore") == 0) &&
          can_open) {
        selected = Command::kOpen;
      } else if (command->lpVerb != nullptr && file_open_.has_value() &&
                 _stricmp(command->lpVerb, "copy") == 0) {
        selected = Command::kCopy;
      } else if (command->lpVerb != nullptr && file_open_.has_value() &&
                 _stricmp(command->lpVerb, "extract") == 0) {
        selected = Command::kExtract;
      }
    }
    if (selected == Command::kInvalid) return E_INVALIDARG;
    if (selected == Command::kTest) {
      Trace(L"starting asynchronous archive integrity test");
      return BeginArchiveTest(*file_open_);
    }
    if (selected == Command::kCopy) {
      auto* data = new (std::nothrow) ArchiveDataObject(*file_open_);
      if (data == nullptr) return E_OUTOFMEMORY;
      HRESULT result = data->valid() ? ::OleSetClipboard(data) : E_FAIL;
      data->Release();
      Trace(L"ItemContextMenu copy OleSetClipboard result=" +
            std::to_wstring(static_cast<long>(result)));
      return result;
    }
    if (selected == Command::kExtract) {
      const auto destination = SelectExtractionFolder(command->hwnd);
      if (!destination.has_value()) {
        Trace(L"selection extraction destination cancelled");
        return HRESULT_FROM_WIN32(ERROR_CANCELLED);
      }
      Trace(L"starting asynchronous selection extraction");
      return BeginSelectionExtraction(*file_open_, *destination);
    }
    if (unlock_) {
      Trace(L"ItemContextMenu starting explicit archive unlock");
      return unlock_();
    }
    if (relative_ == nullptr && file_open_.has_value() &&
        file_open_->size() == 1 && !file_open_->front().is_directory) {
      Trace(L"ItemContextMenu starting asynchronous file activation");
      return BeginFileOpen(file_open_->front());
    }
    HRESULT result = E_NOINTERFACE;
    IServiceProvider* provider = nullptr;
    if (site_ != nullptr &&
        SUCCEEDED(site_->QueryInterface(IID_IServiceProvider,
                                        reinterpret_cast<void**>(&provider)))) {
      IShellBrowser* browser = nullptr;
      result = provider->QueryService(SID_STopLevelBrowser, IID_IShellBrowser,
                                      reinterpret_cast<void**>(&browser));
      if (FAILED(result)) {
        result = provider->QueryService(SID_SShellBrowser, IID_IShellBrowser,
                                        reinterpret_cast<void**>(&browser));
      }
      provider->Release();
      if (SUCCEEDED(result) && browser != nullptr) {
        Trace(L"ItemContextMenu navigating absolute child through IShellBrowser");
        result = browser->BrowseObject(
            target_, static_cast<UINT>(SBSP_ABSOLUTE | SBSP_SAMEBROWSER));
        browser->Release();
        Trace(L"IShellBrowser::BrowseObject result=" +
              std::to_wstring(static_cast<long>(result)));
        if (SUCCEEDED(result)) return result;
      }
    }
    Trace(L"ItemContextMenu falling back to absolute child PIDL");
    result = ::SHOpenFolderAndSelectItems(target_, 0, nullptr, 0);
    Trace(L"SHOpenFolderAndSelectItems result=" +
          std::to_wstring(static_cast<long>(result)));
    return result;
  }
  STDMETHODIMP GetCommandString(UINT_PTR command, UINT type, UINT*,
                                LPSTR text, UINT capacity) override {
    const bool can_open = static_cast<bool>(unlock_) || relative_ != nullptr ||
        (file_open_.has_value() && file_open_->size() == 1 &&
         !file_open_->front().is_directory);
    const UINT_PTR copy_command = can_open ? 1 : 0;
    const UINT_PTR extract_command = copy_command + 1;
    if (extract_all_) {
      if (command > 1) return E_INVALIDARG;
      if (type == GCS_VALIDATEA || type == GCS_VALIDATEW) return S_OK;
      if (text == nullptr || capacity == 0) return E_POINTER;
      const bool test = command == 1;
      if (type == GCS_VERBW || type == GCS_HELPTEXTW) {
        const wchar_t* value = type == GCS_VERBW
            ? (test ? L"testarchive" : L"extractall")
            : (GermanUiLanguage()
                   ? (test ? L"Integrit\u00e4t des Archivs pr\u00fcfen"
                           : L"Gesamten Archivinhalt extrahieren")
                   : (test ? L"Test archive integrity"
                           : L"Extract the complete archive"));
        return wcsncpy_s(reinterpret_cast<wchar_t*>(text), capacity, value,
                         _TRUNCATE) == 0 ? S_OK : E_FAIL;
      }
      if (type == GCS_VERBA) {
        return strncpy_s(text, capacity,
                         test ? "testarchive" : "extractall", _TRUNCATE) == 0
                   ? S_OK : E_FAIL;
      }
      return E_NOTIMPL;
    }
    if ((!file_open_.has_value() && command != 0) ||
        (file_open_.has_value() && command > extract_command)) {
      return E_INVALIDARG;
    }
    if (type == GCS_VALIDATEA || type == GCS_VALIDATEW) return S_OK;
    if (text == nullptr || capacity == 0) return E_POINTER;
    if (type == GCS_VERBW || type == GCS_HELPTEXTW) {
      const bool copy = command == copy_command && file_open_.has_value();
      const bool extract = command == extract_command && file_open_.has_value();
      const wchar_t* value = type == GCS_VERBW
          ? (extract ? L"extract" : (copy ? L"copy" : L"open"))
          : (GermanUiLanguage()
                 ? (extract ? L"Ausgew\u00e4hlte Archiveintr\u00e4ge extrahieren"
                            : (copy ? L"Ausgew\u00e4hlte Archivdateien kopieren"
                                    : L"Diesen Archiveintrag \u00f6ffnen"))
                 : (extract ? L"Extract selected archive items"
                            : (copy ? L"Copy selected archive files"
                                    : L"Open this archive item")));
      return wcsncpy_s(reinterpret_cast<wchar_t*>(text), capacity, value,
                       _TRUNCATE) == 0
                 ? S_OK
                 : E_FAIL;
    }
    if (type == GCS_VERBA || type == GCS_HELPTEXTA) {
      const bool copy = command == copy_command && file_open_.has_value();
      const bool extract = command == extract_command && file_open_.has_value();
      if (type == GCS_VERBA) {
        return strncpy_s(text, capacity,
                         extract ? "extract" : (copy ? "copy" : "open"),
                         _TRUNCATE) == 0
                   ? S_OK : E_FAIL;
      }
      const wchar_t* wide = GermanUiLanguage()
          ? (extract ? L"Ausgew\u00e4hlte Archiveintr\u00e4ge extrahieren"
                     : (copy ? L"Ausgew\u00e4hlte Archivdateien kopieren"
                             : L"Diesen Archiveintrag \u00f6ffnen"))
          : (extract ? L"Extract selected archive items"
                     : (copy ? L"Copy selected archive files"
                             : L"Open this archive item"));
      return ::WideCharToMultiByte(CP_ACP, 0, wide, -1, text,
                                   static_cast<int>(capacity), nullptr,
                                   nullptr) != 0 ? S_OK : E_FAIL;
    }
    return E_NOTIMPL;
  }
  STDMETHODIMP HandleMenuMsg(UINT, WPARAM, LPARAM) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP HandleMenuMsg2(UINT, WPARAM, LPARAM, LRESULT*) override {
    return E_NOTIMPL;
  }

 private:
  ~ItemContextMenu() {
    if (site_ != nullptr) site_->Release();
    if (relative_ != nullptr) ::CoTaskMemFree(relative_);
    if (target_ != nullptr) ::CoTaskMemFree(target_);
    --g_object_count;
  }

  std::atomic<ULONG> references_{1};
  IUnknown* site_ = nullptr;
  PIDLIST_RELATIVE relative_ = nullptr;
  PIDLIST_ABSOLUTE target_ = nullptr;
  std::optional<std::vector<FileOpenRequest>> file_open_;
  std::function<HRESULT()> unlock_;
  bool extract_all_ = false;
};

class VirtualItemIcon final : public IExtractIconW {
 public:
  VirtualItemIcon(std::wstring name, const bool directory)
      : name_(std::move(name)), directory_(directory) {
    ++g_object_count;
  }
  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid != IID_IUnknown && iid != IID_IExtractIconW) return E_NOINTERFACE;
    *object = static_cast<IExtractIconW*>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  STDMETHODIMP GetIconLocation(UINT, LPWSTR icon_file, UINT capacity,
                               int* index, UINT* flags) override {
    if (icon_file == nullptr || capacity == 0 || index == nullptr ||
        flags == nullptr) {
      return E_POINTER;
    }
    std::wstring location;
    int resource_index = 0;
    const auto stock_location = [&](const SHSTOCKICONID stock) -> HRESULT {
      SHSTOCKICONINFO info{sizeof(info)};
      const HRESULT result =
          ::SHGetStockIconInfo(stock, SHGSI_ICONLOCATION, &info);
      if (FAILED(result)) return result;
      location = info.szPath;
      resource_index = info.iIcon;
      return S_OK;
    };
    HRESULT result = E_FAIL;
    if (directory_) {
      result = stock_location(SIID_FOLDER);
    } else {
      const std::filesystem::path path(name_);
      const std::wstring extension = path.extension().wstring();
      if (!extension.empty()) {
        DWORD characters = 0;
        const ASSOCF association_flags = static_cast<ASSOCF>(
            ASSOCF_INIT_DEFAULTTOSTAR | ASSOCF_NOTRUNCATE);
        const HRESULT size_result = ::AssocQueryStringW(
            association_flags, ASSOCSTR_DEFAULTICON, extension.c_str(),
            nullptr, nullptr, &characters);
        if ((size_result == S_FALSE || size_result ==
                 HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER)) &&
            characters > 1) {
          std::vector<wchar_t> association(characters);
          result = ::AssocQueryStringW(
              association_flags, ASSOCSTR_DEFAULTICON, extension.c_str(),
              nullptr, association.data(), &characters);
          if (SUCCEEDED(result)) {
            resource_index = ::PathParseIconLocationW(association.data());
            wchar_t expanded[32768]{};
            const DWORD expanded_size = ::ExpandEnvironmentStringsW(
                association.data(), expanded,
                static_cast<DWORD>(std::size(expanded)));
            if (expanded_size != 0 && expanded_size <= std::size(expanded)) {
              location = expanded;
            } else {
              location = association.data();
            }
          }
        }
      }
      if (FAILED(result) || location.empty()) {
        result = stock_location(SIID_DOCNOASSOC);
      }
    }
    if (FAILED(result) || location.empty()) return FAILED(result) ? result : E_FAIL;
    if (location.size() + 1 > capacity) {
      return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    std::wmemcpy(icon_file, location.c_str(), location.size() + 1);
    *index = resource_index;
    *flags = GIL_PERCLASS;
    Trace(L"VirtualItemIcon location name=" + name_ + L" path=" + location +
          L" index=" + std::to_wstring(resource_index));
    return S_OK;
  }
  STDMETHODIMP Extract(LPCWSTR, UINT, HICON*, HICON*, UINT) override {
    return S_FALSE;
  }

 private:
  ~VirtualItemIcon() { --g_object_count; }
  std::atomic<ULONG> references_{1};
  std::wstring name_;
  bool directory_ = false;
};

class ReadOnlyPropertyStore final : public IPropertyStoreCache,
                                    public IPropertyStoreFactory {
 public:
  struct Property final {
    PROPERTYKEY key{};
    PROPVARIANT value{};
    Property() { ::PropVariantInit(&value); }
    Property(const Property&) = delete;
    Property& operator=(const Property&) = delete;
    Property(Property&& other) noexcept : key(other.key), value(other.value) {
      ::PropVariantInit(&other.value);
    }
    Property& operator=(Property&& other) noexcept {
      if (this != &other) {
        ::PropVariantClear(&value);
        key = other.key;
        value = other.value;
        ::PropVariantInit(&other.value);
      }
      return *this;
    }
    ~Property() { ::PropVariantClear(&value); }
  };

  ReadOnlyPropertyStore() { ++g_object_count; }
  HRESULT AddText(const PROPERTYKEY& key, const std::wstring_view text) {
    Property property;
    property.key = key;
    const std::wstring copy(text);
    const HRESULT result =
        ::InitPropVariantFromString(copy.c_str(), &property.value);
    if (FAILED(result)) return result;
    properties_.push_back(std::move(property));
    return S_OK;
  }
  void AddUInt64(const PROPERTYKEY& key, const std::uint64_t value) {
    Property property;
    property.key = key;
    property.value.vt = VT_UI8;
    property.value.uhVal.QuadPart = value;
    properties_.push_back(std::move(property));
  }
  void AddBoolean(const PROPERTYKEY& key, const bool value) {
    Property property;
    property.key = key;
    property.value.vt = VT_BOOL;
    property.value.boolVal = value ? VARIANT_TRUE : VARIANT_FALSE;
    properties_.push_back(std::move(property));
  }
  void AddFileTime(const PROPERTYKEY& key, const FILETIME value) {
    Property property;
    property.key = key;
    property.value.vt = VT_FILETIME;
    property.value.filetime = value;
    properties_.push_back(std::move(property));
  }
  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == IID_IPropertyStore) {
      *object = static_cast<IPropertyStore*>(
          static_cast<IPropertyStoreCache*>(this));
    } else if (iid == IID_IPropertyStoreCache) {
      *object = static_cast<IPropertyStoreCache*>(this);
    } else if (iid == IID_IPropertyStoreFactory) {
      *object = static_cast<IPropertyStoreFactory*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  STDMETHODIMP GetCount(DWORD* count) override {
    if (count == nullptr) return E_POINTER;
    *count = static_cast<DWORD>(properties_.size());
    return S_OK;
  }
  STDMETHODIMP GetAt(DWORD index, PROPERTYKEY* key) override {
    if (key == nullptr) return E_POINTER;
    if (index >= properties_.size()) return E_INVALIDARG;
    *key = properties_[index].key;
    return S_OK;
  }
  STDMETHODIMP GetValue(REFPROPERTYKEY key, PROPVARIANT* value) override {
    if (value == nullptr) return E_POINTER;
    ::PropVariantInit(value);
    for (const auto& property : properties_) {
      if (IsEqualPropertyKey(key, property.key)) {
        return ::PropVariantCopy(value, &property.value);
      }
    }
    return S_FALSE;
  }
  STDMETHODIMP SetValue(REFPROPERTYKEY, REFPROPVARIANT) override {
    return STG_E_ACCESSDENIED;
  }
  STDMETHODIMP Commit() override { return STG_E_ACCESSDENIED; }
  STDMETHODIMP GetState(REFPROPERTYKEY key, PSC_STATE* state) override {
    if (state == nullptr) return E_POINTER;
    PROPVARIANT value{};
    const HRESULT result = GetValue(key, &value);
    ::PropVariantClear(&value);
    if (result != S_OK) return result;
    *state = PSC_NORMAL;
    return S_OK;
  }
  STDMETHODIMP GetValueAndState(REFPROPERTYKEY key, PROPVARIANT* value,
                                PSC_STATE* state) override {
    if (state == nullptr) return E_POINTER;
    const HRESULT result = GetValue(key, value);
    if (result == S_OK) *state = PSC_NORMAL;
    return result;
  }
  STDMETHODIMP SetState(REFPROPERTYKEY, PSC_STATE) override {
    return STG_E_ACCESSDENIED;
  }
  STDMETHODIMP SetValueAndState(REFPROPERTYKEY, const PROPVARIANT*,
                                PSC_STATE) override {
    return STG_E_ACCESSDENIED;
  }
  STDMETHODIMP GetPropertyStore(GETPROPERTYSTOREFLAGS, IUnknown*, REFIID iid,
                                void** object) override {
    return QueryInterface(iid, object);
  }
  STDMETHODIMP GetPropertyStoreForKeys(const PROPERTYKEY*, UINT,
                                       GETPROPERTYSTOREFLAGS, REFIID iid,
                                       void** object) override {
    return QueryInterface(iid, object);
  }

 private:
  ~ReadOnlyPropertyStore() { --g_object_count; }
  std::atomic<ULONG> references_{1};
  std::vector<Property> properties_;
};

class ArchiveFolder final : public IShellFolder2,
                            public IPersistFolder3,
                            public IPersistIDList {
 public:
  ArchiveFolder(std::shared_ptr<SnapshotSource> source,
                const CLSID& class_id, const std::uint64_t node_id = 0)
      : source_(std::move(source)), class_id_(class_id), node_id_(node_id) {
    ++g_object_count;
  }

  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    Trace(L"ArchiveFolder::QueryInterface iid=" + GuidText(iid) +
          L" node=" + std::to_wstring(node_id_) + L" identity-bytes=" +
          std::to_wstring(current_folder_ == nullptr
                              ? 0
                              : ::ILGetSize(current_folder_)));
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == IID_IShellFolder ||
        iid == IID_IShellFolder2) {
      *object = static_cast<IShellFolder2*>(this);
    } else if (iid == IID_IPersist || iid == IID_IPersistFolder ||
               iid == IID_IPersistFolder2 || iid == IID_IPersistFolder3) {
      *object = static_cast<IPersistFolder3*>(this);
    } else if (iid == IID_IPersistIDList) {
      *object = static_cast<IPersistIDList*>(this);
    } else {
      Trace(L"ArchiveFolder::QueryInterface returned E_NOINTERFACE");
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }

  STDMETHODIMP GetClassID(CLSID* class_id) override {
    if (class_id == nullptr) return E_POINTER;
    *class_id = class_id_;
    return S_OK;
  }
  STDMETHODIMP Initialize(PCIDLIST_ABSOLUTE folder) override {
    Trace(L"IPersistFolder2::Initialize entered; pidl bytes=" +
          std::to_wstring(folder == nullptr ? 0 : ::ILGetSize(folder)) +
          L" node=" + std::to_wstring(node_id_));
    if (current_folder_ != nullptr) {
      ::CoTaskMemFree(current_folder_);
      current_folder_ = nullptr;
    }
    if (folder != nullptr) {
      current_folder_ = ::ILCloneFull(folder);
      if (current_folder_ == nullptr) return E_OUTOFMEMORY;
      if (node_id_ == 0) {
        wchar_t* file_path = nullptr;
        const HRESULT path_result =
            ::SHGetNameFromIDList(folder, SIGDN_FILESYSPATH, &file_path);
        // Explorer can initialize the virtual ::{CLSID} root before it binds
        // the file supplied as the command-line objectname.  That first PIDL
        // intentionally has no SIGDN_FILESYSPATH.  Keep the empty snapshot and
        // accept the virtual root; a later filesystem initialization starts the
        // archive host.
        if (FAILED(path_result) || file_path == nullptr) {
          if (file_path != nullptr) ::CoTaskMemFree(file_path);
          Trace(L"Initialize accepted virtual root; SIGDN_FILESYSPATH hr=" +
                std::to_wstring(static_cast<long>(path_result)));
          return S_OK;
        }
        const std::filesystem::path archive_path(file_path);
        Trace(L"Initialize received filesystem archive: " +
              archive_path.wstring());
        ::CoTaskMemFree(file_path);
        PIDLIST_ABSOLUTE notification = ::ILCloneFull(folder);
        if (notification == nullptr) return E_OUTOFMEMORY;
        const HRESULT activation = source_->activate(archive_path, notification);
        Trace(L"Initialize activation result=" +
              std::to_wstring(static_cast<long>(activation)));
        if (FAILED(activation)) return activation;
      }
    }
    return S_OK;
  }
  STDMETHODIMP GetCurFolder(PIDLIST_ABSOLUTE* folder) override {
    if (folder == nullptr) return E_POINTER;
    *folder = current_folder_ == nullptr ? nullptr : ::ILCloneFull(current_folder_);
    const HRESULT result =
        current_folder_ != nullptr && *folder == nullptr ? E_OUTOFMEMORY : S_OK;
    Trace(L"IPersistFolder2::GetCurFolder result=" +
          std::to_wstring(static_cast<long>(result)) + L" node=" +
          std::to_wstring(node_id_) + L" identity-bytes=" +
          std::to_wstring(current_folder_ == nullptr
                              ? 0
                              : ::ILGetSize(current_folder_)));
    return result;
  }
  STDMETHODIMP SetIDList(PCIDLIST_ABSOLUTE folder) override {
    Trace(L"IPersistIDList::SetIDList entered");
    return Initialize(folder);
  }
  STDMETHODIMP GetIDList(PIDLIST_ABSOLUTE* folder) override {
    Trace(L"IPersistIDList::GetIDList entered");
    return GetCurFolder(folder);
  }
  STDMETHODIMP InitializeEx(IBindCtx*, PCIDLIST_ABSOLUTE folder,
                            const PERSIST_FOLDER_TARGET_INFO*) override {
    Trace(L"IPersistFolder3::InitializeEx entered");
    return Initialize(folder);
  }
  STDMETHODIMP GetFolderTargetInfo(
      PERSIST_FOLDER_TARGET_INFO* target) override {
    Trace(L"IPersistFolder3::GetFolderTargetInfo entered");
    if (target == nullptr) return E_POINTER;
    std::memset(target, 0, sizeof(*target));
    return E_NOTIMPL;
  }

  STDMETHODIMP ParseDisplayName(HWND, IBindCtx*, LPWSTR name, ULONG* eaten,
                                PIDLIST_RELATIVE* item, ULONG* attributes) override {
    if (item == nullptr || name == nullptr) return E_POINTER;
    Trace(L"IShellFolder2::ParseDisplayName entered: " + std::wstring(name));
    *item = nullptr;
    if (node_id_ == 0) {
      const std::filesystem::path archive_path(name);
      const DWORD file_attributes = ::GetFileAttributesW(archive_path.c_str());
      if (archive_path.is_absolute() && file_attributes != INVALID_FILE_ATTRIBUTES &&
          (file_attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        *item = archivefolder::shell::CreateArchiveRootPidl(
            archive_path.wstring());
        if (*item == nullptr) return E_OUTOFMEMORY;
        if (eaten != nullptr) *eaten = static_cast<ULONG>(std::wcslen(name));
        if (attributes != nullptr) {
          *attributes &= SFGAO_READONLY | SFGAO_FOLDER | SFGAO_BROWSABLE |
                         SFGAO_HASSUBFOLDER;
        }
        Trace(L"ParseDisplayName created archive-root PIDL: " +
              archive_path.wstring());
        return S_OK;
      }
    }
    const auto snapshot = source_->current();
    const auto* match = snapshot->find_child(node_id_, name);
    if (match == nullptr) {
      Trace(L"ParseDisplayName returned ERROR_FILE_NOT_FOUND");
      return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }
    *item = archivefolder::shell::CreateItemPidl(*match, *snapshot);
    if (*item == nullptr) return E_OUTOFMEMORY;
    if (eaten != nullptr) *eaten = static_cast<ULONG>(std::wcslen(name));
    if (attributes != nullptr) {
      SFGAOF requested = *attributes;
      PCUITEMID_CHILD child = *item;
      GetAttributesOf(1, &child, &requested);
      *attributes = requested;
    }
    return S_OK;
  }
  STDMETHODIMP EnumObjects(HWND, const SHCONTF flags,
                           IEnumIDList** enumerator) override {
    Trace(L"IShellFolder2::EnumObjects flags=" +
          std::to_wstring(static_cast<unsigned long>(flags)));
    if (enumerator == nullptr) return E_POINTER;
    const auto snapshot = source_->current();
    *enumerator = new (std::nothrow)
        SnapshotEnum(snapshot, snapshot->children(node_id_, flags));
    return *enumerator == nullptr ? E_OUTOFMEMORY : S_OK;
  }
  STDMETHODIMP BindToObject(PCUIDLIST_RELATIVE pidl, IBindCtx* bind_context, REFIID iid,
                            void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    Trace(L"IShellFolder2::BindToObject entered iid=" + GuidText(iid) +
          L" node=" + std::to_wstring(node_id_) + L" pidl-bytes=" +
          std::to_wstring(pidl == nullptr ? 0 : ::ILGetSize(pidl)));
    try {
      if (node_id_ == 0) {
        const auto archive_path =
            archivefolder::shell::TryGetArchiveRootSegmentPath(pidl);
        if (archive_path.has_value()) {
          const PCUIDLIST_RELATIVE archive_remainder = ILNext(pidl);
          const bool has_archive_remainder =
              archive_remainder != nullptr && !ILIsEmpty(archive_remainder);
          // Explorer probes child objects for several optional/private
          // interfaces.  Binding is allowed to fail these quickly.  Starting
          // archive activation before discovering an unsupported IID creates
          // a SHChangeNotify -> rebind -> activation feedback loop.
          if (!has_archive_remainder && iid != IID_IShellFolder &&
              iid != IID_IShellFolder2) {
            Trace(L"BindToObject rejected unsupported archive-root iid=" +
                  GuidText(iid));
            return E_NOINTERFACE;
          }
          const std::filesystem::path path(*archive_path);
          const DWORD file_attributes = ::GetFileAttributesW(path.c_str());
          if (!path.is_absolute() || file_attributes == INVALID_FILE_ATTRIBUTES ||
              (file_attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            Trace(L"BindToObject rejected invalid archive-root path");
            return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
          }
          if (current_folder_ == nullptr) return E_UNEXPECTED;
          // The relative PIDL may contain archive-root + one or more inner
          // directories.  This object represents the archive root only; each
          // remainder segment is appended by the recursive child bind below.
          // Combining the complete PIDL here duplicated every descendant in
          // the persisted identity (archive/subdir/subdir).
          PITEMID_CHILD archive_segment = ::ILCloneFirst(pidl);
          if (archive_segment == nullptr) return E_OUTOFMEMORY;
          PIDLIST_ABSOLUTE identity =
              ::ILCombine(current_folder_, archive_segment);
          ::CoTaskMemFree(archive_segment);
          if (identity == nullptr) return E_OUTOFMEMORY;
          auto child_source = source_->fork_empty();
          auto* folder = new (std::nothrow)
              ArchiveFolder(std::move(child_source), class_id_, 0);
          if (folder == nullptr) {
            ::CoTaskMemFree(identity);
            return E_OUTOFMEMORY;
          }
          const HRESULT initialization =
              folder->InitializeArchivePath(path, identity);
          ::CoTaskMemFree(identity);
          if (FAILED(initialization)) {
            folder->Release();
            return initialization;
          }
          Trace(L"BindToObject activated archive-root path: " + path.wstring());
          const HRESULT result = has_archive_remainder
              ? folder->BindToObject(archive_remainder, bind_context, iid, object)
              : folder->QueryInterface(iid, object);
          folder->Release();
          return result;
        }
      }
      const auto snapshot = source_->current();
      PITEMID_CHILD first = ::ILCloneFirst(pidl);
      if (first == nullptr) return E_OUTOFMEMORY;
      std::uint64_t id = 0;
      try {
        id = archivefolder::shell::ValidateItemPidl(first, *snapshot);
      } catch (...) {
        ::CoTaskMemFree(first);
        throw;
      }
      const auto* item = snapshot->find(id);
      if (item == nullptr || item->parent_id != node_id_) {
        ::CoTaskMemFree(first);
        return E_INVALIDARG;
      }
      const PCUIDLIST_RELATIVE remainder = ILNext(pidl);
      const bool has_remainder =
          remainder != nullptr && !ILIsEmpty(remainder);
      if (!has_remainder &&
          (iid == IID_IPropertyStore || iid == IID_IPropertyStoreCache ||
           iid == IID_IPropertyStoreFactory)) {
        PCUITEMID_CHILD property_item = first;
        Trace(L"BindToObject forwarding selected-item property interface iid=" +
              GuidText(iid) + L" item=" + item->name);
        const HRESULT result = GetUIObjectOf(
            nullptr, 1, &property_item, iid, nullptr, object);
        ::CoTaskMemFree(first);
        return result;
      }
      if (!item->is_directory) {
        ::CoTaskMemFree(first);
        return E_INVALIDARG;
      }
      Trace(L"BindToObject resolved directory id=" + std::to_wstring(id) +
            L" name=" + item->name + L" remainder=" +
            std::to_wstring(has_remainder ? 1 : 0));
      if (!has_remainder && iid != IID_IShellFolder && iid != IID_IShellFolder2) {
        ::CoTaskMemFree(first);
        return E_NOINTERFACE;
      }
      auto* folder = new (std::nothrow) ArchiveFolder(source_, class_id_, id);
      if (folder == nullptr) {
        ::CoTaskMemFree(first);
        return E_OUTOFMEMORY;
      }
      const HRESULT identity = folder->InitializeChildIdentity(
          current_folder_, first);
      ::CoTaskMemFree(first);
      if (FAILED(identity)) {
        folder->Release();
        return identity;
      }
      const HRESULT result = has_remainder
          ? folder->BindToObject(remainder, bind_context, iid, object)
          : folder->QueryInterface(iid, object);
      folder->Release();
      return result;
    } catch (const std::invalid_argument&) {
      Trace(L"BindToObject rejected invalid PIDL node=" +
            std::to_wstring(node_id_));
      return E_INVALIDARG;
    }
  }
  STDMETHODIMP BindToStorage(PCUIDLIST_RELATIVE pidl, IBindCtx*, REFIID iid,
                             void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (pidl == nullptr || ILNext(pidl) == nullptr || !ILIsEmpty(ILNext(pidl))) {
      return E_INVALIDARG;
    }
    if (iid != IID_IPropertyStore && iid != IID_IPropertyStoreCache &&
        iid != IID_IPropertyStoreFactory) return E_NOINTERFACE;
    PCUITEMID_CHILD item = pidl;
    Trace(L"BindToStorage forwarding child property store");
    return GetUIObjectOf(nullptr, 1, &item, iid, nullptr, object);
  }
  STDMETHODIMP CompareIDs(LPARAM parameters, PCUIDLIST_RELATIVE left,
                           PCUIDLIST_RELATIVE right) override {
    try {
      const auto left_archive =
          archivefolder::shell::TryGetArchiveRootPath(left);
      const auto right_archive =
          archivefolder::shell::TryGetArchiveRootPath(right);
      if (left_archive.has_value() || right_archive.has_value()) {
        if (!left_archive.has_value() || !right_archive.has_value()) {
          return E_INVALIDARG;
        }
        const int comparison = ::CompareStringOrdinal(
            left_archive->c_str(), static_cast<int>(left_archive->size()),
            right_archive->c_str(), static_cast<int>(right_archive->size()), TRUE);
        const int order = comparison == CSTR_LESS_THAN
                              ? -1
                              : (comparison == CSTR_GREATER_THAN ? 1 : 0);
        return MAKE_HRESULT(SEVERITY_SUCCESS, 0,
                            static_cast<USHORT>(static_cast<SHORT>(order)));
      }
      const auto snapshot = source_->current();
      const auto left_id =
          archivefolder::shell::ValidateItemPidl(left, *snapshot);
      const auto right_id =
          archivefolder::shell::ValidateItemPidl(right, *snapshot);
      const auto* left_item = snapshot->find(left_id);
      const auto* right_item = snapshot->find(right_id);
      if (left_item == nullptr || right_item == nullptr ||
          left_item->parent_id != node_id_ ||
          right_item->parent_id != node_id_) return E_INVALIDARG;
      const auto compare_text = [](const std::wstring_view first,
                                   const std::wstring_view second) {
        const int result = ::CompareStringEx(
            LOCALE_NAME_USER_DEFAULT, NORM_IGNORECASE | SORT_DIGITSASNUMBERS,
            first.data(), static_cast<int>(first.size()), second.data(),
            static_cast<int>(second.size()), nullptr, nullptr, 0);
        return result == CSTR_LESS_THAN
                   ? -1 : (result == CSTR_GREATER_THAN ? 1 : 0);
      };
      const auto compare_optional = [](const auto& first, const auto& second) {
        if (first.has_value() != second.has_value()) {
          return first.has_value() ? -1 : 1;
        }
        if (!first.has_value()) return 0;
        return *first < *second ? -1 : (*first > *second ? 1 : 0);
      };
      int order = 0;
      // Explorer convention keeps containers together for every visible sort
      // column. Explorer itself reverses CompareIDs for descending order.
      if (left_item->is_directory != right_item->is_directory) {
        order = left_item->is_directory ? -1 : 1;
      } else if ((static_cast<unsigned long>(parameters) &
                  SHCIDS_CANONICALONLY) != 0) {
        order = snapshot->compare(left_id, right_id);
      } else {
        const UINT column = static_cast<UINT>(parameters & SHCIDS_COLUMNMASK);
        switch (column) {
          case 0:
            order = compare_text(left_item->name, right_item->name);
            break;
          case 1:
            order = compare_text(NativeItemType(left_item->name,
                                                left_item->is_directory),
                                 NativeItemType(right_item->name,
                                                right_item->is_directory));
            break;
          case 2:
            order = compare_optional(left_item->packed_size,
                                     right_item->packed_size);
            break;
          case 3:
            order = left_item->encrypted == right_item->encrypted
                        ? 0 : (left_item->encrypted ? 1 : -1);
            break;
          case 4:
            order = compare_optional(left_item->size, right_item->size);
            break;
          case 5: {
            const auto ratio = [](const archivefolder::shell::ShellItem& item)
                -> std::optional<long double> {
              if (!item.size.has_value() || !item.packed_size.has_value() ||
                  *item.size == 0) return std::nullopt;
              return 1.0L - static_cast<long double>(*item.packed_size) /
                                static_cast<long double>(*item.size);
            };
            order = compare_optional(ratio(*left_item), ratio(*right_item));
            break;
          }
          case 6:
            if (left_item->modified_time.has_value() !=
                right_item->modified_time.has_value()) {
              order = left_item->modified_time.has_value() ? -1 : 1;
            } else if (left_item->modified_time.has_value()) {
              const LONG result = ::CompareFileTime(
                  &*left_item->modified_time, &*right_item->modified_time);
              order = result < 0 ? -1 : (result > 0 ? 1 : 0);
            }
            break;
          case 7:
            order = compare_text(ArchiveMethodText(*left_item),
                                 ArchiveMethodText(*right_item));
            break;
          default:
            return E_INVALIDARG;
        }
        if (order == 0) order = compare_text(left_item->name, right_item->name);
      }
      Trace(L"CompareIDs node=" + std::to_wstring(node_id_) + L" column=" +
            std::to_wstring(parameters & SHCIDS_COLUMNMASK) + L" left=" +
            left_item->name + L" right=" + right_item->name + L" order=" +
            std::to_wstring(order));
      return MAKE_HRESULT(SEVERITY_SUCCESS, 0,
                          static_cast<USHORT>(static_cast<SHORT>(order)));
    } catch (const std::invalid_argument&) {
      return E_INVALIDARG;
    }
  }
  STDMETHODIMP CreateViewObject(HWND owner, REFIID iid, void** object) override {
    Trace(L"IShellFolder2::CreateViewObject iid=" + GuidText(iid));
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IContextMenu || iid == IID_IContextMenu2 ||
        iid == IID_IContextMenu3) {
      auto requests = source_->folder_contents_requests(node_id_);
      if (!requests.has_value()) return E_NOINTERFACE;
      auto* menu = new (std::nothrow)
          ItemContextMenu(std::move(*requests), true);
      if (menu == nullptr) return E_OUTOFMEMORY;
      const HRESULT result = menu->QueryInterface(iid, object);
      menu->Release();
      Trace(L"CreateViewObject supplied archive background context menu");
      return result;
    }
    if (iid != IID_IShellView) return E_NOINTERFACE;
    SFV_CREATE create{};
    create.cbSize = sizeof(create);
    create.pshf = static_cast<IShellFolder2*>(this);
    static_cast<void>(owner);
    const HRESULT result = ::SHCreateShellFolderView(
        &create, reinterpret_cast<IShellView**>(object));
    Trace(L"SHCreateShellFolderView result=" +
          std::to_wstring(static_cast<long>(result)));
    return result;
  }
  STDMETHODIMP GetAttributesOf(const UINT count, PCUITEMID_CHILD_ARRAY items,
                               SFGAOF* attributes) override {
    if (attributes == nullptr) return E_POINTER;
    try {
      const SFGAOF requested = *attributes;
      const auto snapshot = source_->current();
      SFGAOF supported = SFGAO_CANCOPY | SFGAO_CANLINK | SFGAO_READONLY |
                          SFGAO_FOLDER | SFGAO_BROWSABLE |
                          SFGAO_HASSUBFOLDER | SFGAO_FILESYSANCESTOR |
                          SFGAO_STORAGEANCESTOR;
      std::wstring first_item = L"<none>";
      for (UINT index = 0; index < count; ++index) {
        if (node_id_ == 0 &&
            archivefolder::shell::TryGetArchiveRootPath(items[index])
                .has_value()) {
          if (index == 0) first_item = L"<archive-root>";
          supported &= SFGAO_READONLY | SFGAO_FOLDER | SFGAO_BROWSABLE |
                       SFGAO_HASSUBFOLDER | SFGAO_FILESYSANCESTOR |
                       SFGAO_STORAGEANCESTOR;
          continue;
        }
        const auto id = archivefolder::shell::ValidateItemPidl(items[index], *snapshot);
        const auto* item = snapshot->find(id);
        if (item == nullptr || item->parent_id != node_id_) return E_INVALIDARG;
        if (index == 0) first_item = item->name;
        if (item->is_status) {
          supported &= SFGAO_READONLY;
          continue;
        }
        SFGAOF item_supported = SFGAO_CANLINK | SFGAO_READONLY;
        if (item->is_directory) {
          item_supported |= SFGAO_FOLDER | SFGAO_BROWSABLE |
                            SFGAO_HASSUBFOLDER | SFGAO_FILESYSANCESTOR |
                            SFGAO_STORAGEANCESTOR;
          if (source_->folder_copy_requests(id).has_value()) {
            item_supported |= SFGAO_CANCOPY;
          }
        } else {
          item_supported |= SFGAO_CANCOPY;
        }
        supported &= item_supported;
      }
      // The Shell explicitly permits a zero input mask to request every
      // supported attribute.  Intersecting zero with the result made folders
      // lose SFGAO_FOLDER/SFGAO_BROWSABLE, so Explorer displayed them but did
      // not dispatch a navigation or context-menu activation.
      *attributes = requested == 0 ? supported : requested & supported;
      Trace(L"IShellFolder2::GetAttributesOf count=" +
            std::to_wstring(count) + L" requested=" +
            std::to_wstring(static_cast<unsigned long>(requested)) +
            L" returned=" +
            std::to_wstring(static_cast<unsigned long>(*attributes)) +
            L" node=" + std::to_wstring(node_id_) +
            L" item=" + first_item);
      return S_OK;
    } catch (const std::invalid_argument&) {
      return E_INVALIDARG;
    }
  }
  STDMETHODIMP GetUIObjectOf(HWND, UINT count,
                             PCUITEMID_CHILD_ARRAY items, REFIID iid,
                             UINT*, void** object) override {
    Trace(L"IShellFolder2::GetUIObjectOf iid=" + GuidText(iid) +
          L" count=" + std::to_wstring(count));
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (count == 0 || items == nullptr) return E_INVALIDARG;
    bool all_directories = true;
    bool password_status = false;
    std::vector<std::uint64_t> selected_ids;
    selected_ids.reserve(count);
    std::unordered_set<std::uint64_t> unique_ids;
    try {
      const auto snapshot = source_->current();
      for (UINT index = 0; index < count; ++index) {
        const auto id =
            archivefolder::shell::ValidateItemPidl(items[index], *snapshot);
        const auto* item = snapshot->find(id);
        if (item == nullptr || item->parent_id != node_id_) return E_INVALIDARG;
        if (item->is_status &&
            id != archivefolder::shell::kPasswordStatusItemId) {
          return E_NOINTERFACE;
        }
        if (!unique_ids.insert(id).second) return E_INVALIDARG;
        selected_ids.push_back(id);
        password_status = id == archivefolder::shell::kPasswordStatusItemId;
        all_directories = all_directories && item->is_directory;
      }
    } catch (const std::invalid_argument&) {
      return E_INVALIDARG;
    }
    if (password_status) {
      if (count != 1 || (iid != IID_IContextMenu && iid != IID_IContextMenu2 &&
                         iid != IID_IContextMenu3)) {
        return E_NOINTERFACE;
      }
      if (current_folder_ == nullptr) return E_UNEXPECTED;
      auto* notification = ::ILCloneFull(current_folder_);
      if (notification == nullptr) return E_OUTOFMEMORY;
      const auto notification_owner =
          std::shared_ptr<void>(notification, [](void* value) {
            ::CoTaskMemFree(value);
          });
      auto* menu = new (std::nothrow) ItemContextMenu(
          [source = source_, notification_owner]() -> HRESULT {
            auto* clone = ::ILCloneFull(
                static_cast<PCIDLIST_ABSOLUTE>(notification_owner.get()));
            if (clone == nullptr) return E_OUTOFMEMORY;
            return source->unlock(clone);
          });
      if (menu == nullptr) return E_OUTOFMEMORY;
      const HRESULT result = menu->QueryInterface(iid, object);
      menu->Release();
      return result;
    }
    if (iid == IID_IPropertyStore || iid == IID_IPropertyStoreCache ||
        iid == IID_IPropertyStoreFactory) {
      const auto snapshot = source_->current();
      auto* store = new (std::nothrow) ReadOnlyPropertyStore();
      if (store == nullptr) return E_OUTOFMEMORY;
      constexpr std::wstring_view preview_properties =
          L"prop:System.ItemTypeText;System.Size;System.FileAllocationSize;"
          L"System.IsEncrypted;System.DateModified";
      HRESULT result = store->AddText(PKEY_PropList_PreviewDetails,
                                      preview_properties);
      if (SUCCEEDED(result)) result = store->AddText(
          PKEY_PropList_FullDetails, preview_properties);
      if (SUCCEEDED(result)) result = store->AddText(
          PKEY_PropList_InfoTip, preview_properties);
      if (SUCCEEDED(result)) result = store->AddText(
          PKEY_PropList_XPDetailsPanel, preview_properties);
      if (FAILED(result)) {
        store->Release();
        return result;
      }
      std::uint64_t total_size = 0;
      std::uint64_t total_packed = 0;
      bool all_sizes = true;
      bool all_packed = true;
      bool any_encrypted = false;
      std::wstring common_method;
      bool common_method_set = false;
      bool mixed_methods = false;
      const archivefolder::shell::ShellItem* single = nullptr;
      for (const auto id : selected_ids) {
        const auto* entry = snapshot->find(id);
        if (entry == nullptr || entry->is_status) {
          store->Release();
          return E_NOINTERFACE;
        }
        if (selected_ids.size() == 1) single = entry;
        any_encrypted = any_encrypted || entry->encrypted;
        if (entry->size.has_value() &&
            *entry->size <= std::numeric_limits<std::uint64_t>::max() - total_size) {
          total_size += *entry->size;
        } else {
          all_sizes = false;
        }
        if (entry->packed_size.has_value() &&
            *entry->packed_size <=
                std::numeric_limits<std::uint64_t>::max() - total_packed) {
          total_packed += *entry->packed_size;
        } else {
          all_packed = false;
        }
        const std::wstring method = ArchiveMethodText(*entry);
        if (!method.empty()) {
          if (!common_method_set) {
            common_method = method;
            common_method_set = true;
          } else if (common_method != method) {
            mixed_methods = true;
          }
        }
      }
      result = S_OK;
      if (single != nullptr) {
        result = store->AddText(PKEY_ItemNameDisplay, single->name);
        if (SUCCEEDED(result)) result = store->AddText(
            PKEY_ItemTypeText, NativeItemType(single->name, single->is_directory));
        if (single->modified_time.has_value()) {
          store->AddFileTime(PKEY_DateModified, *single->modified_time);
        }
      } else {
        const std::wstring selection =
            std::to_wstring(selected_ids.size()) +
            (GermanUiLanguage() ? L" Elemente ausgew\u00e4hlt"
                                : L" items selected");
        result = store->AddText(PKEY_ItemNameDisplay, selection);
        if (SUCCEEDED(result)) result = store->AddText(
            PKEY_ItemTypeText,
            GermanUiLanguage() ? L"Mehrere Typen" : L"Multiple types");
      }
      if (FAILED(result)) {
        store->Release();
        return result;
      }
      if (all_sizes) store->AddUInt64(PKEY_Size, total_size);
      if (all_packed) {
        store->AddUInt64(kPackedSizeKey, total_packed);
        // Native alias used by Windows' preview-details layout. The custom
        // archive caption remains available in the Details view.
        store->AddUInt64(PKEY_FileAllocationSize, total_packed);
      }
      store->AddBoolean(PKEY_IsEncrypted, any_encrypted);
      if (all_sizes && all_packed && total_size != 0) {
        const auto packed_percent = static_cast<std::uint64_t>(
            std::min<long double>(
                100.0L, static_cast<long double>(total_packed) * 100.0L /
                            static_cast<long double>(total_size)));
        result = store->AddText(kCompressionRatioKey,
                                std::to_wstring(100 - packed_percent) + L"%");
      }
      if (SUCCEEDED(result) && common_method_set) {
        result = store->AddText(
            kCompressionMethodKey,
            mixed_methods
                ? (GermanUiLanguage() ? L"Mehrere" : L"Multiple")
                : common_method);
      }
      if (FAILED(result)) {
        store->Release();
        return result;
      }
      Trace(L"GetUIObjectOf property store count=" +
            std::to_wstring(selected_ids.size()) + L" size=" +
            std::to_wstring(total_size) + L" packed=" +
            std::to_wstring(total_packed));
      const HRESULT interface_result = store->QueryInterface(iid, object);
      store->Release();
      return interface_result;
    }
    if (iid == IID_IExtractIconW) {
      if (count != 1) return E_INVALIDARG;
      const auto snapshot = source_->current();
      const auto* selected = snapshot->find(selected_ids.front());
      if (selected == nullptr || selected->is_status) return E_NOINTERFACE;
      auto* icon = new (std::nothrow)
          VirtualItemIcon(selected->name, selected->is_directory);
      if (icon == nullptr) return E_OUTOFMEMORY;
      *object = static_cast<IExtractIconW*>(icon);
      Trace(L"GetUIObjectOf supplied virtual item icon name=" + selected->name);
      return S_OK;
    }
    const auto selection_requests = [&]() {
      std::vector<FileOpenRequest> requests;
      requests.reserve(selected_ids.size());
      for (const std::uint64_t id : selected_ids) {
        auto request = source_->file_open_request(id);
        if (request.has_value()) {
          requests.push_back(std::move(*request));
          continue;
        }
        auto folder = source_->folder_copy_requests(id);
        if (!folder.has_value()) {
          throw std::runtime_error("selected item has no copy request");
        }
        requests.insert(requests.end(),
                        std::make_move_iterator(folder->begin()),
                        std::make_move_iterator(folder->end()));
      }
      return requests;
    };
    const auto folder_requests = [&]() {
      if (selected_ids.size() != 1) {
        throw std::runtime_error("folder copy requires one selection");
      }
      auto requests = source_->folder_copy_requests(selected_ids.front());
      if (!requests.has_value()) {
        throw std::runtime_error("selected folder has no activation request");
      }
      return std::move(*requests);
    };
    if (iid == IID_IDataObject) {
      try {
        auto* data =
            new (std::nothrow) ArchiveDataObject(selection_requests());
        if (data == nullptr) return E_OUTOFMEMORY;
        if (!data->valid()) {
          data->Release();
          return E_FAIL;
        }
        const HRESULT result = data->QueryInterface(iid, object);
        data->Release();
        Trace(L"ArchiveDataObject result=" +
              std::to_wstring(static_cast<long>(result)));
        return result;
      } catch (...) {
        return E_FAIL;
      }
    }
    if ((iid == IID_IContextMenu || iid == IID_IContextMenu2 ||
         iid == IID_IContextMenu3)) {
      ItemContextMenu* menu = nullptr;
      if (all_directories) {
        if (count == 1) {
          if (current_folder_ == nullptr) return E_UNEXPECTED;
          PIDLIST_ABSOLUTE target = ::ILCombine(current_folder_, items[0]);
          if (target == nullptr) return E_OUTOFMEMORY;
          std::optional<std::vector<FileOpenRequest>> requests;
          try {
            requests = folder_requests();
          } catch (...) {
            // Unregistered deterministic smoke folders remain navigation-only.
          }
          menu = new (std::nothrow)
              ItemContextMenu(items[0], target, std::move(requests));
          ::CoTaskMemFree(target);
        } else {
          try {
            menu = new (std::nothrow) ItemContextMenu(selection_requests());
          } catch (...) {
            return E_FAIL;
          }
        }
      } else {
        try {
          menu = new (std::nothrow) ItemContextMenu(selection_requests());
        } catch (...) {
          return E_FAIL;
        }
      }
      if (menu == nullptr) return E_OUTOFMEMORY;
      if (!menu->valid()) {
        menu->Release();
        return E_OUTOFMEMORY;
      }
      const HRESULT result = menu->QueryInterface(iid, object);
      menu->Release();
      Trace(L"ItemContextMenu result=" +
            std::to_wstring(static_cast<long>(result)));
      return result;
    }
    // Per DEFCONTEXTMENU, E_NOTIMPL is the contract that asks Explorer to
    // synthesize its attribute-based default menu.  Constructing that menu
    // recursively from inside GetUIObjectOf fails for a virtual child PIDL
    // and can re-enter this namespace extension.
    return E_NOTIMPL;
  }
  STDMETHODIMP GetDisplayNameOf(PCUITEMID_CHILD item, SHGDNF flags,
                                STRRET* name) override {
    if (item == nullptr) return SetString(name, L"ArchiveFolder");
    try {
      const PCUIDLIST_RELATIVE remainder = ILNext(item);
      if (remainder != nullptr && !ILIsEmpty(remainder)) {
        PITEMID_CHILD first = ::ILCloneFirst(item);
        if (first == nullptr) return E_OUTOFMEMORY;
        IShellFolder* child_folder = nullptr;
        const HRESULT bind_result = BindToObject(
            first, nullptr, IID_IShellFolder,
            reinterpret_cast<void**>(&child_folder));
        ::CoTaskMemFree(first);
        if (FAILED(bind_result) || child_folder == nullptr) {
          Trace(L"GetDisplayNameOf compound bind failed node=" +
                std::to_wstring(node_id_) + L" hr=" +
                std::to_wstring(static_cast<long>(bind_result)));
          return bind_result;
        }
        Trace(L"GetDisplayNameOf delegating compound PIDL node=" +
              std::to_wstring(node_id_));
        const HRESULT result =
            child_folder->GetDisplayNameOf(remainder, flags, name);
        child_folder->Release();
        return result;
      }
      if (node_id_ == 0) {
        const auto archive_path =
            archivefolder::shell::TryGetArchiveRootPath(item);
        if (archive_path.has_value()) {
          const std::filesystem::path path(*archive_path);
          const std::wstring filename = path.filename().wstring();
          const std::wstring result = (flags & SHGDN_FORPARSING) != 0
              ? *archive_path
              : (filename.empty() ? *archive_path : filename);
          Trace(L"GetDisplayNameOf archive-root flags=" +
                std::to_wstring(static_cast<unsigned long>(flags)) +
                L" result=" + result);
          return SetString(name, result);
        }
      }
      const auto snapshot = source_->current();
      const auto id = archivefolder::shell::ValidateItemPidl(item, *snapshot);
      const auto* value = snapshot->find(id);
      if (value == nullptr || value->parent_id != node_id_) return E_INVALIDARG;
      std::wstring result = ShellItemDisplayName(*value);
      if ((flags & SHGDN_FORPARSING) != 0 &&
          (flags & SHGDN_INFOLDER) == 0 && current_folder_ != nullptr) {
        wchar_t* parent_name = nullptr;
        const SIGDN kind = flags == (SHGDN_FORADDRESSBAR | SHGDN_FORPARSING)
            ? SIGDN_DESKTOPABSOLUTEEDITING
            : SIGDN_DESKTOPABSOLUTEPARSING;
        const HRESULT parent_result =
            ::SHGetNameFromIDList(current_folder_, kind, &parent_name);
        if (SUCCEEDED(parent_result) && parent_name != nullptr &&
            parent_name[0] != L'\0') {
          result.assign(parent_name);
          if (result.back() != L'\\') result.push_back(L'\\');
          result.append(value->name);
        }
        if (parent_name != nullptr) ::CoTaskMemFree(parent_name);
        Trace(L"GetDisplayNameOf child parsing flags=" +
              std::to_wstring(static_cast<unsigned long>(flags)) +
              L" parent-hr=" +
              std::to_wstring(static_cast<long>(parent_result)) +
              L" result=" + result);
      }
      return SetString(name, result);
    } catch (const std::invalid_argument&) {
      return E_INVALIDARG;
    }
  }
  STDMETHODIMP SetNameOf(HWND, PCUITEMID_CHILD, LPCWSTR, SHGDNF,
                         PITEMID_CHILD* renamed) override {
    if (renamed != nullptr) *renamed = nullptr;
    return E_ACCESSDENIED;
  }

  STDMETHODIMP GetDefaultSearchGUID(GUID* guid) override {
    if (guid == nullptr) return E_POINTER;
    *guid = GUID_NULL;
    return E_NOTIMPL;
  }
  STDMETHODIMP EnumSearches(IEnumExtraSearch** searches) override {
    if (searches != nullptr) *searches = nullptr;
    return E_NOTIMPL;
  }
  STDMETHODIMP GetDefaultColumn(DWORD, ULONG* sort, ULONG* display) override {
    if (sort == nullptr || display == nullptr) return E_POINTER;
    *sort = 0;
    *display = 0;
    return S_OK;
  }
  STDMETHODIMP GetDefaultColumnState(UINT column,
                                     SHCOLSTATEF* state) override {
    if (state == nullptr) return E_POINTER;
    switch (column) {
      case 0: *state = SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT; return S_OK;
      case 1: *state = SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT; return S_OK;
      case 2: *state = SHCOLSTATE_TYPE_INT | SHCOLSTATE_ONBYDEFAULT; return S_OK;
      case 3: *state = SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT; return S_OK;
      case 4: *state = SHCOLSTATE_TYPE_INT | SHCOLSTATE_ONBYDEFAULT; return S_OK;
      case 5: *state = SHCOLSTATE_TYPE_STR | SHCOLSTATE_ONBYDEFAULT; return S_OK;
      case 6: *state = SHCOLSTATE_TYPE_DATE | SHCOLSTATE_ONBYDEFAULT; return S_OK;
      case 7: *state = SHCOLSTATE_TYPE_STR | SHCOLSTATE_SECONDARYUI; return S_OK;
      default: return E_INVALIDARG;
    }
  }
  STDMETHODIMP GetDetailsEx(PCUITEMID_CHILD item, const SHCOLUMNID* id,
                            VARIANT* value) override {
    if (id == nullptr || value == nullptr) return E_POINTER;
    ::VariantInit(value);
    try {
      const auto snapshot = source_->current();
      const auto item_id =
          archivefolder::shell::ValidateItemPidl(item, *snapshot);
      const auto* entry = snapshot->find(item_id);
      if (entry == nullptr || entry->parent_id != node_id_) return E_INVALIDARG;
      Trace(L"IShellFolder2::GetDetailsEx node=" +
            std::to_wstring(node_id_) + L" item=" + entry->name +
            L" key=" + GuidText(id->fmtid) + L":" +
            std::to_wstring(id->pid));
      const auto set_text = [value](const std::wstring_view text) -> HRESULT {
        value->bstrVal = ::SysAllocStringLen(
            text.data(), static_cast<UINT>(text.size()));
        if (value->bstrVal == nullptr && !text.empty()) return E_OUTOFMEMORY;
        value->vt = VT_BSTR;
        return S_OK;
      };
      // Windows 10's details pane asks IShellFolder2 directly for these
      // property-list keys.  Returning them only from IPropertyStore is not
      // sufficient for virtual children selected in an Explorer folder view.
      constexpr std::wstring_view preview_properties =
          L"prop:System.ItemTypeText;System.Size;"
          L"System.FileAllocationSize;System.IsEncrypted;System.DateModified";
      if (IsEqualPropertyKey(*id, PKEY_PropList_PreviewDetails) ||
          IsEqualPropertyKey(*id, PKEY_PropList_FullDetails) ||
          IsEqualPropertyKey(*id, PKEY_PropList_InfoTip) ||
          IsEqualPropertyKey(*id, PKEY_PropList_XPDetailsPanel) ||
          IsEqualPropertyKey(*id, PKEY_PropList_TileInfo)) {
        return set_text(preview_properties);
      }
      if (IsEqualPropertyKey(*id, PKEY_PropList_PreviewTitle)) {
        return set_text(L"prop:System.ItemNameDisplay;System.ItemTypeText");
      }
      // Inner archive items have no filesystem association from which Windows
      // can recover their core display properties.  Supplying these values
      // through AssocGetDetailsOfPropKey left Win10's folder view with blank,
      // typeless artifacts even though enumeration and GetDisplayNameOf
      // succeeded.  Core snapshot metadata must be authoritative here.
      if (IsEqualPropertyKey(*id, PKEY_ItemNameDisplay) ||
          IsEqualPropertyKey(*id, PKEY_ItemName) ||
          IsEqualPropertyKey(*id, PKEY_FileName)) {
        return set_text(ShellItemDisplayName(*entry));
      }
      if (IsEqualPropertyKey(*id, PKEY_ItemTypeText)) {
        return set_text(ShellItemTypeText(*entry));
      }
      if (IsEqualPropertyKey(*id, PKEY_Size)) {
        if (!entry->size.has_value()) return S_FALSE;
        value->vt = VT_UI8;
        value->ullVal = *entry->size;
        return S_OK;
      }
      if (IsEqualPropertyKey(*id, kPackedSizeKey)) {
        if (!entry->packed_size.has_value()) return S_FALSE;
        value->vt = VT_UI8;
        value->ullVal = *entry->packed_size;
        return S_OK;
      }
      if (IsEqualPropertyKey(*id, PKEY_IsEncrypted)) {
        value->vt = VT_BOOL;
        value->boolVal = entry->encrypted ? VARIANT_TRUE : VARIANT_FALSE;
        return S_OK;
      }
      if (IsEqualPropertyKey(*id, kCompressionRatioKey)) {
        if (!entry->size.has_value() || !entry->packed_size.has_value() ||
            *entry->size == 0) return S_FALSE;
        const std::uint64_t packed_percent =
            std::min<std::uint64_t>(100, (*entry->packed_size * 100) /
                                             *entry->size);
        return set_text(std::to_wstring(100 - packed_percent) + L"%");
      }
      if (IsEqualPropertyKey(*id, kCompressionMethodKey)) {
        const std::wstring method = ArchiveMethodText(*entry);
        if (method.empty()) return S_FALSE;
        return set_text(method);
      }
      if (IsEqualPropertyKey(*id, PKEY_SFGAOFlags)) {
        SFGAOF attributes = ~SFGAO_PKEYSFGAOMASK;
        PCUITEMID_CHILD child = item;
        const HRESULT result = GetAttributesOf(1, &child, &attributes);
        if (FAILED(result)) return result;
        value->vt = VT_UI4;
        value->ulVal = attributes;
        return S_OK;
      }
      if (!IsEqualPropertyKey(*id, PKEY_DateModified)) {
        BOOL found = FALSE;
        const HRESULT associated = ::AssocGetDetailsOfPropKey(
            static_cast<IShellFolder2*>(this), item, id, value, &found);
        if (SUCCEEDED(associated) && found) return associated;
        ::VariantClear(value);
        return E_NOTIMPL;
      }
      if (!entry->modified_time.has_value()) {
        return S_FALSE;
      }
      SYSTEMTIME modified{};
      DATE date = 0;
      if (!::FileTimeToSystemTime(&*entry->modified_time, &modified) ||
          !::SystemTimeToVariantTime(&modified, &date)) {
        return E_FAIL;
      }
      value->vt = VT_DATE;
      value->date = date;
      return S_OK;
    } catch (const std::invalid_argument&) {
      return E_INVALIDARG;
    }
  }
  STDMETHODIMP GetDetailsOf(PCUITEMID_CHILD item, UINT column,
                            SHELLDETAILS* details) override {
    if (details == nullptr) return E_POINTER;
    static const PROPERTYKEY keys[]{
        PKEY_ItemNameDisplay, PKEY_ItemTypeText, kPackedSizeKey,
        PKEY_IsEncrypted, PKEY_Size, kCompressionRatioKey,
        PKEY_DateModified, kCompressionMethodKey};
    if (column >= std::size(keys)) return E_INVALIDARG;
    details->fmt = (column == 2 || column == 4) ? LVCFMT_RIGHT : LVCFMT_LEFT;
    details->cxChar = column == 0 ? 36 : 18;
    if (item == nullptr) {
      std::wstring header;
      switch (column) {
        case 0: header = PropertyCaption(PKEY_ItemNameDisplay, L"Name"); break;
        case 1: header = PropertyCaption(PKEY_ItemTypeText, L"Type"); break;
        case 2: header = GermanUiLanguage() ? L"Komprimierte Gr\u00f6\u00dfe"
                                             : L"Compressed size"; break;
        case 3: header = PropertyCaption(PKEY_IsEncrypted,
                                         GermanUiLanguage() ? L"Verschl\u00fcsselt"
                                                            : L"Encrypted"); break;
        case 4: header = PropertyCaption(PKEY_Size, L"Size"); break;
        case 5: header = GermanUiLanguage() ? L"Verh\u00e4ltnis" : L"Ratio"; break;
        case 6: header = PropertyCaption(PKEY_DateModified,
                                         GermanUiLanguage() ? L"\u00c4nderungsdatum"
                                                            : L"Date modified"); break;
        case 7: header = GermanUiLanguage() ? L"Methode" : L"Method"; break;
        default: return E_INVALIDARG;
      }
      Trace(L"GetDetailsOf header column=" + std::to_wstring(column) +
            L" text=" + header);
      return SetString(&details->str, header);
    }
    try {
      if (node_id_ == 0) {
        const auto archive_path =
            archivefolder::shell::TryGetArchiveRootPath(item);
        if (archive_path.has_value()) {
          if (column == 0) {
            const std::wstring filename =
                std::filesystem::path(*archive_path).filename().wstring();
            return SetString(&details->str,
                             filename.empty() ? *archive_path : filename);
          }
          return SetString(&details->str, column == 1
                                             ? NativeItemType(*archive_path, false)
                                             : L"");
        }
      }
      const auto snapshot = source_->current();
      const auto id = archivefolder::shell::ValidateItemPidl(item, *snapshot);
      const auto* value = snapshot->find(id);
      if (value == nullptr || value->parent_id != node_id_) return E_INVALIDARG;
      Trace(L"IShellFolder2::GetDetailsOf node=" +
            std::to_wstring(node_id_) + L" item=" + value->name +
            L" column=" + std::to_wstring(column));
      if (column == 0) {
        return SetString(&details->str, ShellItemDisplayName(*value));
      }
      if (column == 1) {
        return SetString(&details->str, ShellItemTypeText(*value));
      }
      if (column == 2) {
        return SetString(&details->str,
                         value->packed_size.has_value()
                             ? std::to_wstring(*value->packed_size) : L"");
      }
      if (column == 3) {
        return SetString(&details->str, value->is_directory
                                           ? L""
                                           : (GermanUiLanguage()
                                                  ? (value->encrypted ? L"Ja" : L"Nein")
                                                  : (value->encrypted ? L"Yes" : L"No")));
      }
      if (column == 4) return SetString(&details->str,
          value->size.has_value() ? std::to_wstring(*value->size) : L"");
      if (column == 5) {
        if (!value->size.has_value() || !value->packed_size.has_value() ||
            *value->size == 0) return SetString(&details->str, L"");
        const auto percent = std::min<std::uint64_t>(
            100, (*value->packed_size * 100) / *value->size);
        return SetString(&details->str,
                         std::to_wstring(100 - percent) + L"%");
      }
      if (column == 6) return SetString(
          &details->str, value->modified_time.has_value()
                             ? FormatModifiedTime(*value->modified_time) : L"");
      return SetString(&details->str, ArchiveMethodText(*value));
    } catch (const std::invalid_argument&) {
      return E_INVALIDARG;
    }
  }
  STDMETHODIMP MapColumnToSCID(UINT column, SHCOLUMNID* id) override {
    if (id == nullptr) return E_POINTER;
    static const PROPERTYKEY keys[]{
        PKEY_ItemNameDisplay, PKEY_ItemTypeText, kPackedSizeKey,
        PKEY_IsEncrypted, PKEY_Size, kCompressionRatioKey,
        PKEY_DateModified, kCompressionMethodKey};
    if (column >= std::size(keys)) return E_INVALIDARG;
    *id = keys[column];
    return S_OK;
  }

 private:
  HRESULT InitializeChildIdentity(PCIDLIST_ABSOLUTE parent,
                                  PCUIDLIST_RELATIVE child) {
    if (parent == nullptr || child == nullptr) return E_UNEXPECTED;
    PIDLIST_ABSOLUTE combined = ::ILCombine(parent, child);
    if (combined == nullptr) return E_OUTOFMEMORY;
    if (current_folder_ != nullptr) ::CoTaskMemFree(current_folder_);
    current_folder_ = combined;
    Trace(L"ArchiveFolder child identity initialized; pidl bytes=" +
          std::to_wstring(::ILGetSize(current_folder_)));
    return S_OK;
  }

  HRESULT InitializeArchivePath(const std::filesystem::path& archive_path,
                                PCIDLIST_ABSOLUTE identity) {
    if (identity == nullptr) return E_POINTER;
    if (current_folder_ != nullptr) {
      ::CoTaskMemFree(current_folder_);
      current_folder_ = nullptr;
    }
    current_folder_ = ::ILCloneFull(identity);
    if (current_folder_ == nullptr) return E_OUTOFMEMORY;
    PIDLIST_ABSOLUTE notification = ::ILCloneFull(identity);
    if (notification == nullptr) return E_OUTOFMEMORY;
    Trace(L"InitializeArchivePath activating: " + archive_path.wstring());
    const HRESULT activation = source_->activate(archive_path, notification);
    Trace(L"InitializeArchivePath activation result=" +
          std::to_wstring(static_cast<long>(activation)));
    return activation;
  }

  ~ArchiveFolder() {
    if (current_folder_ != nullptr) ::CoTaskMemFree(current_folder_);
    --g_object_count;
  }
  std::atomic<ULONG> references_{1};
  PIDLIST_ABSOLUTE current_folder_ = nullptr;
  std::shared_ptr<SnapshotSource> source_;
  CLSID class_id_{};
  std::uint64_t node_id_ = 0;
};

class ClassFactory final : public IClassFactory {
 public:
  ClassFactory(std::shared_ptr<const archivefolder::shell::ShellSnapshot> snapshot,
               const CLSID& class_id,
               std::optional<ActivationConfig> activation = std::nullopt)
      : snapshot_(std::move(snapshot)), class_id_(class_id),
        activation_(std::move(activation)) {
    ++g_object_count;
  }
  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == IID_IClassFactory) {
      *object = static_cast<IClassFactory*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  STDMETHODIMP CreateInstance(IUnknown* outer, REFIID iid,
                              void** object) override {
    Trace(L"IClassFactory::CreateInstance iid=" + GuidText(iid));
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (outer != nullptr) return CLASS_E_NOAGGREGATION;
    std::shared_ptr<SnapshotSource> source;
    try {
      source = std::make_shared<SnapshotSource>(snapshot_, activation_);
    } catch (const std::bad_alloc&) {
      return E_OUTOFMEMORY;
    }
    auto* folder = new (std::nothrow) ArchiveFolder(std::move(source), class_id_);
    if (folder == nullptr) return E_OUTOFMEMORY;
    const HRESULT result = folder->QueryInterface(iid, object);
    folder->Release();
    return result;
  }
  STDMETHODIMP LockServer(BOOL lock) override {
    if (lock) ++g_server_locks;
    else --g_server_locks;
    return S_OK;
  }

 private:
  ~ClassFactory() { --g_object_count; }
  std::atomic<ULONG> references_{1};
  std::shared_ptr<const archivefolder::shell::ShellSnapshot> snapshot_;
  CLSID class_id_{};
  std::optional<ActivationConfig> activation_;
};

class BrowseCommand final : public IExecuteCommand,
                            public IObjectWithSelection,
                            public IObjectWithSite {
 public:
  BrowseCommand() { ++g_object_count; }
  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == IID_IExecuteCommand) {
      *object = static_cast<IExecuteCommand*>(this);
    } else if (iid == IID_IObjectWithSelection) {
      *object = static_cast<IObjectWithSelection*>(this);
    } else if (iid == IID_IObjectWithSite) {
      *object = static_cast<IObjectWithSite*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  STDMETHODIMP SetSelection(IShellItemArray* selection) override {
    if (selection != nullptr) selection->AddRef();
    if (selection_ != nullptr) selection_->Release();
    selection_ = selection;
    Trace(L"BrowseCommand received Explorer selection");
    return S_OK;
  }
  STDMETHODIMP GetSelection(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    return selection_ == nullptr ? E_FAIL : selection_->QueryInterface(iid, object);
  }
  STDMETHODIMP SetSite(IUnknown* site) override {
    if (site != nullptr) site->AddRef();
    if (site_ != nullptr) site_->Release();
    site_ = site;
    Trace(site == nullptr ? L"BrowseCommand site cleared"
                          : L"BrowseCommand received Explorer site");
    return S_OK;
  }
  STDMETHODIMP GetSite(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    return site_ == nullptr ? E_FAIL : site_->QueryInterface(iid, object);
  }
  STDMETHODIMP SetKeyState(DWORD) override { return S_OK; }
  STDMETHODIMP SetParameters(LPCWSTR) override { return S_OK; }
  STDMETHODIMP SetPosition(POINT) override { return S_OK; }
  STDMETHODIMP SetShowWindow(int) override { return S_OK; }
  STDMETHODIMP SetNoShowUI(BOOL) override { return S_OK; }
  STDMETHODIMP SetDirectory(LPCWSTR) override { return S_OK; }
  STDMETHODIMP Execute() override {
    Trace(L"BrowseCommand Execute entered");
    if (selection_ == nullptr) {
      Trace(L"BrowseCommand Execute has no selection");
      return E_UNEXPECTED;
    }
    DWORD count = 0;
    HRESULT result = selection_->GetCount(&count);
    if (FAILED(result) || count != 1) {
      Trace(L"BrowseCommand selection count result=" +
            std::to_wstring(static_cast<long>(result)) + L" count=" +
            std::to_wstring(count));
      return FAILED(result) ? result : E_INVALIDARG;
    }
    Trace(L"BrowseCommand selection count accepted");
    IShellItem* selected = nullptr;
    result = selection_->GetItemAt(0, &selected);
    if (FAILED(result)) {
      Trace(L"BrowseCommand GetItemAt result=" +
            std::to_wstring(static_cast<long>(result)));
      return result;
    }
    Trace(L"BrowseCommand selected item acquired");
    PWSTR path_text = nullptr;
    result = selected->GetDisplayName(SIGDN_FILESYSPATH, &path_text);
    selected->Release();
    std::filesystem::path archive;
    if (SUCCEEDED(result) && path_text != nullptr) {
      archive = path_text;
      ::CoTaskMemFree(path_text);
      Trace(L"BrowseCommand filesystem path: " + archive.wstring());
    } else {
      Trace(L"BrowseCommand SIGDN_FILESYSPATH result=" +
            std::to_wstring(static_cast<long>(result)));
      IDataObject* data = nullptr;
      result = selection_->BindToHandler(
          nullptr, BHID_DataObject, IID_IDataObject,
          reinterpret_cast<void**>(&data));
      if (SUCCEEDED(result) && data != nullptr) {
        FORMATETC format{static_cast<CLIPFORMAT>(CF_HDROP), nullptr,
                         DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium{};
        result = data->GetData(&format, &medium);
        if (SUCCEEDED(result)) {
          const auto drop = static_cast<HDROP>(medium.hGlobal);
          if (drop != nullptr && ::DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0) == 1) {
            const UINT required = ::DragQueryFileW(drop, 0, nullptr, 0);
            std::vector<wchar_t> value(static_cast<std::size_t>(required) + 1);
            if (::DragQueryFileW(drop, 0, value.data(),
                                 static_cast<UINT>(value.size())) == required) {
              archive = value.data();
            }
          }
          ::ReleaseStgMedium(&medium);
        }
        data->Release();
      }
      Trace(L"BrowseCommand CF_HDROP result=" +
            std::to_wstring(static_cast<long>(result)));
    }
    if (archive.empty() || !std::filesystem::is_regular_file(archive)) {
      Trace(L"BrowseCommand could not resolve a filesystem archive");
      return HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    }
    Trace(L"BrowseCommand filesystem archive validated");

    PIDLIST_ABSOLUTE root = nullptr;
    Trace(L"BrowseCommand parsing namespace root");
    result = ::SHParseDisplayName(
        L"::{7D338E5A-94D8-4B82-A886-5257B5B9D493}", nullptr, &root, 0,
        nullptr);
    Trace(L"BrowseCommand namespace parse result=" +
          std::to_wstring(static_cast<long>(result)));
    if (FAILED(result)) return result;
    PITEMID_CHILD child = nullptr;
    try {
      child = archivefolder::shell::CreateArchiveRootPidl(archive.wstring());
    } catch (...) {
      Trace(L"BrowseCommand archive-root child creation threw");
      ::CoTaskMemFree(root);
      return E_INVALIDARG;
    }
    Trace(L"BrowseCommand archive-root child created=" +
          std::to_wstring(child != nullptr));
    PIDLIST_ABSOLUTE target = child == nullptr ? nullptr : ::ILCombine(root, child);
    ::CoTaskMemFree(child);
    ::CoTaskMemFree(root);
    if (target == nullptr) {
      Trace(L"BrowseCommand ILCombine failed");
      return E_OUTOFMEMORY;
    }

    Trace(L"BrowseCommand navigating archive: " + archive.wstring());
    IShellBrowser* browser = nullptr;
    IServiceProvider* provider = nullptr;
    if (site_ != nullptr &&
        SUCCEEDED(site_->QueryInterface(IID_IServiceProvider,
                                        reinterpret_cast<void**>(&provider)))) {
      result = provider->QueryService(SID_STopLevelBrowser, IID_IShellBrowser,
                                      reinterpret_cast<void**>(&browser));
      if (FAILED(result)) {
        result = provider->QueryService(SID_SShellBrowser, IID_IShellBrowser,
                                        reinterpret_cast<void**>(&browser));
      }
      provider->Release();
    }
    if (browser != nullptr) {
      result = browser->BrowseObject(
          target, static_cast<UINT>(SBSP_ABSOLUTE | SBSP_SAMEBROWSER));
      browser->Release();
      Trace(L"BrowseCommand BrowseObject result=" +
            std::to_wstring(static_cast<long>(result)));
    }
    if (browser == nullptr || FAILED(result)) {
      result = ::SHOpenFolderAndSelectItems(target, 0, nullptr, 0);
      Trace(L"BrowseCommand fallback SHOpenFolderAndSelectItems result=" +
            std::to_wstring(static_cast<long>(result)));
    }
    ::CoTaskMemFree(target);
    return result;
  }

 private:
  ~BrowseCommand() {
    if (selection_ != nullptr) selection_->Release();
    if (site_ != nullptr) site_->Release();
    --g_object_count;
  }
  std::atomic<ULONG> references_{1};
  IShellItemArray* selection_ = nullptr;
  IUnknown* site_ = nullptr;
};

class BrowseCommandFactory final : public IClassFactory {
 public:
  BrowseCommandFactory() { ++g_object_count; }
  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid != IID_IUnknown && iid != IID_IClassFactory) return E_NOINTERFACE;
    *object = static_cast<IClassFactory*>(this);
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  STDMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (outer != nullptr) return CLASS_E_NOAGGREGATION;
    auto* command = new (std::nothrow) BrowseCommand();
    if (command == nullptr) return E_OUTOFMEMORY;
    const HRESULT result = command->QueryInterface(iid, object);
    command->Release();
    return result;
  }
  STDMETHODIMP LockServer(BOOL lock) override {
    if (lock) ++g_server_locks; else --g_server_locks;
    return S_OK;
  }
 private:
  ~BrowseCommandFactory() { --g_object_count; }
  std::atomic<ULONG> references_{1};
};

int ArchiveIconResource(const std::filesystem::path& path) {
  std::wstring extension = path.extension().wstring();
  for (auto& character : extension) character = static_cast<wchar_t>(towlower(character));
  if (extension == L".001") return 101;
  if (extension == L".7z") return 102;
  if (extension == L".bz2" || extension == L".tbz" || extension == L".tbz2") return 103;
  if (extension == L".cab") return 104;
  if (extension == L".cpio") return 105;
  if (extension == L".deb") return 106;
  if (extension == L".gz" || extension == L".tgz") return 107;
  if (extension == L".rar") return 108;
  if (extension == L".tar") return 109;
  if (extension == L".wim") return 110;
  if (extension == L".xz" || extension == L".txz") return 111;
  if (extension == L".zip") return 112;
  if (extension == L".zst" || extension == L".tzst") return 113;
  if (extension == L".apfs") return 114;
  if (extension == L".apm") return 115;
  if (extension == L".arj") return 116;
  if (extension == L".dmg") return 117;
  if (extension == L".fat") return 118;
  if (extension == L".hfs" || extension == L".hfsx") return 119;
  if (extension == L".iso" || extension == L".udf" || extension == L".img") return 120;
  if (extension == L".lha") return 121;
  if (extension == L".lzh") return 122;
  if (extension == L".ntfs") return 123;
  if (extension == L".rpm") return 124;
  if (extension == L".cramfs" || extension == L".ext" ||
      extension == L".ext2" || extension == L".ext3" ||
      extension == L".ext4" || extension == L".squashfs") return 125;
  if (extension == L".vhd" || extension == L".vhdx" ||
      extension == L".avhdx" || extension == L".vmdk" ||
      extension == L".vdi" || extension == L".qcow" ||
      extension == L".qcow2" || extension == L".qcow2c" ||
      extension == L".gpt" || extension == L".mbr" ||
      extension == L".lpimg" || extension == L".simg") return 126;
  if (extension == L".xar" || extension == L".xip" || extension == L".pkg") return 127;
  if (extension == L".z" || extension == L".taz") return 128;
  return 1;
}

class ArchiveIconHandler final : public IPersistFile, public IExtractIconW {
 public:
  ArchiveIconHandler() { ++g_object_count; }
  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == IID_IPersist || iid == IID_IPersistFile) {
      *object = static_cast<IPersistFile*>(this);
    } else if (iid == IID_IExtractIconW) {
      *object = static_cast<IExtractIconW*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  STDMETHODIMP GetClassID(CLSID* class_id) override {
    if (class_id == nullptr) return E_POINTER;
    *class_id = archivefolder::shell::CLSID_ArchiveFolderIconHandler;
    return S_OK;
  }
  STDMETHODIMP IsDirty() override { return S_FALSE; }
  STDMETHODIMP Load(LPCOLESTR file, DWORD) override {
    if (file == nullptr || *file == L'\0') return E_INVALIDARG;
    file_ = file;
    Trace(L"ArchiveIconHandler loaded: " + file_.wstring());
    return S_OK;
  }
  STDMETHODIMP Save(LPCOLESTR, BOOL) override { return E_NOTIMPL; }
  STDMETHODIMP SaveCompleted(LPCOLESTR) override { return E_NOTIMPL; }
  STDMETHODIMP GetCurFile(LPOLESTR* file) override {
    if (file == nullptr) return E_POINTER;
    *file = nullptr;
    if (file_.empty()) return S_FALSE;
    const std::wstring value = file_.wstring();
    const std::size_t bytes = (value.size() + 1) * sizeof(wchar_t);
    *file = static_cast<LPOLESTR>(::CoTaskMemAlloc(bytes));
    if (*file == nullptr) return E_OUTOFMEMORY;
    std::memcpy(*file, value.c_str(), bytes);
    return S_OK;
  }
  STDMETHODIMP GetIconLocation(UINT, LPWSTR icon_file, UINT capacity,
                               int* index, UINT* flags) override {
    if (icon_file == nullptr || capacity == 0 || index == nullptr || flags == nullptr)
      return E_POINTER;
    const std::wstring location =
        (ModuleDirectory() / L"ArchiveFolderSettings.exe").wstring();
    if (location.size() + 1 > capacity) return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    std::wmemcpy(icon_file, location.c_str(), location.size() + 1);
    *index = -ArchiveIconResource(file_);
    *flags = GIL_PERCLASS;
    Trace(L"ArchiveIconHandler resource=" + std::to_wstring(-*index));
    return S_OK;
  }
  STDMETHODIMP Extract(LPCWSTR, UINT, HICON*, HICON*, UINT) override {
    return S_FALSE;
  }
 private:
  ~ArchiveIconHandler() { --g_object_count; }
  std::atomic<ULONG> references_{1};
  std::filesystem::path file_;
};

class IconHandlerFactory final : public IClassFactory {
 public:
  IconHandlerFactory() { ++g_object_count; }
  STDMETHODIMP QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid != IID_IUnknown && iid != IID_IClassFactory) return E_NOINTERFACE;
    *object = static_cast<IClassFactory*>(this); AddRef(); return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_; if (remaining == 0) delete this; return remaining;
  }
  STDMETHODIMP CreateInstance(IUnknown* outer, REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (outer != nullptr) return CLASS_E_NOAGGREGATION;
    auto* handler = new (std::nothrow) ArchiveIconHandler();
    if (handler == nullptr) return E_OUTOFMEMORY;
    const HRESULT result = handler->QueryInterface(iid, object);
    handler->Release(); return result;
  }
  STDMETHODIMP LockServer(BOOL lock) override {
    if (lock) ++g_server_locks; else --g_server_locks; return S_OK;
  }
 private:
  ~IconHandlerFactory() { --g_object_count; }
  std::atomic<ULONG> references_{1};
};

}  // namespace

STDAPI DllCanUnloadNow() {
  return g_object_count == 0 && g_server_locks == 0 ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID class_id, REFIID iid, void** object) {
  Trace(L"DllGetClassObject clsid=" + GuidText(class_id) +
        L" iid=" + GuidText(iid));
  if (object == nullptr) return E_POINTER;
  *object = nullptr;
  if (class_id == archivefolder::shell::CLSID_ArchiveFolderBrowseCommand) {
    auto* factory = new (std::nothrow) BrowseCommandFactory();
    if (factory == nullptr) return E_OUTOFMEMORY;
    const HRESULT result = factory->QueryInterface(iid, object);
    factory->Release();
    return result;
  }
  if (class_id == archivefolder::shell::CLSID_ArchiveFolderIconHandler) {
    auto* factory = new (std::nothrow) IconHandlerFactory();
    if (factory == nullptr) return E_OUTOFMEMORY;
    const HRESULT result = factory->QueryInterface(iid, object);
    factory->Release();
    return result;
  }
  const bool smoke = class_id == archivefolder::shell::CLSID_ArchiveFolderSmokeTest;
  const bool ipc_smoke =
      class_id == archivefolder::shell::CLSID_ArchiveFolderIpcSmokeTest;
  const bool launch_smoke =
      class_id == archivefolder::shell::CLSID_ArchiveFolderLaunchSmokeTest;
  const bool async_smoke =
      class_id == archivefolder::shell::CLSID_ArchiveFolderAsyncSmokeTest;
  if (class_id != archivefolder::shell::CLSID_ArchiveFolder && !smoke &&
      !ipc_smoke && !launch_smoke && !async_smoke) {
    return CLASS_E_CLASSNOTAVAILABLE;
  }
  try {
    std::shared_ptr<const archivefolder::shell::ShellSnapshot> snapshot;
    if (launch_smoke) snapshot = LaunchSmokeSnapshot();
    else if (ipc_smoke) snapshot = IpcSmokeSnapshot();
    else if (smoke) snapshot = archivefolder::shell::SmokeTestSnapshot();
    else snapshot = archivefolder::shell::EmptySnapshot();
    std::optional<ActivationConfig> activation;
    if (async_smoke) {
      activation = AsyncSmokeConfig();
    } else if (class_id == archivefolder::shell::CLSID_ArchiveFolder) {
      const auto directory = ModuleDirectory();
      activation = ActivationConfig{directory / L"ArchiveHost.exe",
                                    directory / L"7z.dll", 30000};
    }
    auto* factory = new (std::nothrow)
        ClassFactory(std::move(snapshot), class_id, std::move(activation));
    if (factory == nullptr) return E_OUTOFMEMORY;
    const HRESULT result = factory->QueryInterface(iid, object);
    factory->Release();
    return result;
  } catch (const std::bad_alloc&) {
    return E_OUTOFMEMORY;
  } catch (...) {
    return E_FAIL;
  }
}

BOOL WINAPI DllMain(HINSTANCE module, const DWORD reason, void*) {
  if (reason == DLL_PROCESS_ATTACH) {
    g_module = module;
    ::DisableThreadLibraryCalls(module);
  }
  return TRUE;
}
