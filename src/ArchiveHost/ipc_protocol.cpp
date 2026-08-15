#include "ipc_protocol.h"

#include <Windows.h>
#include <sddl.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

namespace archivefolder::ipc {
namespace {

constexpr std::uint32_t kMagic = 0x50494641;  // "AFIP" in little endian.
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
  return std::system_error(static_cast<int>(::GetLastError()),
                           std::system_category(), operation);
}

class Handle final {
 public:
  explicit Handle(HANDLE value = INVALID_HANDLE_VALUE) : value_(value) {}
  ~Handle() {
    if (value_ != INVALID_HANDLE_VALUE) {
      ::CloseHandle(value_);
    }
  }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  [[nodiscard]] HANDLE get() const noexcept { return value_; }

 private:
  HANDLE value_;
};

class AtomicOutput final {
 public:
  explicit AtomicOutput(const std::filesystem::path& destination)
      : destination_(destination) {
    if (destination_.empty() || destination_.is_relative()) {
      throw std::invalid_argument("destination path must be absolute");
    }
    if (std::filesystem::exists(destination_)) {
      throw std::invalid_argument("destination already exists");
    }
    const auto parent = destination_.parent_path();
    if (!std::filesystem::is_directory(parent)) {
      throw std::invalid_argument("destination directory does not exist");
    }
    GUID guid{};
    if (FAILED(::CoCreateGuid(&guid))) {
      throw std::runtime_error("unable to create an IPC staging file name");
    }
    wchar_t text[40]{};
    if (::StringFromGUID2(guid, text, static_cast<int>(std::size(text))) == 0) {
      throw std::runtime_error("unable to format an IPC staging file name");
    }
    staging_ = parent / (L".archivefolder-ipc-" + std::wstring(text) + L".tmp");
    file_ = ::CreateFileW(staging_.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                          FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) throw WindowsError("CreateFileW");
  }

  ~AtomicOutput() {
    if (file_ != INVALID_HANDLE_VALUE) ::CloseHandle(file_);
    if (!committed_) {
      std::error_code ignored;
      std::filesystem::remove(staging_, ignored);
    }
  }

