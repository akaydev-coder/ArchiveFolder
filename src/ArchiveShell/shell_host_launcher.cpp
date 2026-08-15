#include "shell_host_launcher.h"

#include "shell_ipc_client.h"

#include <bcrypt.h>

#include <array>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace archivefolder::shell {
namespace {

std::system_error WindowsError(const char* operation) {
  return {static_cast<int>(::GetLastError()), std::system_category(), operation};
}

class Handle final {
 public:
  explicit Handle(const HANDLE value = nullptr) : value_(value) {}
  ~Handle() {
    if (value_ != nullptr && value_ != INVALID_HANDLE_VALUE) ::CloseHandle(value_);
  }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  Handle(Handle&& other) noexcept : value_(std::exchange(other.value_, nullptr)) {}
  Handle& operator=(Handle&& other) noexcept {
    if (this != &other) {
      if (value_ != nullptr && value_ != INVALID_HANDLE_VALUE) ::CloseHandle(value_);
      value_ = std::exchange(other.value_, nullptr);
    }
    return *this;
  }
  [[nodiscard]] HANDLE get() const noexcept { return value_; }

 private:
  HANDLE value_;
};

void RandomBytes(void* output, const ULONG size) {
  const NTSTATUS result = ::BCryptGenRandom(
      nullptr, static_cast<PUCHAR>(output), size, BCRYPT_USE_SYSTEM_PREFERRED_RNG);
  if (result < 0) throw std::runtime_error("BCryptGenRandom failed");
}

std::wstring RandomToken() {
  std::array<std::uint8_t, 16> bytes{};
  RandomBytes(bytes.data(), static_cast<ULONG>(bytes.size()));
  constexpr wchar_t digits[] = L"0123456789abcdef";
  std::wstring token;
  token.reserve(bytes.size() * 2);
  for (const std::uint8_t byte : bytes) {
    token.push_back(digits[byte >> 4]);
    token.push_back(digits[byte & 15]);
  }
  return token;
}

std::uint64_t RandomGeneration() {
  std::uint64_t generation = 0;
  do {
    RandomBytes(&generation, sizeof(generation));
  } while (generation == 0);
  return generation;
}

std::wstring QuoteArgument(const std::wstring_view argument) {
  if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") ==
                              std::wstring_view::npos) {
    return std::wstring(argument);
  }
  std::wstring output(1, L'\"');
  std::size_t backslashes = 0;
  for (const wchar_t character : argument) {
    if (character == L'\\') {
      ++backslashes;
      continue;
    }
    if (character == L'\"') {
      output.append(backslashes * 2 + 1, L'\\');
      output.push_back(L'\"');
    } else {
      output.append(backslashes, L'\\');
      output.push_back(character);
    }
    backslashes = 0;
  }
  output.append(backslashes * 2, L'\\');
  output.push_back(L'\"');
  return output;
}

void ValidateFile(const std::filesystem::path& path, const char* description) {
  if (path.empty() || path.is_relative() || !std::filesystem::is_regular_file(path)) {
    throw std::invalid_argument(std::string(description) +
                                " must be an absolute regular file");
  }
}

class ChildHost final {
 public:
  ChildHost(const std::filesystem::path& host_path,
            const std::filesystem::path& library_path,
            const std::wstring_view token,
            const bool interactive_listing = false)
      : ChildHost(host_path, (interactive_listing
                                  ? L"--serve-once-interactive "
                                  : L"--serve-once ") +
                                 QuoteArgument(library_path.wstring()) + L" " +
                                 QuoteArgument(token)) {}

  ChildHost(const std::filesystem::path& host_path,
            const std::filesystem::path& library_path,
            const std::wstring_view token,
            const std::nullptr_t)
      : ChildHost(host_path, L"--serve-session " +
                                 QuoteArgument(library_path.wstring()) + L" " +
                                 QuoteArgument(token)) {}

  ChildHost(const std::filesystem::path& host_path,
            const std::filesystem::path& library_path,
            const std::filesystem::path& archive_path,
            const std::wstring_view entry_path,
            const std::filesystem::path& destination_path)
      : ChildHost(host_path, L"--extract " +
                                 QuoteArgument(library_path.wstring()) + L" " +
                                 QuoteArgument(archive_path.wstring()) + L" " +
                                 QuoteArgument(entry_path) + L" " +
                                 QuoteArgument(destination_path.wstring())) {}

