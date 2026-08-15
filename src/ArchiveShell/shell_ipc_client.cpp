#include "shell_ipc_client.h"

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace archivefolder::shell {
namespace {

constexpr std::uint32_t kMagic = 0x50494641;  // "AFIP"
constexpr std::uint16_t kVersion = 1;
constexpr std::uint32_t kMaximumPayload = 8U << 20;
constexpr std::size_t kHeaderSize = 20;

enum class MessageType : std::uint16_t {
  kHelloRequest = 1,
  kListRequest = 2,
  kOpenEntryRequest = 3,
  kHelloResponse = 0x8001,
  kListResponse = 0x8002,
  kStreamStart = 0x8003,
  kDataChunk = 0x8004,
  kEndOfStream = 0x8005,
  kErrorResponse = 0xFFFF,
};

struct Frame final {
  MessageType type{};
  std::uint64_t request_id = 0;
  std::vector<std::uint8_t> payload;
};

std::system_error WindowsError(const char* operation) {
  return {static_cast<int>(::GetLastError()), std::system_category(), operation};
}

class Handle final {
 public:
  explicit Handle(const HANDLE value = INVALID_HANDLE_VALUE) : value_(value) {}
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

class Deadline final {
 public:
  explicit Deadline(const DWORD milliseconds)
      : expires_(::GetTickCount64() + milliseconds) {
    if (milliseconds == 0 || milliseconds > 300000) {
      throw std::invalid_argument("IPC timeout is outside the allowed range");
    }
  }
  [[nodiscard]] DWORD remaining() const {
    const ULONGLONG now = ::GetTickCount64();
    if (now >= expires_) throw std::runtime_error("IPC operation timed out");
    const ULONGLONG value = expires_ - now;
    return static_cast<DWORD>((std::min)(value,
        static_cast<ULONGLONG>(std::numeric_limits<DWORD>::max() - 1)));
  }

 private:
  ULONGLONG expires_;
};

class BytesWriter final {
 public:
  void u8(const std::uint8_t value) { bytes_.push_back(value); }
  void u16(const std::uint16_t value) {
    u8(static_cast<std::uint8_t>(value));
    u8(static_cast<std::uint8_t>(value >> 8));
  }
  void u32(const std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) u8(static_cast<std::uint8_t>(value >> shift));
  }
  void u64(const std::uint64_t value) {
    for (unsigned shift = 0; shift < 64; shift += 8) u8(static_cast<std::uint8_t>(value >> shift));
  }
  void string(const std::string_view value) {
    if (value.size() > std::numeric_limits<std::uint32_t>::max()) {
      throw std::length_error("IPC string is too large");
    }
    u32(static_cast<std::uint32_t>(value.size()));
    bytes_.insert(bytes_.end(), value.begin(), value.end());
  }
  [[nodiscard]] std::vector<std::uint8_t> take() { return std::move(bytes_); }

 private:
  std::vector<std::uint8_t> bytes_;
};

class BytesReader final {
 public:
  explicit BytesReader(const std::vector<std::uint8_t>& bytes) : bytes_(bytes) {}
  std::uint8_t u8() { require(1); return bytes_[position_++]; }
  std::uint16_t u16() {
    const std::uint16_t low = u8();
    return static_cast<std::uint16_t>(low | (static_cast<std::uint16_t>(u8()) << 8));
  }
  std::uint32_t u32() {
    std::uint32_t value = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) value |= static_cast<std::uint32_t>(u8()) << shift;
    return value;
  }
  std::uint64_t u64() {
    std::uint64_t value = 0;
    for (unsigned shift = 0; shift < 64; shift += 8) value |= static_cast<std::uint64_t>(u8()) << shift;
    return value;
  }
  std::string string() {
    const std::uint32_t size = u32();
    require(size);
    const char* start = reinterpret_cast<const char*>(bytes_.data() + position_);
    position_ += size;
    return {start, size};
  }
  void finish() const {
    if (position_ != bytes_.size()) throw std::runtime_error("IPC payload has trailing data");
  }

 private:
  void require(const std::size_t count) const {
    if (position_ > bytes_.size() || count > bytes_.size() - position_) {
      throw std::runtime_error("IPC payload is truncated");
    }
  }
  const std::vector<std::uint8_t>& bytes_;
  std::size_t position_ = 0;
};

std::string Utf8(const std::wstring_view value) {
  if (value.empty()) return {};
  if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    throw std::length_error("UTF-16 value is too large");
  }
  const int size = ::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS,
      value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
  if (size <= 0) throw WindowsError("WideCharToMultiByte");
  std::string output(static_cast<std::size_t>(size), '\0');
  if (::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
      static_cast<int>(value.size()), output.data(), size, nullptr, nullptr) != size) {
    throw WindowsError("WideCharToMultiByte");
  }
  return output;
}