  void write(const std::vector<std::uint8_t>& bytes) {
    std::size_t position = 0;
    while (position < bytes.size()) {
      DWORD written = 0;
      const DWORD count = static_cast<DWORD>((std::min)(
          bytes.size() - position,
          static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
      if (!::WriteFile(file_, bytes.data() + position, count, &written, nullptr)) {
        throw WindowsError("WriteFile");
      }
      if (written == 0) throw std::runtime_error("output file accepted no data");
      position += written;
    }
  }

  void commit() {
    if (!::FlushFileBuffers(file_)) throw WindowsError("FlushFileBuffers");
    if (!::CloseHandle(file_)) throw WindowsError("CloseHandle");
    file_ = INVALID_HANDLE_VALUE;
    if (!::MoveFileExW(staging_.c_str(), destination_.c_str(), MOVEFILE_WRITE_THROUGH)) {
      throw WindowsError("MoveFileExW");
    }
    committed_ = true;
  }

 private:
  std::filesystem::path destination_;
  std::filesystem::path staging_;
  HANDLE file_ = INVALID_HANDLE_VALUE;
  bool committed_ = false;
};

class BytesWriter final {
 public:
  void u8(const std::uint8_t value) { data_.push_back(value); }
  void u16(const std::uint16_t value) {
    u8(static_cast<std::uint8_t>(value));
    u8(static_cast<std::uint8_t>(value >> 8));
  }
  void u32(const std::uint32_t value) {
    for (unsigned shift = 0; shift < 32; shift += 8) {
      u8(static_cast<std::uint8_t>(value >> shift));
    }
  }
  void u64(const std::uint64_t value) {
    for (unsigned shift = 0; shift < 64; shift += 8) {
      u8(static_cast<std::uint8_t>(value >> shift));
    }
  }
  void bytes(const std::vector<std::uint8_t>& value) {
    data_.insert(data_.end(), value.begin(), value.end());
  }
  void bytes(const std::span<const std::byte> value) {
    const auto* begin = reinterpret_cast<const std::uint8_t*>(value.data());
    data_.insert(data_.end(), begin, begin + value.size());
  }
  void string(const std::string_view value) {
    if (value.size() > std::numeric_limits<std::uint32_t>::max()) {
      throw std::length_error("IPC string is too large");
    }
    u32(static_cast<std::uint32_t>(value.size()));
    data_.insert(data_.end(), value.begin(), value.end());
  }
  [[nodiscard]] std::vector<std::uint8_t> take() { return std::move(data_); }

 private:
  std::vector<std::uint8_t> data_;
};

class BytesReader final {
 public:
  explicit BytesReader(const std::vector<std::uint8_t>& data) : data_(data) {}
  std::uint8_t u8() {
    require(1);
    return data_[position_++];
  }
  std::uint16_t u16() {
    const auto low = u8();
    return static_cast<std::uint16_t>(low | (static_cast<std::uint16_t>(u8()) << 8));
  }
  std::uint32_t u32() {
    std::uint32_t value = 0;
    for (unsigned shift = 0; shift < 32; shift += 8) {
      value |= static_cast<std::uint32_t>(u8()) << shift;
    }
    return value;
  }
  std::uint64_t u64() {
    std::uint64_t value = 0;
    for (unsigned shift = 0; shift < 64; shift += 8) {
      value |= static_cast<std::uint64_t>(u8()) << shift;
    }
    return value;
  }
  std::string string() {
    const std::uint32_t size = u32();
    require(size);
    const char* begin = reinterpret_cast<const char*>(data_.data() + position_);
    position_ += size;
    return {begin, size};
  }
  std::vector<std::uint8_t> blob(const std::uint32_t size) {
    require(size);
    const auto begin = data_.begin() + static_cast<std::ptrdiff_t>(position_);
    std::vector<std::uint8_t> output(begin, begin + size);
    position_ += size;
    return output;
  }
  void finish() const {
    if (position_ != data_.size()) {
      throw std::runtime_error("IPC payload contains trailing bytes");
    }
  }

 private:
  void require(const std::size_t count) const {
    if (count > data_.size() - position_) {
      throw std::runtime_error("IPC payload is truncated");
    }
  }
  const std::vector<std::uint8_t>& data_;
  std::size_t position_ = 0;
};

std::string Utf8(const std::wstring_view value) {
  if (value.empty()) {
    return {};
  }
  if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    throw std::length_error("UTF-16 string is too large");
  }
  const int size = ::WideCharToMultiByte(
      CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
      nullptr, 0, nullptr, nullptr);
  if (size <= 0) {
    throw WindowsError("WideCharToMultiByte");
  }
  std::string output(static_cast<std::size_t>(size), '\0');
  if (::WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                            static_cast<int>(value.size()), output.data(), size,
                            nullptr, nullptr) != size) {
    throw WindowsError("WideCharToMultiByte");
  }
  return output;
}

std::wstring Utf16(const std::string_view value) {
  if (value.empty()) {
    return {};
  }
  if (value.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
    throw std::length_error("UTF-8 string is too large");
  }
  const int size = ::MultiByteToWideChar(
      CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
      nullptr, 0);
  if (size <= 0) {
    throw WindowsError("MultiByteToWideChar");
  }
  std::wstring output(static_cast<std::size_t>(size), L'\0');
  if (::MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                            static_cast<int>(value.size()), output.data(), size) != size) {
    throw WindowsError("MultiByteToWideChar");
  }
  return output;
}

std::wstring PipePath(const std::wstring_view token) {
  if (token.empty() || token.size() > 128) {
    throw std::invalid_argument("IPC pipe token has an invalid length");
  }
  for (const wchar_t character : token) {
    const bool valid = (character >= L'a' && character <= L'z') ||
                       (character >= L'A' && character <= L'Z') ||
                       (character >= L'0' && character <= L'9') ||
                       character == L'-';
    if (!valid) {
      throw std::invalid_argument("IPC pipe token contains invalid characters");
    }
  }
  return L"\\\\.\\pipe\\ArchiveFolder." + std::wstring(token);
}