  ChildHost(const std::filesystem::path& host_path,
            const std::filesystem::path& library_path,
            const std::filesystem::path& archive_path,
            const std::vector<EntryExtraction>& entries)
      : ChildHost(host_path, [&]() {
          std::wstring arguments =
              L"--extract-many " + QuoteArgument(library_path.wstring()) +
              L" " + QuoteArgument(archive_path.wstring());
          for (const auto& entry : entries) {
            arguments += L" " + QuoteArgument(entry.entry_path) + L" " +
                         QuoteArgument(entry.destination_path.wstring());
          }
          if (arguments.size() >= 30000) {
            throw std::length_error("batch extraction command is too long");
          }
          return arguments;
        }()) {}

  void require_successful_exit(const DWORD timeout) const {
    const DWORD wait = ::WaitForSingleObject(process_.get(), timeout);
    if (wait == WAIT_TIMEOUT) throw std::runtime_error("ArchiveHost did not exit in time");
    if (wait != WAIT_OBJECT_0) throw WindowsError("WaitForSingleObject");
    DWORD exit_code = 0;
    if (!::GetExitCodeProcess(process_.get(), &exit_code)) {
      throw WindowsError("GetExitCodeProcess");
    }
    if (exit_code != 0) throw std::runtime_error("ArchiveHost reported a failure");
  }

 private:
  ChildHost(const std::filesystem::path& host_path,
            const std::wstring& arguments) {
    job_ = Handle(::CreateJobObjectW(nullptr, nullptr));
    if (job_.get() == nullptr) throw WindowsError("CreateJobObjectW");
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!::SetInformationJobObject(job_.get(), JobObjectExtendedLimitInformation,
                                   &limits, sizeof(limits))) {
      throw WindowsError("SetInformationJobObject");
    }

    std::wstring command = QuoteArgument(host_path.wstring()) + L" " + arguments;
    std::vector<wchar_t> mutable_command(command.begin(), command.end());
    mutable_command.push_back(L'\0');
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!::CreateProcessW(host_path.c_str(), mutable_command.data(), nullptr, nullptr,
                          FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                          host_path.parent_path().c_str(), &startup, &process)) {
      throw WindowsError("CreateProcessW");
    }
    process_ = Handle(process.hProcess);
    thread_ = Handle(process.hThread);
    static_cast<void>(::AllowSetForegroundWindow(process.dwProcessId));
    if (!::AssignProcessToJobObject(job_.get(), process_.get())) {
      const DWORD error = ::GetLastError();
      ::TerminateProcess(process_.get(), ERROR_ACCESS_DENIED);
      ::WaitForSingleObject(process_.get(), 5000);
      throw std::system_error(static_cast<int>(error), std::system_category(),
                              "AssignProcessToJobObject");
    }
    if (::ResumeThread(thread_.get()) == static_cast<DWORD>(-1)) {
      const DWORD error = ::GetLastError();
      ::TerminateProcess(process_.get(), ERROR_PROCESS_ABORTED);
      ::WaitForSingleObject(process_.get(), 5000);
      throw std::system_error(static_cast<int>(error), std::system_category(),
                              "ResumeThread");
    }
  }

  // Reverse destruction closes the process/thread handles before the job. The
  // final job close terminates a child that is still running on any error path.
  Handle job_;
  Handle process_;
  Handle thread_;
};

DWORD RemainingBudget(const ULONGLONG started, const DWORD total) {
  const ULONGLONG elapsed = ::GetTickCount64() - started;
  if (elapsed >= total) throw std::runtime_error("host session exceeded its timeout");
  return static_cast<DWORD>(total - elapsed);
}

}  // namespace

class ArchiveHostSession::Impl final {
 public:
  Impl(std::unique_ptr<ChildHost> host, std::unique_ptr<IpcArchiveSession> ipc)
      : host_(std::move(host)), ipc_(std::move(ipc)) {}
  void extract(const std::wstring_view entry_path,
               const std::filesystem::path& destination_path) {
    ipc_->extract(entry_path, destination_path);
  }
  void extract(const std::vector<EntryExtraction>& entries) {
    std::vector<std::filesystem::path> completed;
    try {
      for (const auto& entry : entries) {
        ipc_->extract(entry.entry_path, entry.destination_path);
        completed.push_back(entry.destination_path);
      }
    } catch (...) {
      for (auto it = completed.rbegin(); it != completed.rend(); ++it) {
        std::error_code ignored;
        std::filesystem::remove(*it, ignored);
      }
      throw;
    }
  }
 private:
  std::unique_ptr<ChildHost> host_;
  std::unique_ptr<IpcArchiveSession> ipc_;
};

ArchiveHostSession::ArchiveHostSession(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}
ArchiveHostSession::~ArchiveHostSession() = default;
void ArchiveHostSession::extract(const std::wstring_view entry_path,
                                 const std::filesystem::path& destination_path) {
  impl_->extract(entry_path, destination_path);
}
void ArchiveHostSession::extract(const std::vector<EntryExtraction>& entries) {
  impl_->extract(entries);
}