std::wstring Utf16(const std::string_view value) {
  if (value.empty()) return {};
  if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    throw std::length_error("UTF-8 value is too large");
  }
  const int size = ::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
      value.data(), static_cast<int>(value.size()), nullptr, 0);
  if (size <= 0) throw WindowsError("MultiByteToWideChar");
  std::wstring output(static_cast<std::size_t>(size), L'\0');
  if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
      static_cast<int>(value.size()), output.data(), size) != size) {
    throw WindowsError("MultiByteToWideChar");
  }
  return output;
}

std::wstring PipePath(const std::wstring_view token) {
  if (token.empty() || token.size() > 128) throw std::invalid_argument("invalid IPC token length");
  for (const wchar_t ch : token) {
    const bool valid = (ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z') ||
                       (ch >= L'0' && ch <= L'9') || ch == L'-';
    if (!valid) throw std::invalid_argument("invalid IPC token character");
  }
  return L"\\\\.\\pipe\\ArchiveFolder." + std::wstring(token);
}

Handle Connect(const std::wstring& path, const Deadline& deadline) {
  DWORD last_error = ERROR_FILE_NOT_FOUND;
  for (;;) {
    HANDLE pipe = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                                nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (pipe != INVALID_HANDLE_VALUE) return Handle(pipe);
    last_error = ::GetLastError();
    if (last_error != ERROR_FILE_NOT_FOUND && last_error != ERROR_PIPE_BUSY) {
      throw WindowsError("CreateFileW");
    }
    const DWORD remaining = deadline.remaining();
    if (last_error == ERROR_PIPE_BUSY) {
      ::WaitNamedPipeW(path.c_str(), (std::min)(remaining, DWORD{50}));
    } else {
      ::Sleep((std::min)(remaining, DWORD{10}));
    }
  }
}

DWORD Transfer(const HANDLE pipe, void* data, const DWORD count, const bool write,
               const Deadline& deadline) {
  Handle event(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
  if (event.get() == nullptr) throw WindowsError("CreateEventW");
  OVERLAPPED operation{};
  operation.hEvent = event.get();
  DWORD transferred = 0;
  const BOOL started = write
      ? ::WriteFile(pipe, data, count, &transferred, &operation)
      : ::ReadFile(pipe, data, count, &transferred, &operation);
  if (!started) {
    const DWORD error = ::GetLastError();
    if (error != ERROR_IO_PENDING) throw WindowsError(write ? "WriteFile" : "ReadFile");
    if (::WaitForSingleObject(event.get(), deadline.remaining()) != WAIT_OBJECT_0) {
      ::CancelIoEx(pipe, &operation);
      ::WaitForSingleObject(event.get(), 1000);
      throw std::runtime_error("IPC operation timed out");
    }
    if (!::GetOverlappedResult(pipe, &operation, &transferred, FALSE)) {
      throw WindowsError("GetOverlappedResult");
    }
  }
  if (transferred == 0) throw std::runtime_error("IPC peer closed the connection");
  return transferred;
}

void WriteAll(const HANDLE pipe, const std::vector<std::uint8_t>& bytes,
              const Deadline& deadline) {
  std::size_t position = 0;
  while (position < bytes.size()) {
    const DWORD size = static_cast<DWORD>((std::min)(bytes.size() - position,
        static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
    position += Transfer(pipe, const_cast<std::uint8_t*>(bytes.data() + position),
                         size, true, deadline);
  }
}

void ReadAll(const HANDLE pipe, std::vector<std::uint8_t>& bytes,
             const Deadline& deadline) {
  std::size_t position = 0;
  while (position < bytes.size()) {
    const DWORD size = static_cast<DWORD>((std::min)(bytes.size() - position,
        static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
    position += Transfer(pipe, bytes.data() + position, size, false, deadline);
  }
}

void SendFrame(const HANDLE pipe, const MessageType type, const std::uint64_t request_id,
               std::vector<std::uint8_t> payload, const Deadline& deadline) {
  if (payload.size() > kMaximumPayload) throw std::length_error("IPC payload is too large");
  BytesWriter header;
  header.u32(kMagic); header.u16(kVersion); header.u16(static_cast<std::uint16_t>(type));
  header.u64(request_id); header.u32(static_cast<std::uint32_t>(payload.size()));
  WriteAll(pipe, header.take(), deadline);
  if (!payload.empty()) WriteAll(pipe, payload, deadline);
}

Frame ReceiveFrame(const HANDLE pipe, const Deadline& deadline) {
  std::vector<std::uint8_t> header(kHeaderSize);
  ReadAll(pipe, header, deadline);
  BytesReader reader(header);
  if (reader.u32() != kMagic || reader.u16() != kVersion) {
    throw std::runtime_error("IPC frame header is invalid");
  }
  Frame frame;
  frame.type = static_cast<MessageType>(reader.u16());
  frame.request_id = reader.u64();
  const std::uint32_t size = reader.u32();
  reader.finish();
  if (size > kMaximumPayload) throw std::length_error("IPC response is too large");
  frame.payload.resize(size);
  if (size != 0) ReadAll(pipe, frame.payload, deadline);
  return frame;
}

struct RemoteEntry final {
  std::wstring path;
  bool directory = false;
  std::optional<std::uint64_t> size;
  std::optional<std::uint64_t> packed_size;
  std::wstring method;
  std::optional<FILETIME> modified_time;
  bool encrypted = false;
};

std::vector<RemoteEntry> ParseListing(const std::vector<std::uint8_t>& payload) {
  BytesReader reader(payload);
  static_cast<void>(Utf16(reader.string()));  // Format chain.
  const std::uint32_t count = reader.u32();
  if (count > 1'000'000) throw std::length_error("IPC listing has too many entries");
  std::vector<RemoteEntry> entries;
  entries.reserve(count);
  for (std::uint32_t index = 0; index < count; ++index) {
    RemoteEntry entry;
    entry.path = Utf16(reader.string());
    const std::uint8_t flags = reader.u8();
    if ((flags & ~std::uint8_t{31}) != 0) throw std::runtime_error("IPC entry flags are invalid");
    entry.directory = (flags & 1) != 0;
    entry.encrypted = (flags & 2) != 0;
    if ((flags & 4) != 0) entry.size = reader.u64();
    if ((flags & 8) != 0) entry.packed_size = reader.u64();
    if ((flags & 16) != 0) {
      ULARGE_INTEGER time{};
      time.QuadPart = reader.u64();
      entry.modified_time = FILETIME{time.LowPart, time.HighPart};
    }
    entry.method = Utf16(reader.string());
    entries.push_back(std::move(entry));
  }
  reader.finish();
  return entries;
}

struct OrdinalLess final {
  bool operator()(const std::wstring& left, const std::wstring& right) const {
    const int result = ::CompareStringOrdinal(left.data(), static_cast<int>(left.size()),
        right.data(), static_cast<int>(right.size()), TRUE);
    if (result == CSTR_LESS_THAN) return true;
    if (result == CSTR_GREATER_THAN) return false;
    return false;
  }
};

std::vector<std::wstring> PathParts(std::wstring path, const bool directory) {
  if (path.empty() || path.size() > 32767) throw std::invalid_argument("archive item path is invalid");
  std::replace(path.begin(), path.end(), L'/', L'\\');
  while (directory && !path.empty() && path.back() == L'\\') path.pop_back();
  if (path.empty() || path.front() == L'\\') throw std::invalid_argument("archive item path is absolute or empty");
  std::vector<std::wstring> parts;
  std::size_t start = 0;
  while (start <= path.size()) {
    const std::size_t end = path.find(L'\\', start);
    const std::wstring part = path.substr(start, end == std::wstring::npos ? end : end - start);
    if (part.empty()) throw std::invalid_argument("archive item path contains an empty component");
    if (part != L"." || !parts.empty()) {
      if (part == L"." || part == L".." || part.size() > 255 ||
          part.find(L'\0') != std::wstring::npos) {
        throw std::invalid_argument("archive item path component is invalid");
      }
      parts.push_back(part);
    }
    if (end == std::wstring::npos) break;
    start = end + 1;
  }
  if (parts.empty() && !directory) throw std::invalid_argument("archive file has no name");
  return parts;
}

std::shared_ptr<const ShellSnapshot> BuildSnapshot(std::vector<RemoteEntry> remote,
                                                   const std::uint64_t generation) {
  struct Node final { std::size_t index; bool explicit_entry; };
  std::vector<ShellItem> items;
  std::map<std::wstring, Node, OrdinalLess> nodes;
  std::uint64_t next_id = 1;
  for (auto& source : remote) {
    const auto parts = PathParts(source.path, source.directory);
    if (parts.empty()) continue;  // A root directory marker such as ".".
    std::uint64_t parent_id = 0;
    std::wstring full;
    for (std::size_t part_index = 0; part_index < parts.size(); ++part_index) {
      if (!full.empty()) full += L'\\';
      full += parts[part_index];
      const bool last = part_index + 1 == parts.size();
      const bool is_directory = !last || source.directory;
      auto found = nodes.find(full);
      if (found == nodes.end()) {
        ShellItem item{next_id++, parent_id, parts[part_index], is_directory,
                       std::nullopt, std::nullopt, L""};
        if (last && !is_directory) {
          item.size = source.size;
          item.packed_size = source.packed_size;
          item.method = std::move(source.method);
          item.encrypted = source.encrypted;
        }
        if (last) item.modified_time = source.modified_time;
        items.push_back(std::move(item));
        found = nodes.emplace(full, Node{items.size() - 1, last}).first;
      } else {
        ShellItem& existing = items[found->second.index];
        if (existing.parent_id != parent_id || existing.is_directory != is_directory) {
          throw std::invalid_argument("archive listing has conflicting paths");
        }
        if (last && found->second.explicit_entry) {
          throw std::invalid_argument("archive listing has duplicate paths");
        }
        if (last) {
          found->second.explicit_entry = true;
          existing.modified_time = source.modified_time;
        }
      }
      parent_id = items[found->second.index].id;
    }
  }
  return std::make_shared<const ShellSnapshot>(std::move(items), generation);
}

}  // namespace

class IpcArchiveSession::Impl final {
 public:
  Impl(std::wstring token, std::filesystem::path archive_path,
       const std::uint64_t generation, const DWORD timeout)
      : archive_path_(std::move(archive_path)), generation_(generation),
        timeout_(timeout), pipe_(Connect(PipePath(token), Deadline(timeout))) {
    if (archive_path_.empty() || archive_path_.is_relative()) {
      throw std::invalid_argument("archive path must be absolute");
    }
    Deadline deadline(timeout_);
    SendFrame(pipe_.get(), MessageType::kHelloRequest, next_request_id_++, {}, deadline);
    const Frame hello = ReceiveFrame(pipe_.get(), deadline);
    if (hello.type != MessageType::kHelloResponse || hello.request_id != 1) {
      throw std::runtime_error("IPC hello response is invalid");
    }
    BytesReader reader(hello.payload);
    if (reader.string() != "ArchiveFolder/1") {
      throw std::runtime_error("IPC server identity is invalid");
    }
    reader.finish();
  }

  std::shared_ptr<const ShellSnapshot> list() {
    std::scoped_lock lock(mutex_);
    Deadline deadline(timeout_);
    BytesWriter request;
    request.string(Utf8(archive_path_.wstring()));
    const auto id = next_request_id_++;
    SendFrame(pipe_.get(), MessageType::kListRequest, id, request.take(), deadline);
    const Frame response = ReceiveFrame(pipe_.get(), deadline);
    CheckResponse(response, id);
    if (response.type != MessageType::kListResponse) {
      throw std::runtime_error("IPC response type is invalid");
    }
    return BuildSnapshot(ParseListing(response.payload), generation_);
  }

  void extract(const std::wstring_view entry_path,
               const std::filesystem::path& destination_path) {
    if (entry_path.empty() || destination_path.empty() || destination_path.is_relative() ||
        !std::filesystem::is_directory(destination_path.parent_path()) ||
        std::filesystem::exists(destination_path)) {
      throw std::invalid_argument("session extraction destination is invalid");
    }
    std::scoped_lock lock(mutex_);
    const auto temporary = destination_path.wstring() + L".archivefolder-part-" +
        std::to_wstring(::GetCurrentProcessId()) + L"-" +
        std::to_wstring(next_request_id_);
    Handle output(::CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
                               CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr));
    if (output.get() == INVALID_HANDLE_VALUE) throw WindowsError("CreateFileW");
    bool committed = false;
    try {
      Deadline deadline(timeout_);
      BytesWriter request;
      request.string(Utf8(archive_path_.wstring()));
      request.string(Utf8(entry_path));
      request.u64(1ULL << 30);
      const auto id = next_request_id_++;
      SendFrame(pipe_.get(), MessageType::kOpenEntryRequest, id, request.take(), deadline);
      Frame response = ReceiveFrame(pipe_.get(), deadline);
      CheckResponse(response, id);
      if (response.type != MessageType::kStreamStart) {
        throw std::runtime_error("IPC stream start is invalid");
      }
      BytesReader start(response.payload);
      const std::uint64_t accepted_limit = start.u64();
      start.finish();
      if (accepted_limit == 0 || accepted_limit > (1ULL << 30)) {
        throw std::runtime_error("IPC stream limit is invalid");
      }
      std::uint64_t received = 0;
      for (;;) {
        response = ReceiveFrame(pipe_.get(), deadline);
        CheckResponse(response, id);
        if (response.type == MessageType::kDataChunk) {
          BytesReader chunk(response.payload);
          const std::uint64_t offset = chunk.u64();
          const std::uint32_t size = chunk.u32();
          if (offset != received || size > (64U << 10) ||
              response.payload.size() != 12ULL + size ||
              received > accepted_limit ||
              size > accepted_limit - received) {
            throw std::runtime_error("IPC stream chunk violates sequencing limits");
          }
          DWORD written = 0;
          if (size != 0 &&
              (!::WriteFile(output.get(), response.payload.data() + 12,
                            size, &written, nullptr) || written != size)) {
            throw WindowsError("WriteFile");
          }
          received += size;
          continue;
        }
        if (response.type != MessageType::kEndOfStream) {
          throw std::runtime_error("IPC stream response is invalid");
        }
        BytesReader end(response.payload);
        if (end.u64() != received) throw std::runtime_error("IPC stream size mismatch");
        end.finish();
        break;
      }
      output = Handle();
      if (!::MoveFileExW(temporary.c_str(), destination_path.c_str(), MOVEFILE_WRITE_THROUGH)) {
        throw WindowsError("MoveFileExW");
      }
      committed = true;
    } catch (...) {
      output = Handle();
      ::DeleteFileW(temporary.c_str());
      throw;
    }
    static_cast<void>(committed);
  }

 private:
  static void CheckResponse(const Frame& response, const std::uint64_t id) {
    if (response.request_id != id) throw std::runtime_error("IPC request ID is invalid");
    if (response.type == MessageType::kErrorResponse) {
      BytesReader error(response.payload);
      const std::string message = error.string();
      error.finish();
      throw std::runtime_error("IPC server: " + message);
    }
  }

  std::filesystem::path archive_path_;
  std::uint64_t generation_;
  DWORD timeout_;
  Handle pipe_;
  std::uint64_t next_request_id_ = 1;
  std::mutex mutex_;
};

IpcArchiveSession::IpcArchiveSession(std::wstring pipe_token,
                                     std::filesystem::path archive_path,
                                     const std::uint64_t generation,
                                     const DWORD timeout_milliseconds)
    : impl_(std::make_unique<Impl>(std::move(pipe_token), std::move(archive_path),
                                  generation, timeout_milliseconds)) {}
IpcArchiveSession::~IpcArchiveSession() = default;
std::shared_ptr<const ShellSnapshot> IpcArchiveSession::list() { return impl_->list(); }
void IpcArchiveSession::extract(const std::wstring_view entry_path,
                                const std::filesystem::path& destination_path) {
  impl_->extract(entry_path, destination_path);
}

std::shared_ptr<const ShellSnapshot> LoadSnapshotFromIpc(
    const std::wstring_view pipe_token, const std::filesystem::path& archive_path,
    const std::uint64_t generation, const DWORD timeout_milliseconds) {
  if (archive_path.empty() || archive_path.is_relative()) {
    throw std::invalid_argument("archive path must be absolute");
  }
  const Deadline deadline(timeout_milliseconds);
  const Handle pipe = Connect(PipePath(pipe_token), deadline);
  SendFrame(pipe.get(), MessageType::kHelloRequest, 1, {}, deadline);
  const Frame hello = ReceiveFrame(pipe.get(), deadline);
  if (hello.type != MessageType::kHelloResponse || hello.request_id != 1) {
    throw std::runtime_error("IPC hello response is invalid");
  }
  BytesReader hello_reader(hello.payload);
  if (hello_reader.string() != "ArchiveFolder/1") throw std::runtime_error("IPC server identity is invalid");
  hello_reader.finish();
  BytesWriter request;
  request.string(Utf8(archive_path.wstring()));
  SendFrame(pipe.get(), MessageType::kListRequest, 2, request.take(), deadline);
  const Frame response = ReceiveFrame(pipe.get(), deadline);
  if (response.request_id != 2) throw std::runtime_error("IPC request ID is invalid");
  if (response.type == MessageType::kErrorResponse) {
    BytesReader error(response.payload);
    const std::string message = error.string();
    error.finish();
    throw std::runtime_error("IPC server: " + message);
  }
  if (response.type != MessageType::kListResponse) throw std::runtime_error("IPC response type is invalid");
  return BuildSnapshot(ParseListing(response.payload), generation);
}

}  // namespace archivefolder::shell