void WriteAll(const HANDLE pipe, const void* data, std::size_t size) {
  const auto* cursor = static_cast<const std::uint8_t*>(data);
  while (size != 0) {
    const DWORD chunk = static_cast<DWORD>(
        (std::min)(size, static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
    DWORD written = 0;
    if (!::WriteFile(pipe, cursor, chunk, &written, nullptr)) {
      throw WindowsError("WriteFile");
    }
    if (written == 0) {
      throw std::runtime_error("IPC pipe stopped accepting data");
    }
    cursor += written;
    size -= written;
  }
}

void ReadAll(const HANDLE pipe, void* data, std::size_t size) {
  auto* cursor = static_cast<std::uint8_t*>(data);
  while (size != 0) {
    const DWORD chunk = static_cast<DWORD>(
        (std::min)(size, static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
    DWORD read = 0;
    if (!::ReadFile(pipe, cursor, chunk, &read, nullptr)) {
      throw WindowsError("ReadFile");
    }
    if (read == 0) {
      throw std::runtime_error("IPC peer closed a partial frame");
    }
    cursor += read;
    size -= read;
  }
}

void SendFrame(const HANDLE pipe, const Frame& frame) {
  if (frame.payload.size() > kMaximumPayloadBytes) {
    throw std::length_error("IPC payload exceeds the protocol limit");
  }
  BytesWriter header;
  header.u32(kMagic);
  header.u16(kProtocolVersion);
  header.u16(static_cast<std::uint16_t>(frame.type));
  header.u64(frame.request_id);
  header.u32(static_cast<std::uint32_t>(frame.payload.size()));
  const auto bytes = header.take();
  WriteAll(pipe, bytes.data(), bytes.size());
  if (!frame.payload.empty()) {
    WriteAll(pipe, frame.payload.data(), frame.payload.size());
  }
}

Frame ReceiveFrame(const HANDLE pipe) {
  std::vector<std::uint8_t> header(kHeaderSize);
  ReadAll(pipe, header.data(), header.size());
  BytesReader reader(header);
  if (reader.u32() != kMagic) {
    throw std::runtime_error("IPC frame has an invalid magic value");
  }
  if (reader.u16() != kProtocolVersion) {
    throw std::runtime_error("IPC protocol version is unsupported");
  }
  Frame frame;
  frame.type = static_cast<MessageType>(reader.u16());
  frame.request_id = reader.u64();
  const std::uint32_t payload_size = reader.u32();
  reader.finish();
  if (payload_size > kMaximumPayloadBytes) {
    throw std::length_error("IPC payload exceeds the protocol limit");
  }
  frame.payload.resize(payload_size);
  if (payload_size != 0) {
    ReadAll(pipe, frame.payload.data(), frame.payload.size());
  }
  return frame;
}

std::vector<std::uint8_t> SerializeListing(const ArchiveListing& listing) {
  BytesWriter writer;
  writer.string(Utf8(listing.format));
  if (listing.entries.size() > std::numeric_limits<std::uint32_t>::max()) {
    throw std::length_error("archive contains too many entries for IPC v1");
  }
  writer.u32(static_cast<std::uint32_t>(listing.entries.size()));
  for (const auto& entry : listing.entries) {
    writer.string(Utf8(entry.path));
    std::uint8_t flags = entry.is_directory ? 1 : 0;
    flags |= entry.encrypted ? 2 : 0;
    flags |= entry.size.has_value() ? 4 : 0;
    flags |= entry.packed_size.has_value() ? 8 : 0;
    flags |= entry.modified_time.has_value() ? 16 : 0;
    writer.u8(flags);
    if (entry.size.has_value()) writer.u64(*entry.size);
    if (entry.packed_size.has_value()) writer.u64(*entry.packed_size);
    if (entry.modified_time.has_value()) {
      ULARGE_INTEGER time{};
      time.LowPart = entry.modified_time->dwLowDateTime;
      time.HighPart = entry.modified_time->dwHighDateTime;
      writer.u64(time.QuadPart);
    }
    writer.string(Utf8(entry.method));
  }
  auto output = writer.take();
  if (output.size() > kMaximumPayloadBytes) {
    throw std::length_error("archive listing exceeds the IPC v1 payload limit");
  }
  return output;
}

ArchiveListing DeserializeListing(const std::vector<std::uint8_t>& payload) {
  BytesReader reader(payload);
  ArchiveListing listing;
  listing.format = Utf16(reader.string());
  const std::uint32_t count = reader.u32();
  listing.entries.reserve(count);
  for (std::uint32_t index = 0; index < count; ++index) {
    ArchiveEntry entry;
    entry.path = Utf16(reader.string());
    const std::uint8_t flags = reader.u8();
    entry.is_directory = (flags & 1) != 0;
    entry.encrypted = (flags & 2) != 0;
    if ((flags & 4) != 0) entry.size = reader.u64();
    if ((flags & 8) != 0) entry.packed_size = reader.u64();
    if ((flags & 16) != 0) {
      ULARGE_INTEGER time{};
      time.QuadPart = reader.u64();
      entry.modified_time = FILETIME{time.LowPart, time.HighPart};
    }
    entry.method = Utf16(reader.string());
    listing.entries.push_back(std::move(entry));
  }
  reader.finish();
  return listing;
}

Handle ConnectClient(const std::wstring& path) {
  DWORD last_error = ERROR_FILE_NOT_FOUND;
  for (unsigned attempt = 0; attempt < 20; ++attempt) {
    HANDLE pipe = ::CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                                nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipe != INVALID_HANDLE_VALUE) {
      return Handle(pipe);
    }
    const DWORD error = ::GetLastError();
    last_error = error;
    if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PIPE_BUSY) {
      throw WindowsError("CreateFileW");
    }
    if (error == ERROR_PIPE_BUSY) {
      ::WaitNamedPipeW(path.c_str(), 250);
    } else {
      ::Sleep(50);
    }
  }
  throw std::system_error(static_cast<int>(last_error), std::system_category(),
                          "IPC server did not become available");
}

std::wstring CurrentUserPipeSddl() {
  HANDLE raw_token = nullptr;
  if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &raw_token)) {
    throw WindowsError("OpenProcessToken");
  }
  const Handle token(raw_token);
  DWORD required = 0;
  ::GetTokenInformation(token.get(), TokenUser, nullptr, 0, &required);
  if (::GetLastError() != ERROR_INSUFFICIENT_BUFFER || required == 0) {
    throw WindowsError("GetTokenInformation");
  }
  std::vector<std::uint8_t> buffer(required);
  if (!::GetTokenInformation(token.get(), TokenUser, buffer.data(), required,
                             &required)) {
    throw WindowsError("GetTokenInformation");
  }
  const auto* token_user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
  wchar_t* sid_text = nullptr;
  if (!::ConvertSidToStringSidW(token_user->User.Sid, &sid_text)) {
    throw WindowsError("ConvertSidToStringSidW");
  }
  const std::wstring sddl =
      L"D:P(A;;GA;;;SY)(A;;GA;;;" + std::wstring(sid_text) + L")";
  ::LocalFree(sid_text);
  return sddl;
}

}  // namespace