InteractiveHostSession LaunchInteractiveHostSession(
    const std::filesystem::path& host_path,
    const std::filesystem::path& library_path,
    const std::filesystem::path& archive_path,
    const DWORD timeout_milliseconds) {
  ValidateFile(host_path, "host path");
  ValidateFile(library_path, "7-Zip library path");
  ValidateFile(archive_path, "archive path");
  if (timeout_milliseconds == 0 || timeout_milliseconds > 300000) {
    throw std::invalid_argument("host timeout is outside the allowed range");
  }
  const ULONGLONG started = ::GetTickCount64();
  const std::wstring token = RandomToken();
  const std::uint64_t generation = RandomGeneration();
  auto host = std::make_unique<ChildHost>(host_path, library_path, token, nullptr);
  auto ipc = std::make_unique<IpcArchiveSession>(
      token, archive_path, generation,
      RemainingBudget(started, timeout_milliseconds));
  auto snapshot = ipc->list();
  auto session = std::shared_ptr<ArchiveHostSession>(new ArchiveHostSession(
      std::make_unique<ArchiveHostSession::Impl>(std::move(host), std::move(ipc))));
  return {std::move(snapshot), std::move(session)};
}

std::shared_ptr<const ShellSnapshot> LaunchHostAndLoadSnapshot(
    const std::filesystem::path& host_path,
    const std::filesystem::path& library_path,
    const std::filesystem::path& archive_path,
    const DWORD timeout_milliseconds,
    const bool interactive_listing) {
  ValidateFile(host_path, "host path");
  ValidateFile(library_path, "7-Zip library path");
  ValidateFile(archive_path, "archive path");
  if (timeout_milliseconds == 0 || timeout_milliseconds > 300000) {
    throw std::invalid_argument("host timeout is outside the allowed range");
  }
  const ULONGLONG started = ::GetTickCount64();
  const std::wstring token = RandomToken();
  const std::uint64_t generation = RandomGeneration();
  const ChildHost host(host_path, library_path, token, interactive_listing);
  auto snapshot = LoadSnapshotFromIpc(token, archive_path, generation,
                                      RemainingBudget(started, timeout_milliseconds));
  host.require_successful_exit(RemainingBudget(started, timeout_milliseconds));
  return snapshot;
}

void LaunchHostAndExtractEntry(
    const std::filesystem::path& host_path,
    const std::filesystem::path& library_path,
    const std::filesystem::path& archive_path,
    const std::wstring_view entry_path,
    const std::filesystem::path& destination_path,
    const DWORD timeout_milliseconds) {
  ValidateFile(host_path, "host path");
  ValidateFile(library_path, "7-Zip library path");
  ValidateFile(archive_path, "archive path");
  if (entry_path.empty()) {
    throw std::invalid_argument("entry path must not be empty");
  }
  if (destination_path.empty() || destination_path.is_relative() ||
      !std::filesystem::is_directory(destination_path.parent_path()) ||
      std::filesystem::exists(destination_path)) {
    throw std::invalid_argument("destination must be a new absolute file");
  }
  if (timeout_milliseconds == 0 || timeout_milliseconds > 300000) {
    throw std::invalid_argument("host timeout is outside the allowed range");
  }
  const ChildHost host(host_path, library_path, archive_path, entry_path,
                       destination_path);
  host.require_successful_exit(timeout_milliseconds);
}

void LaunchHostAndExtractEntries(
    const std::filesystem::path& host_path,
    const std::filesystem::path& library_path,
    const std::filesystem::path& archive_path,
    const std::vector<EntryExtraction>& entries,
    const DWORD timeout_milliseconds) {
  ValidateFile(host_path, "host path");
  ValidateFile(library_path, "7-Zip library path");
  ValidateFile(archive_path, "archive path");
  if (entries.size() < 2 || entries.size() > 256) {
    throw std::invalid_argument("batch extraction count is outside the limit");
  }
  for (const auto& entry : entries) {
    if (entry.entry_path.empty() || entry.destination_path.empty() ||
        entry.destination_path.is_relative() ||
        !std::filesystem::is_directory(
            entry.destination_path.parent_path()) ||
        std::filesystem::exists(entry.destination_path)) {
      throw std::invalid_argument("batch destination must be a new absolute file");
    }
  }
  if (timeout_milliseconds == 0 || timeout_milliseconds > 300000) {
    throw std::invalid_argument("host timeout is outside the allowed range");
  }
  const ChildHost host(host_path, library_path, archive_path, entries);
  host.require_successful_exit(timeout_milliseconds);
}

}  // namespace archivefolder::shell