int Serve(const std::filesystem::path& library_path,
          const std::wstring_view pipe_token,
          const bool interactive_listing,
          const bool reusable) {
  const std::wstring pipe_path = PipePath(pipe_token);
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  const std::wstring sddl = CurrentUserPipeSddl();
  if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(
          sddl.c_str(), SDDL_REVISION_1, &descriptor,
          nullptr)) {
    throw WindowsError("ConvertStringSecurityDescriptorToSecurityDescriptorW");
  }
  SECURITY_ATTRIBUTES security{sizeof(security), descriptor, FALSE};
  const Handle pipe(::CreateNamedPipeW(
      pipe_path.c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE,
      PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
      1, 64U << 10, 64U << 10, 0, &security));
  ::LocalFree(descriptor);
  if (pipe.get() == INVALID_HANDLE_VALUE) {
    throw WindowsError("CreateNamedPipeW");
  }
  if (!::ConnectNamedPipe(pipe.get(), nullptr) &&
      ::GetLastError() != ERROR_PIPE_CONNECTED) {
    throw WindowsError("ConnectNamedPipe");
  }

  const Frame hello = ReceiveFrame(pipe.get());
  if (hello.type != MessageType::kHelloRequest || !hello.payload.empty()) {
    throw std::runtime_error("IPC session did not begin with a valid hello frame");
  }
  BytesWriter hello_payload;
  hello_payload.string("ArchiveFolder/1");
  SendFrame(pipe.get(), {MessageType::kHelloResponse, hello.request_id,
                         hello_payload.take()});

  SevenZipLibrary library(library_path, interactive_listing);
  for (;;) {
    Frame request;
    try {
      request = ReceiveFrame(pipe.get());
    } catch (const std::system_error& error) {
      if (reusable && (error.code().value() == ERROR_BROKEN_PIPE ||
                       error.code().value() == ERROR_NO_DATA)) {
        return 0;
      }
      throw;
    }
    try {
    if (request.type == MessageType::kListRequest) {
      BytesReader reader(request.payload);
      const std::filesystem::path archive_path(Utf16(reader.string()));
      reader.finish();
      SendFrame(pipe.get(), {MessageType::kListResponse, request.request_id,
                             SerializeListing(library.list(archive_path))});
    } else if (request.type == MessageType::kOpenEntryRequest) {
      BytesReader reader(request.payload);
      const std::filesystem::path archive_path(Utf16(reader.string()));
      const std::wstring entry_path = Utf16(reader.string());
      const std::uint64_t maximum_bytes = reader.u64();
      reader.finish();
      if (maximum_bytes == 0 || maximum_bytes > (1ULL << 30)) {
        throw std::invalid_argument("IPC stream byte limit is invalid");
      }
      BytesWriter start;
      start.u64(maximum_bytes);
      SendFrame(pipe.get(), {MessageType::kStreamStart, request.request_id,
                             start.take()});
      std::uint64_t offset = 0;
      library.stream_entry(
          archive_path, entry_path, maximum_bytes,
          [&](const std::span<const std::byte> data) {
            std::size_t position = 0;
            while (position < data.size()) {
              const std::size_t size =
                  (std::min)(data.size() - position, std::size_t{64U << 10});
              BytesWriter chunk;
              chunk.u64(offset);
              chunk.u32(static_cast<std::uint32_t>(size));
              chunk.bytes(data.subspan(position, size));
              SendFrame(pipe.get(), {MessageType::kDataChunk, request.request_id,
                                     chunk.take()});
              position += size;
              offset += size;
            }
          });
      BytesWriter end;
      end.u64(offset);
      SendFrame(pipe.get(), {MessageType::kEndOfStream, request.request_id,
                             end.take()});
    } else {
      throw std::runtime_error("IPC request type is unsupported");
    }
    } catch (const std::exception& error) {
      BytesWriter payload;
      payload.string(error.what());
      SendFrame(pipe.get(),
                {MessageType::kErrorResponse, request.request_id, payload.take()});
      return 1;
    }
    if (!reusable) break;
  }
  ::FlushFileBuffers(pipe.get());
  ::DisconnectNamedPipe(pipe.get());
  return 0;
}

int ServeOnce(const std::filesystem::path& library_path,
              const std::wstring_view pipe_token,
              const bool interactive_listing) {
  return Serve(library_path, pipe_token, interactive_listing, false);
}

int ServeSession(const std::filesystem::path& library_path,
                 const std::wstring_view pipe_token) {
  return Serve(library_path, pipe_token, true, true);
}

ArchiveListing RequestListing(const std::wstring_view pipe_token,
                              const std::filesystem::path& archive_path) {
  const Handle pipe = ConnectClient(PipePath(pipe_token));
  SendFrame(pipe.get(), {MessageType::kHelloRequest, 1, {}});
  const Frame hello = ReceiveFrame(pipe.get());
  if (hello.type != MessageType::kHelloResponse || hello.request_id != 1) {
    throw std::runtime_error("IPC server returned an invalid hello response");
  }
  BytesReader hello_reader(hello.payload);
  if (hello_reader.string() != "ArchiveFolder/1") {
    throw std::runtime_error("IPC server identity is unexpected");
  }
  hello_reader.finish();

  BytesWriter request;
  request.string(Utf8(archive_path.wstring()));
  SendFrame(pipe.get(), {MessageType::kListRequest, 2, request.take()});
  const Frame response = ReceiveFrame(pipe.get());
  if (response.request_id != 2) {
    throw std::runtime_error("IPC response request ID does not match");
  }
  if (response.type == MessageType::kErrorResponse) {
    BytesReader error(response.payload);
    const std::string message = error.string();
    error.finish();
    throw std::runtime_error("IPC server: " + message);
  }
  if (response.type != MessageType::kListResponse) {
    throw std::runtime_error("IPC server returned an unexpected response type");
  }
  return DeserializeListing(response.payload);
}

void RequestEntryToFile(const std::wstring_view pipe_token,
                        const std::filesystem::path& archive_path,
                        const std::wstring_view entry_path,
                        const std::filesystem::path& destination_path,
                        const std::uint64_t maximum_bytes) {
  if (maximum_bytes == 0 || maximum_bytes > (1ULL << 30)) {
    throw std::invalid_argument("IPC stream byte limit is invalid");
  }
  AtomicOutput output(destination_path);
  const Handle pipe = ConnectClient(PipePath(pipe_token));
  SendFrame(pipe.get(), {MessageType::kHelloRequest, 1, {}});
  const Frame hello = ReceiveFrame(pipe.get());
  if (hello.type != MessageType::kHelloResponse || hello.request_id != 1) {
    throw std::runtime_error("IPC server returned an invalid hello response");
  }
  BytesReader hello_reader(hello.payload);
  if (hello_reader.string() != "ArchiveFolder/1") {
    throw std::runtime_error("IPC server identity is unexpected");
  }
  hello_reader.finish();

  BytesWriter request;
  request.string(Utf8(archive_path.wstring()));
  request.string(Utf8(entry_path));
  request.u64(maximum_bytes);
  constexpr std::uint64_t request_id = 2;
  SendFrame(pipe.get(),
            {MessageType::kOpenEntryRequest, request_id, request.take()});

  Frame response = ReceiveFrame(pipe.get());
  if (response.request_id != request_id) {
    throw std::runtime_error("IPC stream response request ID does not match");
  }
  if (response.type == MessageType::kErrorResponse) {
    BytesReader error(response.payload);
    const std::string message = error.string();
    error.finish();
    throw std::runtime_error("IPC server: " + message);
  }
  if (response.type != MessageType::kStreamStart) {
    throw std::runtime_error("IPC server did not start the entry stream");
  }
  BytesReader start(response.payload);
  const std::uint64_t accepted_limit = start.u64();
  start.finish();
  if (accepted_limit == 0 || accepted_limit > maximum_bytes) {
    throw std::runtime_error("IPC server returned an invalid stream limit");
  }

  std::uint64_t total = 0;
  for (;;) {
    response = ReceiveFrame(pipe.get());
    if (response.request_id != request_id) {
      throw std::runtime_error("IPC stream response request ID does not match");
    }
    if (response.type == MessageType::kErrorResponse) {
      BytesReader error(response.payload);
      const std::string message = error.string();
      error.finish();
      throw std::runtime_error("IPC server: " + message);
    }
    if (response.type == MessageType::kDataChunk) {
      BytesReader chunk(response.payload);
      const std::uint64_t offset = chunk.u64();
      const std::uint32_t size = chunk.u32();
      if (offset != total || size > (64U << 10) ||
          size > accepted_limit - total) {
        throw std::runtime_error("IPC stream chunk violates sequencing limits");
      }
      auto bytes = chunk.blob(size);
      chunk.finish();
      output.write(bytes);
      total += size;
      continue;
    }
    if (response.type == MessageType::kEndOfStream) {
      BytesReader end(response.payload);
      const std::uint64_t reported_total = end.u64();
      end.finish();
      if (reported_total != total) {
        throw std::runtime_error("IPC stream ended with a mismatched byte count");
      }
      output.commit();
      return;
    }
    throw std::runtime_error("IPC server returned an unexpected stream frame");
  }
}

void RequestSessionExtractions(
    const std::wstring_view pipe_token,
    const std::filesystem::path& archive_path,
    const std::vector<SessionExtraction>& entries,
    const std::uint64_t maximum_bytes) {
  if (entries.empty() || entries.size() > 256 || maximum_bytes == 0 ||
      maximum_bytes > (1ULL << 30)) {
    throw std::invalid_argument("IPC session extraction limits are invalid");
  }
  const Handle pipe = ConnectClient(PipePath(pipe_token));
  SendFrame(pipe.get(), {MessageType::kHelloRequest, 1, {}});
  const Frame hello = ReceiveFrame(pipe.get());
  if (hello.type != MessageType::kHelloResponse || hello.request_id != 1) {
    throw std::runtime_error("IPC session returned an invalid hello response");
  }
  BytesReader hello_reader(hello.payload);
  if (hello_reader.string() != "ArchiveFolder/1") {
    throw std::runtime_error("IPC session identity is unexpected");
  }
  hello_reader.finish();

  BytesWriter list_request;
  list_request.string(Utf8(archive_path.wstring()));
  SendFrame(pipe.get(), {MessageType::kListRequest, 2, list_request.take()});
  Frame response = ReceiveFrame(pipe.get());
  if (response.request_id != 2 || response.type != MessageType::kListResponse) {
    throw std::runtime_error("IPC session listing failed");
  }
  static_cast<void>(DeserializeListing(response.payload));

  std::vector<std::filesystem::path> committed;
  try {
    for (std::size_t index = 0; index < entries.size(); ++index) {
      const auto& entry = entries[index];
      AtomicOutput output(entry.destination_path);
      BytesWriter request;
      request.string(Utf8(archive_path.wstring()));
      request.string(Utf8(entry.entry_path));
      request.u64(maximum_bytes);
      const std::uint64_t request_id = 3 + index;
      SendFrame(pipe.get(), {MessageType::kOpenEntryRequest, request_id,
                             request.take()});
      response = ReceiveFrame(pipe.get());
      if (response.request_id != request_id ||
          response.type != MessageType::kStreamStart) {
        throw std::runtime_error("IPC session did not start entry stream");
      }
      BytesReader start(response.payload);
      const std::uint64_t accepted_limit = start.u64();
      start.finish();
      if (accepted_limit == 0 || accepted_limit > maximum_bytes) {
        throw std::runtime_error("IPC session returned an invalid stream limit");
      }
      std::uint64_t total = 0;
      for (;;) {
        response = ReceiveFrame(pipe.get());
        if (response.request_id != request_id) {
          throw std::runtime_error("IPC session response ID does not match");
        }
        if (response.type == MessageType::kErrorResponse) {
          BytesReader error(response.payload);
          const std::string message = error.string();
          error.finish();
          throw std::runtime_error("IPC session: " + message);
        }
        if (response.type == MessageType::kDataChunk) {
          BytesReader chunk(response.payload);
          const std::uint64_t offset = chunk.u64();
          const std::uint32_t size = chunk.u32();
          if (offset != total || size > (64U << 10) ||
              size > accepted_limit - total) {
            throw std::runtime_error("IPC session stream sequence is invalid");
          }
          auto bytes = chunk.blob(size);
          chunk.finish();
          output.write(bytes);
          total += size;
          continue;
        }
        if (response.type == MessageType::kEndOfStream) {
          BytesReader end(response.payload);
          const std::uint64_t reported_total = end.u64();
          end.finish();
          if (reported_total != total) {
            throw std::runtime_error("IPC session byte total does not match");
          }
          output.commit();
          committed.push_back(entry.destination_path);
          break;
        }
        throw std::runtime_error("IPC session returned an unexpected frame");
      }
    }
  } catch (...) {
    for (const auto& path : committed) {
      std::error_code ignored;
      std::filesystem::remove(path, ignored);
    }
    throw;
  }
}

}  // namespace archivefolder::ipc
