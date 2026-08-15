#include "seven_zip_library.h"
#include "seven_zip_api.h"

#include <comdef.h>
#include <brotli/decode.h>
#include <wincred.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <cwctype>
#include <fstream>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <system_error>

namespace archivefolder {
namespace {

using HandlerPropertyGetter = HRESULT(WINAPI*)(
    std::uint32_t, PROPID, PROPVARIANT*);
using PasswordProvider = std::function<std::optional<std::wstring>()>;

enum HandlerProperty : PROPID {
  kName = 0,
  kClassId,
  kExtension,
  kAdditionalExtension,
  kUpdate,
  kKeepName,
  kSignature,
  kMultiSignature,
  kSignatureOffset,
  kAlternativeStreams,
  kNtSecurity,
  kFlags,
};

std::runtime_error WindowsError(const char* operation);

class FileInStream;

class ArchiveOpenCallback final : public sevenzip::IArchiveOpenCallback,
                                  public sevenzip::ICryptoGetTextPassword,
                                  public sevenzip::IArchiveOpenVolumeCallback {
 public:
  ArchiveOpenCallback(const PasswordProvider& password_provider,
                      std::filesystem::path archive_path)
      : password_provider_(password_provider),
        archive_path_(std::move(archive_path)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == sevenzip::IID_IArchiveOpenCallback) {
      *object = static_cast<sevenzip::IArchiveOpenCallback*>(this);
    } else if (iid == sevenzip::IID_ICryptoGetTextPassword) {
      *object = static_cast<sevenzip::ICryptoGetTextPassword*>(this);
    } else if (iid == sevenzip::IID_IArchiveOpenVolumeCallback) {
      *object = static_cast<sevenzip::IArchiveOpenVolumeCallback*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  HRESULT STDMETHODCALLTYPE SetTotal(const std::uint64_t*,
                                     const std::uint64_t*) override {
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetCompleted(const std::uint64_t*,
                                         const std::uint64_t*) override {
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE CryptoGetTextPassword(BSTR* password) override {
    if (password == nullptr) return E_POINTER;
    *password = nullptr;
    const auto value = password_provider_();
    if (!value.has_value()) return E_ABORT;
    *password = ::SysAllocStringLen(value->data(),
                                    static_cast<UINT>(value->size()));
    return *password == nullptr ? E_OUTOFMEMORY : S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetProperty(PROPID property,
                                         PROPVARIANT* value) override;
  HRESULT STDMETHODCALLTYPE GetStream(const wchar_t* name,
                                       sevenzip::IInStream** stream) override;

 private:
  std::atomic<ULONG> references_{1};
  const PasswordProvider& password_provider_;
  std::filesystem::path archive_path_;
  std::set<std::wstring> opened_volumes_;
  std::uint64_t opened_volume_bytes_ = 0;
};

class FileInStream final : public sevenzip::IInStream {
 public:
  explicit FileInStream(const std::filesystem::path& path) {
    file_ = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) {
      throw WindowsError("CreateFileW");
    }
  }

  ~FileInStream() {
    if (file_ != INVALID_HANDLE_VALUE) {
      ::CloseHandle(file_);
    }
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) {
      return E_POINTER;
    }
    *object = nullptr;
    if (iid == IID_IUnknown || iid == sevenzip::IID_ISequentialInStream ||
        iid == sevenzip::IID_IInStream) {
      *object = static_cast<sevenzip::IInStream*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }

  ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }

  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) {
      delete this;
    }
    return remaining;
  }

  HRESULT STDMETHODCALLTYPE Read(void* data, const std::uint32_t size,
                                 std::uint32_t* processed_size) override {
    if (processed_size == nullptr) {
      return E_POINTER;
    }
    *processed_size = 0;
    DWORD read = 0;
    if (!::ReadFile(file_, data, size, &read, nullptr)) {
      return HRESULT_FROM_WIN32(::GetLastError());
    }
    *processed_size = read;
    return S_OK;
  }

  HRESULT STDMETHODCALLTYPE Seek(const std::int64_t offset,
                                 const std::uint32_t seek_origin,
                                 std::uint64_t* new_position) override {
    LARGE_INTEGER distance{};
    distance.QuadPart = offset;
    LARGE_INTEGER result{};
    if (!::SetFilePointerEx(file_, distance, &result, seek_origin)) {
      return HRESULT_FROM_WIN32(::GetLastError());
    }
    if (new_position != nullptr) {
      *new_position = static_cast<std::uint64_t>(result.QuadPart);
    }
    return S_OK;
  }

 private:
  std::atomic<ULONG> references_{1};
  HANDLE file_ = INVALID_HANDLE_VALUE;
};

HRESULT ArchiveOpenCallback::GetProperty(const PROPID property,
                                         PROPVARIANT* value) {
  if (value == nullptr) return E_POINTER;
  ::PropVariantInit(value);
  if (property != 0) return S_OK;  // kpidName
  const std::wstring name = archive_path_.filename().wstring();
  value->bstrVal = ::SysAllocStringLen(name.data(), static_cast<UINT>(name.size()));
  if (value->bstrVal == nullptr) return E_OUTOFMEMORY;
  value->vt = VT_BSTR;
  return S_OK;
}

HRESULT ArchiveOpenCallback::GetStream(const wchar_t* name,
                                       sevenzip::IInStream** stream) {
  if (stream == nullptr) return E_POINTER;
  *stream = nullptr;
  if (name == nullptr || *name == L'\0') return S_FALSE;
  try {
    const std::filesystem::path requested(name);
    if (requested.is_absolute() || requested.has_parent_path() ||
        requested.filename() != requested) {
      return E_ACCESSDENIED;
    }
    const std::wstring key = requested.native();
    const std::filesystem::path candidate = archive_path_.parent_path() / requested;
    if (!std::filesystem::is_regular_file(candidate)) return S_FALSE;
    const std::uint64_t size = std::filesystem::file_size(candidate);
    constexpr std::size_t kMaximumVolumes = 256;
    constexpr std::uint64_t kMaximumVolumeBytes = 1ULL << 30;
    if (!opened_volumes_.contains(key)) {
      if (opened_volumes_.size() >= kMaximumVolumes ||
          size > kMaximumVolumeBytes - opened_volume_bytes_) {
        return E_ABORT;
      }
      opened_volumes_.insert(key);
      opened_volume_bytes_ += size;
    }
    auto* input = new (std::nothrow) FileInStream(candidate);
    if (input == nullptr) return E_OUTOFMEMORY;
    *stream = input;
    return S_OK;
  } catch (const std::bad_alloc&) {
    return E_OUTOFMEMORY;
  } catch (...) {
    return S_FALSE;
  }
}

class FileOutStream final : public sevenzip::ISequentialOutStream {
 public:
  FileOutStream(const std::filesystem::path& path, const DWORD creation_disposition,
                const std::uint64_t maximum_bytes)
      : maximum_bytes_(maximum_bytes) {
    file_ = ::CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, creation_disposition,
                          FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) {
      throw WindowsError("CreateFileW");
    }
  }

  ~FileOutStream() {
    if (file_ != INVALID_HANDLE_VALUE) {
      ::CloseHandle(file_);
    }
  }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) {
      return E_POINTER;
    }
    *object = nullptr;
    if (iid == IID_IUnknown || iid == sevenzip::IID_ISequentialOutStream) {
      *object = static_cast<sevenzip::ISequentialOutStream*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }

  ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) {
      delete this;
    }
    return remaining;
  }

  HRESULT STDMETHODCALLTYPE Write(const void* data, const std::uint32_t size,
                                  std::uint32_t* processed_size) override {
    if (processed_size == nullptr) {
      return E_POINTER;
    }
    *processed_size = 0;
    if (size > maximum_bytes_ - bytes_written_) {
      return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }
    DWORD written = 0;
    if (!::WriteFile(file_, data, size, &written, nullptr)) {
      return HRESULT_FROM_WIN32(::GetLastError());
    }
    *processed_size = written;
    bytes_written_ += written;
    return written == size ? S_OK : STG_E_MEDIUMFULL;
  }

 private:
  std::atomic<ULONG> references_{1};
  HANDLE file_ = INVALID_HANDLE_VALUE;
  std::uint64_t bytes_written_ = 0;
  std::uint64_t maximum_bytes_;
};

class ExtractCallback final : public sevenzip::IArchiveExtractCallback,
                              public sevenzip::ICryptoGetTextPassword {
 public:
  ExtractCallback(std::filesystem::path output_path, const DWORD creation_disposition,
                  const std::uint64_t maximum_bytes,
                  const PasswordProvider& password_provider)
      : output_path_(std::move(output_path)),
        creation_disposition_(creation_disposition),
        maximum_bytes_(maximum_bytes),
        password_provider_(password_provider) {}

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) {
      return E_POINTER;
    }
    *object = nullptr;
    if (iid == IID_IUnknown || iid == sevenzip::IID_IProgress ||
        iid == sevenzip::IID_IArchiveExtractCallback) {
      *object = static_cast<sevenzip::IArchiveExtractCallback*>(this);
    } else if (iid == sevenzip::IID_ICryptoGetTextPassword) {
      *object = static_cast<sevenzip::ICryptoGetTextPassword*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }

  ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) {
      delete this;
    }
    return remaining;
  }
  HRESULT STDMETHODCALLTYPE SetTotal(std::uint64_t) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE SetCompleted(const std::uint64_t*) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE GetStream(std::uint32_t,
                                      sevenzip::ISequentialOutStream** stream,
                                      const std::int32_t ask_mode) override {
    if (stream == nullptr) {
      return E_POINTER;
    }
    *stream = nullptr;
    if (ask_mode == 0) {
      try {
        *stream = new FileOutStream(output_path_, creation_disposition_, maximum_bytes_);
      } catch (const std::system_error& error) {
        return HRESULT_FROM_WIN32(static_cast<DWORD>(error.code().value()));
      } catch (...) {
        return E_FAIL;
      }
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE PrepareOperation(std::int32_t) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE SetOperationResult(const std::int32_t result) override {
    operation_result_ = result;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE CryptoGetTextPassword(BSTR* password) override {
    if (password == nullptr) return E_POINTER;
    *password = nullptr;
    const auto value = password_provider_();
    if (!value.has_value()) return E_ABORT;
    *password = ::SysAllocStringLen(value->data(),
                                    static_cast<UINT>(value->size()));
    return *password == nullptr ? E_OUTOFMEMORY : S_OK;
  }
  [[nodiscard]] std::int32_t operation_result() const noexcept {
    return operation_result_;
  }

 private:
  std::atomic<ULONG> references_{1};
  std::filesystem::path output_path_;
  DWORD creation_disposition_;
  std::uint64_t maximum_bytes_;
  const PasswordProvider& password_provider_;
  std::int32_t operation_result_ = -1;
};

class CallbackOutStream final : public sevenzip::ISequentialOutStream {
 public:
  CallbackOutStream(const EntryChunkCallback& callback,
                    const std::uint64_t maximum_bytes,
                    std::exception_ptr& callback_error)
      : callback_(callback),
        maximum_bytes_(maximum_bytes),
        callback_error_(callback_error) {}

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == sevenzip::IID_ISequentialOutStream) {
      *object = static_cast<sevenzip::ISequentialOutStream*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  HRESULT STDMETHODCALLTYPE Write(const void* data, const std::uint32_t size,
                                  std::uint32_t* processed_size) override {
    if (processed_size == nullptr) return E_POINTER;
    *processed_size = 0;
    if (size > maximum_bytes_ - bytes_written_) {
      return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }
    try {
      callback_(std::span(static_cast<const std::byte*>(data), size));
      bytes_written_ += size;
      *processed_size = size;
      return S_OK;
    } catch (...) {
      callback_error_ = std::current_exception();
      return E_ABORT;
    }
  }

 private:
  std::atomic<ULONG> references_{1};
  const EntryChunkCallback& callback_;
  std::uint64_t maximum_bytes_;
  std::uint64_t bytes_written_ = 0;
  std::exception_ptr& callback_error_;
};

class StreamingExtractCallback final : public sevenzip::IArchiveExtractCallback,
                                       public sevenzip::ICryptoGetTextPassword {
 public:
  StreamingExtractCallback(const EntryChunkCallback& callback,
                           const std::uint64_t maximum_bytes,
                           const PasswordProvider& password_provider)
      : callback_(callback), maximum_bytes_(maximum_bytes),
        password_provider_(password_provider) {}

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
    if (object == nullptr) return E_POINTER;
    *object = nullptr;
    if (iid == IID_IUnknown || iid == sevenzip::IID_IProgress ||
        iid == sevenzip::IID_IArchiveExtractCallback) {
      *object = static_cast<sevenzip::IArchiveExtractCallback*>(this);
    } else if (iid == sevenzip::IID_ICryptoGetTextPassword) {
      *object = static_cast<sevenzip::ICryptoGetTextPassword*>(this);
    } else {
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
  ULONG STDMETHODCALLTYPE Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }
  HRESULT STDMETHODCALLTYPE SetTotal(std::uint64_t) override { return S_OK; }
  HRESULT STDMETHODCALLTYPE SetCompleted(const std::uint64_t*) override {
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetStream(std::uint32_t,
                                      sevenzip::ISequentialOutStream** stream,
                                      const std::int32_t ask_mode) override {
    if (stream == nullptr) return E_POINTER;
    *stream = nullptr;
    if (ask_mode == 0) {
      *stream = new (std::nothrow)
          CallbackOutStream(callback_, maximum_bytes_, callback_error_);
      if (*stream == nullptr) return E_OUTOFMEMORY;
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE PrepareOperation(std::int32_t) override {
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE SetOperationResult(const std::int32_t result) override {
    operation_result_ = result;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE CryptoGetTextPassword(BSTR* password) override {
    if (password == nullptr) return E_POINTER;
    *password = nullptr;
    const auto value = password_provider_();
    if (!value.has_value()) return E_ABORT;
    *password = ::SysAllocStringLen(value->data(),
                                    static_cast<UINT>(value->size()));
    return *password == nullptr ? E_OUTOFMEMORY : S_OK;
  }
  [[nodiscard]] std::int32_t operation_result() const noexcept {
    return operation_result_;
  }
  [[nodiscard]] const std::exception_ptr& callback_error() const noexcept {
    return callback_error_;
  }

 private:
  std::atomic<ULONG> references_{1};
  const EntryChunkCallback& callback_;
  std::uint64_t maximum_bytes_;
  const PasswordProvider& password_provider_;
  std::int32_t operation_result_ = -1;
  std::exception_ptr callback_error_;
};

class TemporaryFile final {
 public:
  TemporaryFile() {
    wchar_t directory[MAX_PATH + 1]{};
    if (::GetTempPathW(MAX_PATH, directory) == 0 ||
        ::GetTempFileNameW(directory, L"AFO", 0, path_.data()) == 0) {
      throw WindowsError("GetTempFileNameW");
    }
  }
  ~TemporaryFile() {
    std::error_code ignored;
    std::filesystem::remove(path_.data(), ignored);
  }
  [[nodiscard]] std::filesystem::path path() const { return path_.data(); }

 private:
  std::array<wchar_t, MAX_PATH + 1> path_{};
};

bool IsFirstSplitVolume(const std::filesystem::path& path) {
  std::wstring name = path.filename().wstring();
  std::transform(name.begin(), name.end(), name.begin(),
                 [](const wchar_t value) { return std::towlower(value); });
  return name.ends_with(L".7z.001") || name.ends_with(L".zip.001");
}

void ConcatenateSplitVolumes(const std::filesystem::path& first,
                             const std::filesystem::path& destination) {
  std::ofstream output(destination, std::ios::binary | std::ios::trunc);
  if (!output) throw std::runtime_error("unable to create volume staging file");
  std::array<char, 64 * 1024> buffer{};
  std::uint64_t total = 0;
  constexpr std::uint32_t kMaximumVolumes = 256;
  constexpr std::uint64_t kMaximumBytes = 1ULL << 30;
  std::wstring base = first.wstring();
  base.resize(base.size() - 3);
  std::uint32_t volume_count = 0;
  for (std::uint32_t number = 1; number <= kMaximumVolumes; ++number) {
    wchar_t suffix[4]{};
    swprintf_s(suffix, L"%03u", number);
    const std::filesystem::path volume(base + suffix);
    if (!std::filesystem::is_regular_file(volume)) break;
    ++volume_count;
    std::ifstream input(volume, std::ios::binary);
    if (!input) throw std::runtime_error("unable to open archive volume");
    while (input) {
      input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
      const std::size_t read = static_cast<std::size_t>(input.gcount());
      if (total > kMaximumBytes || read > kMaximumBytes - total) {
        throw std::runtime_error("archive volumes exceed the configured byte limit");
      }
      output.write(buffer.data(), static_cast<std::streamsize>(read));
      if (!output) throw std::runtime_error("unable to stage archive volumes");
      total += read;
    }
    if (input.bad()) throw std::runtime_error("unable to read archive volume");
  }
  if (volume_count == 0) throw std::runtime_error("first archive volume is missing");
  output.flush();
  if (!output) throw std::runtime_error("unable to flush archive volumes");
  output.close();

  // Handlers can enumerate names from a valid prefix, so opening alone is
  // insufficient to prove that the final volume is present.
  std::ifstream staged(destination, std::ios::binary);
  std::array<std::uint8_t, 32> header{};
  staged.read(reinterpret_cast<char*>(header.data()),
              static_cast<std::streamsize>(header.size()));
  constexpr std::array<std::uint8_t, 6> kSevenZipSignature{
      0x37, 0x7A, 0xBC, 0xAF, 0x27, 0x1C};
  if (staged.gcount() != static_cast<std::streamsize>(header.size())) {
    throw std::runtime_error("split archive header is incomplete");
  }
  if (std::equal(kSevenZipSignature.begin(), kSevenZipSignature.end(),
                 header.begin())) {
    std::uint64_t next_header_offset = 0;
    std::uint64_t next_header_size = 0;
    std::memcpy(&next_header_offset, header.data() + 12,
                sizeof(next_header_offset));
    std::memcpy(&next_header_size, header.data() + 20,
                sizeof(next_header_size));
    if (next_header_offset > kMaximumBytes - 32 ||
        next_header_size > kMaximumBytes - 32 - next_header_offset ||
        total < 32 + next_header_offset + next_header_size) {
      throw std::runtime_error("one or more archive volumes are missing");
    }
    return;
  }

  // ZIP's end-of-central-directory record is in the final 65,557 bytes. Its
  // own comment length must terminate exactly at the staged stream boundary.
  const std::size_t tail_size = static_cast<std::size_t>(
      (std::min)(total, std::uint64_t{65557}));
  std::vector<std::uint8_t> tail(tail_size);
  staged.clear();
  staged.seekg(static_cast<std::streamoff>(total - tail_size));
  staged.read(reinterpret_cast<char*>(tail.data()),
              static_cast<std::streamsize>(tail.size()));
  bool complete_zip = false;
  for (std::size_t position = tail.size(); position-- > 0;) {
    if (position + 22 > tail.size() || tail[position] != 0x50 ||
        tail[position + 1] != 0x4B || tail[position + 2] != 0x05 ||
        tail[position + 3] != 0x06) {
      continue;
    }
    const std::uint16_t comment = static_cast<std::uint16_t>(
        tail[position + 20] | (tail[position + 21] << 8));
    complete_zip = position + 22 + comment == tail.size();
    break;
  }
  if (!complete_zip) {
    throw std::runtime_error("one or more ZIP archive volumes are missing");
  }
}

void DecompressBrotli(const std::filesystem::path& source,
                      const std::filesystem::path& destination,
                      const std::uint64_t maximum_bytes) {
  std::ifstream input(source, std::ios::binary);
  std::ofstream output(destination, std::ios::binary | std::ios::trunc);
  if (!input || !output) {
    throw std::runtime_error("unable to open Brotli input or temporary output");
  }

  std::unique_ptr<BrotliDecoderState, decltype(&BrotliDecoderDestroyInstance)>
      decoder(BrotliDecoderCreateInstance(nullptr, nullptr, nullptr),
              &BrotliDecoderDestroyInstance);
  if (!decoder) {
    throw std::runtime_error("unable to create Brotli decoder");
  }

  std::array<std::uint8_t, 64 * 1024> input_buffer{};
  std::array<std::uint8_t, 64 * 1024> output_buffer{};
  const std::uint8_t* next_input = nullptr;
  std::size_t available_input = 0;
  std::uint64_t total_output = 0;
  bool input_finished = false;

  for (;;) {
    if (available_input == 0 && !input_finished) {
      input.read(reinterpret_cast<char*>(input_buffer.data()),
                 static_cast<std::streamsize>(input_buffer.size()));
      available_input = static_cast<std::size_t>(input.gcount());
      next_input = input_buffer.data();
      input_finished = input.eof();
      if (input.bad()) {
        throw std::runtime_error("unable to read Brotli input");
      }
    }

    std::size_t available_output = output_buffer.size();
    std::uint8_t* next_output = output_buffer.data();
    const BrotliDecoderResult result = BrotliDecoderDecompressStream(
        decoder.get(), &available_input, &next_input, &available_output,
        &next_output, nullptr);
    const std::size_t produced = output_buffer.size() - available_output;
    if (total_output > maximum_bytes ||
        produced > maximum_bytes - total_output) {
      throw std::runtime_error("Brotli output exceeds the configured byte limit");
    }
    output.write(reinterpret_cast<const char*>(output_buffer.data()),
                 static_cast<std::streamsize>(produced));
    if (!output) {
      throw std::runtime_error("unable to write Brotli temporary output");
    }
    total_output += produced;

    if (result == BROTLI_DECODER_RESULT_SUCCESS) {
      output.flush();
      if (!output) {
        throw std::runtime_error("unable to flush Brotli temporary output");
      }
      return;
    }
    if (result == BROTLI_DECODER_RESULT_ERROR) {
      throw std::runtime_error("Brotli decoder rejected the compressed stream");
    }
    if (result == BROTLI_DECODER_RESULT_NEEDS_MORE_INPUT &&
        input_finished && available_input == 0) {
      throw std::runtime_error("Brotli stream ended before decoding completed");
    }
  }
}

class StagedOutput final {
 public:
  explicit StagedOutput(const std::filesystem::path& destination)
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
      throw std::runtime_error("unable to create a staging file name");
    }
    wchar_t guid_text[40]{};
    if (::StringFromGUID2(guid, guid_text, static_cast<int>(std::size(guid_text))) == 0) {
      throw std::runtime_error("unable to format a staging file name");
    }
    staging_ = parent / (L".archivefolder-" + std::wstring(guid_text) + L".tmp");
  }

  ~StagedOutput() {
    if (!committed_) {
      std::error_code ignored;
      std::filesystem::remove(staging_, ignored);
    }
  }

  [[nodiscard]] const std::filesystem::path& path() const noexcept {
    return staging_;
  }

  void commit() {
    if (!::MoveFileExW(staging_.c_str(), destination_.c_str(), MOVEFILE_WRITE_THROUGH)) {
      throw WindowsError("MoveFileExW");
    }
    committed_ = true;
  }

 private:
  std::filesystem::path destination_;
  std::filesystem::path staging_;
  bool committed_ = false;
};

template <typename T>
class ComPtr final {
 public:
  ComPtr() = default;
  explicit ComPtr(T* pointer) : pointer_(pointer) {}
  ~ComPtr() {
    if (pointer_ != nullptr) {
      pointer_->Release();
    }
  }
  ComPtr(const ComPtr&) = delete;
  ComPtr& operator=(const ComPtr&) = delete;
  [[nodiscard]] T* get() const noexcept { return pointer_; }
  [[nodiscard]] T* operator->() const noexcept { return pointer_; }

 private:
  T* pointer_ = nullptr;
};

GUID ReadGuid(const HandlerPropertyGetter getter, const std::uint32_t index) {
  PROPVARIANT value;
  ::PropVariantInit(&value);
  const HRESULT result = getter(index, kClassId, &value);
  if (FAILED(result)) {
    ::PropVariantClear(&value);
    throw _com_error(result);
  }
  GUID guid{};
  if (value.vt != VT_BSTR || value.bstrVal == nullptr ||
      ::SysStringByteLen(value.bstrVal) != sizeof(guid)) {
    ::PropVariantClear(&value);
    throw std::runtime_error("7-Zip returned an invalid handler class ID");
  }
  std::memcpy(&guid, value.bstrVal, sizeof(guid));
  ::PropVariantClear(&value);
  return guid;
}

std::wstring Lowercase(std::wstring text) {
  std::transform(text.begin(), text.end(), text.begin(),
                 [](const wchar_t value) { return std::towlower(value); });
  return text;
}

bool FormatMatchesPath(const std::filesystem::path& path,
                       const std::wstring& extension_list) {
  const std::wstring filename = Lowercase(path.filename().wstring());
  for (const auto& extension : SplitSpaceSeparated(extension_list)) {
    const std::wstring suffix = L"." + Lowercase(extension);
    if (filename.size() >= suffix.size() &&
        filename.compare(filename.size() - suffix.size(), suffix.size(), suffix) == 0) {
      return true;
    }
  }
  return false;
}

int HandlerPreference(const std::filesystem::path& path,
                      const std::wstring_view format) {
  const std::wstring extension = Lowercase(path.extension().wstring());
  const std::wstring name = Lowercase(std::wstring(format));
  // Both handlers advertise .iso.  ISO9660 may successfully expose only the
  // compatibility README of a UDF image, so try the richer UDF view first.
  if (extension == L".iso") {
    if (name == L"udf") return 0;
    if (name == L"iso") return 1;
  }
  return 2;
}

bool IsLayeredTarPath(const std::wstring_view format,
                      const std::filesystem::path& path) {
  const std::wstring filename = Lowercase(path.filename().wstring());
  const std::wstring lowered_format = Lowercase(std::wstring(format));
  if (lowered_format == L"gzip") {
    return filename.ends_with(L".tar.gz") || filename.ends_with(L".tgz");
  }
  if (lowered_format == L"xz") {
    return filename.ends_with(L".tar.xz") || filename.ends_with(L".txz");
  }
  if (lowered_format == L"zstd") {
    return filename.ends_with(L".tar.zst") || filename.ends_with(L".tzst");
  }
  if (lowered_format == L"bzip2") {
    return filename.ends_with(L".tar.bz2") ||
           filename.ends_with(L".tbz2") || filename.ends_with(L".tbz");
  }
  return false;
}

bool IsBrotliTarPath(const std::filesystem::path& path) {
  return Lowercase(path.filename().wstring()).ends_with(L".tar.br");
}

std::wstring NormalizeEntryPath(std::wstring path) {
  std::replace(path.begin(), path.end(), L'/', L'\\');
  while (path.starts_with(L".\\")) {
    path.erase(0, 2);
  }
  while (!path.empty() && path.back() == L'\\') {
    path.pop_back();
  }
  return path;
}

std::optional<std::uint64_t> VariantUInt64(const PROPVARIANT& value) {
  if (value.vt == VT_UI8) {
    return value.uhVal.QuadPart;
  }
  if (value.vt == VT_UI4) {
    return value.ulVal;
  }
  return std::nullopt;
}

PROPVARIANT ReadItemProperty(sevenzip::IInArchive* archive,
                             const std::uint32_t index, const PROPID property) {
  PROPVARIANT value;
  ::PropVariantInit(&value);
  const HRESULT result = archive->GetProperty(index, property, &value);
  if (FAILED(result)) {
    ::PropVariantClear(&value);
    throw _com_error(result);
  }
  return value;
}

ArchiveEntry ReadEntry(sevenzip::IInArchive* archive, const std::uint32_t index) {
  ArchiveEntry entry;
  PROPVARIANT value = ReadItemProperty(archive, index, sevenzip::kPath);
  if (value.vt == VT_BSTR && value.bstrVal != nullptr) {
    entry.path.assign(value.bstrVal, ::SysStringLen(value.bstrVal));
  }
  ::PropVariantClear(&value);

  value = ReadItemProperty(archive, index, sevenzip::kIsDirectory);
  entry.is_directory = value.vt == VT_BOOL && value.boolVal != VARIANT_FALSE;
  ::PropVariantClear(&value);

  value = ReadItemProperty(archive, index, sevenzip::kEncrypted);
  entry.encrypted = value.vt == VT_BOOL && value.boolVal != VARIANT_FALSE;
  ::PropVariantClear(&value);

  value = ReadItemProperty(archive, index, sevenzip::kSize);
  entry.size = VariantUInt64(value);
  ::PropVariantClear(&value);

  value = ReadItemProperty(archive, index, sevenzip::kPackedSize);
  entry.packed_size = VariantUInt64(value);
  ::PropVariantClear(&value);

  value = ReadItemProperty(archive, index, sevenzip::kModifiedTime);
  if (value.vt == VT_FILETIME) {
    entry.modified_time = value.filetime;
  }
  ::PropVariantClear(&value);

  value = ReadItemProperty(archive, index, sevenzip::kMethod);
  if (value.vt == VT_BSTR && value.bstrVal != nullptr) {
    entry.method.assign(value.bstrVal, ::SysStringLen(value.bstrVal));
  }
  ::PropVariantClear(&value);
  return entry;
}

void ValidateArchiveOpenState(sevenzip::IInArchive* archive) {
  // Exact IDs from CPP/7zip/PropID.h at the pinned 7-Zip revision.
  constexpr std::array<PROPID, 3> kIntegrityProperties{55, 70, 71};
  for (const PROPID property : kIntegrityProperties) {
    PROPVARIANT value;
    ::PropVariantInit(&value);
    const HRESULT result = archive->GetArchiveProperty(property, &value);
    if (FAILED(result)) {
      ::PropVariantClear(&value);
      throw std::runtime_error("unable to read archive integrity state");
    }
    const bool has_error =
        (value.vt == VT_UI4 && value.ulVal != 0) ||
        (value.vt == VT_UI8 && value.uhVal.QuadPart != 0) ||
        (value.vt == VT_BSTR && value.bstrVal != nullptr &&
         ::SysStringLen(value.bstrVal) != 0);
    ::PropVariantClear(&value);
    if (has_error) {
      throw std::runtime_error("archive handler reported corrupt or incomplete data");
    }
  }

  std::uint32_t property_count = 0;
  if (FAILED(archive->GetNumberOfArchiveProperties(&property_count))) {
    throw std::runtime_error("unable to inspect archive integrity flags");
  }
  for (std::uint32_t index = 0; index < property_count; ++index) {
    BSTR raw_name = nullptr;
    PROPID property = 0;
    VARTYPE type = VT_EMPTY;
    if (FAILED(archive->GetArchivePropertyInfo(index, &raw_name, &property,
                                               &type))) {
      if (raw_name != nullptr) ::SysFreeString(raw_name);
      throw std::runtime_error("unable to inspect an archive property");
    }
    std::wstring name;
    if (raw_name != nullptr) {
      name.assign(raw_name, ::SysStringLen(raw_name));
      ::SysFreeString(raw_name);
    }
    name = Lowercase(std::move(name));
    name.erase(std::remove_if(name.begin(), name.end(), [](wchar_t value) {
                 return value == L' ' || value == L'_' || value == L'-';
               }),
               name.end());
    if (name != L"errorflags" && name != L"error") continue;

    PROPVARIANT value;
    ::PropVariantInit(&value);
    const HRESULT result = archive->GetArchiveProperty(property, &value);
    if (FAILED(result)) {
      ::PropVariantClear(&value);
      throw std::runtime_error("unable to read archive integrity state");
    }
    const bool has_error =
        (value.vt == VT_UI4 && value.ulVal != 0) ||
        (value.vt == VT_UI8 && value.uhVal.QuadPart != 0) ||
        (value.vt == VT_BSTR && value.bstrVal != nullptr &&
         ::SysStringLen(value.bstrVal) != 0);
    ::PropVariantClear(&value);
    if (has_error) {
      throw std::runtime_error("archive handler reported corrupt or incomplete data");
    }
  }
}

std::runtime_error WindowsError(const char* operation) {
  return std::system_error(
      static_cast<int>(::GetLastError()), std::system_category(), operation);
}

std::wstring ReadString(const HandlerPropertyGetter getter,
                        const std::uint32_t index,
                        const HandlerProperty property) {
  PROPVARIANT value;
  ::PropVariantInit(&value);
  const HRESULT result = getter(index, property, &value);
  if (FAILED(result)) {
    ::PropVariantClear(&value);
    throw _com_error(result);
  }
  std::wstring text;
  if (value.vt == VT_BSTR && value.bstrVal != nullptr) {
    text.assign(value.bstrVal, ::SysStringLen(value.bstrVal));
  } else if (value.vt != VT_EMPTY) {
    ::PropVariantClear(&value);
    throw std::runtime_error("7-Zip returned an unexpected string property type");
  }
  ::PropVariantClear(&value);
  return text;
}

bool ReadBool(const HandlerPropertyGetter getter,
              const std::uint32_t index,
              const HandlerProperty property) {
  PROPVARIANT value;
  ::PropVariantInit(&value);
  const HRESULT result = getter(index, property, &value);
  if (FAILED(result)) {
    ::PropVariantClear(&value);
    throw _com_error(result);
  }
  const bool flag = value.vt == VT_BOOL && value.boolVal != VARIANT_FALSE;
  if (value.vt != VT_BOOL && value.vt != VT_EMPTY) {
    ::PropVariantClear(&value);
    throw std::runtime_error("7-Zip returned an unexpected Boolean property type");
  }
  ::PropVariantClear(&value);
  return flag;
}

std::uint32_t ReadUInt32(const HandlerPropertyGetter getter,
                         const std::uint32_t index,
                         const HandlerProperty property) {
  PROPVARIANT value;
  ::PropVariantInit(&value);
  const HRESULT result = getter(index, property, &value);
  if (FAILED(result)) {
    ::PropVariantClear(&value);
    throw _com_error(result);
  }
  const auto number = value.vt == VT_UI4 ? value.ulVal : 0UL;
  if (value.vt != VT_UI4 && value.vt != VT_EMPTY) {
    ::PropVariantClear(&value);
    throw std::runtime_error("7-Zip returned an unexpected integer property type");
  }
  ::PropVariantClear(&value);
  return number;
}

}  // namespace

SevenZipLibrary::SevenZipLibrary(const std::filesystem::path& library_path,
                                 const bool allow_password_prompt)
    : allow_password_prompt_(allow_password_prompt) {
  if (library_path.empty() || library_path.is_relative()) {
    throw std::invalid_argument("7-Zip library path must be absolute");
  }
  path_ = std::filesystem::weakly_canonical(library_path);
  module_ = ::LoadLibraryExW(path_.c_str(), nullptr,
                             LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                 LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (module_ == nullptr) {
    throw WindowsError("LoadLibraryExW");
  }
  get_number_of_formats_ = reinterpret_cast<GetNumberOfFormatsFn>(
      ::GetProcAddress(module_, "GetNumberOfFormats"));
  get_handler_property_ = reinterpret_cast<GetHandlerProperty2Fn>(
      ::GetProcAddress(module_, "GetHandlerProperty2"));
  create_object_ = reinterpret_cast<CreateObjectFn>(
      ::GetProcAddress(module_, "CreateObject"));
  if (get_number_of_formats_ == nullptr || get_handler_property_ == nullptr ||
      create_object_ == nullptr) {
    ::FreeLibrary(module_);
    module_ = nullptr;
    throw std::runtime_error("DLL does not expose the 7-Zip format API");
  }
}

ArchiveListing SevenZipLibrary::list(
    const std::filesystem::path& archive_path) const {
  if (archive_path.empty() || archive_path.is_relative()) {
    throw std::invalid_argument("archive path must be absolute");
  }
  if (!std::filesystem::is_regular_file(archive_path)) {
    throw std::invalid_argument("archive path is not a regular file");
  }
  if (IsFirstSplitVolume(archive_path)) {
    TemporaryFile temporary;
    ConcatenateSplitVolumes(archive_path, temporary.path());
    ArchiveListing listing = list(temporary.path());
    listing.format = L"split volumes -> " + listing.format;
    return listing;
  }
  if (IsBrotliTarPath(archive_path)) {
    TemporaryFile temporary;
    DecompressBrotli(archive_path, temporary.path(), 1ULL << 30);
    ArchiveListing inner = list(temporary.path());
    inner.format = L"brotli -> " + inner.format;
    return inner;
  }
  const PasswordProvider password_provider = [this] {
    return acquire_password();
  };

  std::uint32_t count = 0;
  const HRESULT count_result = get_number_of_formats_(&count);
  if (FAILED(count_result)) {
    throw _com_error(count_result);
  }

  std::vector<std::uint32_t> candidates;
  candidates.reserve(count);
  for (std::uint32_t index = 0; index < count; ++index) {
    const auto extensions = ReadString(get_handler_property_, index, kExtension);
    if (FormatMatchesPath(archive_path, extensions)) {
      candidates.push_back(index);
    }
  }
  for (std::uint32_t index = 0; index < count; ++index) {
    if (std::find(candidates.begin(), candidates.end(), index) == candidates.end()) {
      candidates.push_back(index);
    }
  }
  std::stable_sort(candidates.begin(), candidates.end(),
      [&](const std::uint32_t left, const std::uint32_t right) {
        return HandlerPreference(
                   archive_path, ReadString(get_handler_property_, left, kName)) <
               HandlerPreference(
                   archive_path, ReadString(get_handler_property_, right, kName));
      });

  for (const std::uint32_t index : candidates) {
    const GUID class_id = ReadGuid(get_handler_property_, index);
    sevenzip::IInArchive* raw_archive = nullptr;
    const HRESULT create_result = create_object_(&class_id, &sevenzip::IID_IInArchive,
                                                  reinterpret_cast<void**>(&raw_archive));
    if (FAILED(create_result) || raw_archive == nullptr) {
      continue;
    }
    ComPtr<sevenzip::IInArchive> archive(raw_archive);
    ComPtr<sevenzip::IInStream> stream(new FileInStream(archive_path));
    const std::uint64_t max_check_start = 1ULL << 24;
    ComPtr<ArchiveOpenCallback> open_callback(
        new ArchiveOpenCallback(password_provider, archive_path));
    const HRESULT open_result = archive->Open(stream.get(), &max_check_start,
                                               open_callback.get());
    if (open_result != S_OK) {
      continue;
    }
    ValidateArchiveOpenState(archive.get());

    ArchiveListing listing;
    listing.format = ReadString(get_handler_property_, index, kName);
    std::uint32_t item_count = 0;
    const HRESULT items_result = archive->GetNumberOfItems(&item_count);
    if (FAILED(items_result)) {
      throw _com_error(items_result);
    }
    listing.entries.reserve(item_count);
    for (std::uint32_t item = 0; item < item_count; ++item) {
      listing.entries.push_back(ReadEntry(archive.get(), item));
    }
    if (item_count == 1 && IsLayeredTarPath(listing.format, archive_path)) {
      TemporaryFile temporary;
      ComPtr<ExtractCallback> callback(
          new ExtractCallback(temporary.path(), CREATE_ALWAYS, 1ULL << 30,
                              password_provider));
      const std::uint32_t item = 0;
      const HRESULT extract_result = archive->Extract(&item, 1, 0, callback.get());
      if (FAILED(extract_result) || callback->operation_result() != 0) {
        throw std::runtime_error("unable to expand the outer compression layer");
      }
      archive->Close();
      ArchiveListing inner = list(temporary.path());
      inner.format = listing.format + L" -> " + inner.format;
      return inner;
    }
    archive->Close();
    return listing;
  }
  if (password_requested_) {
    throw std::runtime_error("password required");
  }
  throw std::runtime_error("no 7-Zip handler accepted the archive");
}

void SevenZipLibrary::extract_to_file(
    const std::filesystem::path& archive_path, const std::wstring_view entry_path,
    const std::filesystem::path& destination_path,
    const std::uint64_t maximum_bytes) const {
  if (archive_path.empty() || archive_path.is_relative()) {
    throw std::invalid_argument("archive path must be absolute");
  }
  if (!std::filesystem::is_regular_file(archive_path)) {
    throw std::invalid_argument("archive path is not a regular file");
  }
  if (IsFirstSplitVolume(archive_path)) {
    TemporaryFile temporary;
    ConcatenateSplitVolumes(archive_path, temporary.path());
    extract_to_file(temporary.path(), entry_path, destination_path,
                    maximum_bytes);
    return;
  }
  if (entry_path.empty()) {
    throw std::invalid_argument("entry path must not be empty");
  }
  if (maximum_bytes == 0) {
    throw std::invalid_argument("maximum byte count must be positive");
  }
  if (IsBrotliTarPath(archive_path)) {
    TemporaryFile temporary;
    DecompressBrotli(archive_path, temporary.path(), maximum_bytes);
    extract_to_file(temporary.path(), entry_path, destination_path,
                    maximum_bytes);
    return;
  }
  const PasswordProvider password_provider = [this] {
    return acquire_password();
  };

  std::uint32_t count = 0;
  const HRESULT count_result = get_number_of_formats_(&count);
  if (FAILED(count_result)) {
    throw _com_error(count_result);
  }
  std::vector<std::uint32_t> candidates;
  candidates.reserve(count);
  for (std::uint32_t index = 0; index < count; ++index) {
    if (FormatMatchesPath(
            archive_path,
            ReadString(get_handler_property_, index, kExtension))) {
      candidates.push_back(index);
    }
  }
  for (std::uint32_t index = 0; index < count; ++index) {
    if (std::find(candidates.begin(), candidates.end(), index) == candidates.end()) {
      candidates.push_back(index);
    }
  }
  std::stable_sort(candidates.begin(), candidates.end(),
      [&](const std::uint32_t left, const std::uint32_t right) {
        return HandlerPreference(
                   archive_path, ReadString(get_handler_property_, left, kName)) <
               HandlerPreference(
                   archive_path, ReadString(get_handler_property_, right, kName));
      });

  const std::wstring requested = NormalizeEntryPath(std::wstring(entry_path));
  for (const std::uint32_t format_index : candidates) {
    const GUID class_id = ReadGuid(get_handler_property_, format_index);
    sevenzip::IInArchive* raw_archive = nullptr;
    const HRESULT create_result = create_object_(
        &class_id, &sevenzip::IID_IInArchive,
        reinterpret_cast<void**>(&raw_archive));
    if (FAILED(create_result) || raw_archive == nullptr) {
      continue;
    }
    ComPtr<sevenzip::IInArchive> archive(raw_archive);
    ComPtr<sevenzip::IInStream> stream(new FileInStream(archive_path));
    const std::uint64_t max_check_start = 1ULL << 24;
    ComPtr<ArchiveOpenCallback> open_callback(
        new ArchiveOpenCallback(password_provider, archive_path));
    if (archive->Open(stream.get(), &max_check_start, open_callback.get()) != S_OK) {
      continue;
    }
    ValidateArchiveOpenState(archive.get());

    std::uint32_t item_count = 0;
    const HRESULT items_result = archive->GetNumberOfItems(&item_count);
    if (FAILED(items_result)) {
      throw _com_error(items_result);
    }
    const std::wstring format =
        ReadString(get_handler_property_, format_index, kName);
    if (item_count == 1 && IsLayeredTarPath(format, archive_path)) {
      TemporaryFile temporary;
      ComPtr<ExtractCallback> callback(new ExtractCallback(
          temporary.path(), CREATE_ALWAYS, maximum_bytes, password_provider));
      const std::uint32_t outer_item = 0;
      const HRESULT result = archive->Extract(&outer_item, 1, 0, callback.get());
      if (FAILED(result) || callback->operation_result() != 0) {
        throw std::runtime_error(
            "unable to expand the outer layer within the byte limit");
      }
      archive->Close();
      extract_to_file(temporary.path(), entry_path, destination_path,
                      maximum_bytes);
      return;
    }

    std::optional<std::uint32_t> selected;
    ArchiveEntry selected_entry;
    for (std::uint32_t item = 0; item < item_count; ++item) {
      ArchiveEntry entry = ReadEntry(archive.get(), item);
      if (NormalizeEntryPath(entry.path) == requested) {
        if (selected.has_value()) {
          throw std::runtime_error("entry path is ambiguous after normalization");
        }
        selected = item;
        selected_entry = std::move(entry);
      }
    }
    if (!selected.has_value()) {
      archive->Close();
      throw std::runtime_error("entry was not found in the archive");
    }
    if (selected_entry.is_directory) {
      throw std::invalid_argument("the selected entry is a directory");
    }
    if (selected_entry.size.has_value() && *selected_entry.size > maximum_bytes) {
      throw std::runtime_error("entry exceeds the configured byte limit");
    }

    StagedOutput output(destination_path);
    ComPtr<ExtractCallback> callback(new ExtractCallback(
        output.path(), CREATE_NEW, maximum_bytes, password_provider));
    const std::uint32_t selected_index = *selected;
    const HRESULT result =
        archive->Extract(&selected_index, 1, 0, callback.get());
    if (FAILED(result) || callback->operation_result() != 0) {
      throw std::runtime_error("7-Zip could not extract the selected entry");
    }
    archive->Close();
    output.commit();
    return;
  }
  throw std::runtime_error("no 7-Zip handler accepted the archive");
}

void SevenZipLibrary::stream_entry(
    const std::filesystem::path& archive_path, const std::wstring_view entry_path,
    const std::uint64_t maximum_bytes,
    const EntryChunkCallback& callback) const {
  if (archive_path.empty() || archive_path.is_relative()) {
    throw std::invalid_argument("archive path must be absolute");
  }
  if (!std::filesystem::is_regular_file(archive_path)) {
    throw std::invalid_argument("archive path is not a regular file");
  }
  if (IsFirstSplitVolume(archive_path)) {
    TemporaryFile temporary;
    ConcatenateSplitVolumes(archive_path, temporary.path());
    stream_entry(temporary.path(), entry_path, maximum_bytes, callback);
    return;
  }
  if (entry_path.empty() || !callback) {
    throw std::invalid_argument("entry path and stream callback are required");
  }
  if (maximum_bytes == 0) {
    throw std::invalid_argument("maximum byte count must be positive");
  }
  if (IsBrotliTarPath(archive_path)) {
    TemporaryFile temporary;
    DecompressBrotli(archive_path, temporary.path(), maximum_bytes);
    stream_entry(temporary.path(), entry_path, maximum_bytes, callback);
    return;
  }
  const PasswordProvider password_provider = [this] {
    return acquire_password();
  };

  std::uint32_t count = 0;
  const HRESULT count_result = get_number_of_formats_(&count);
  if (FAILED(count_result)) throw _com_error(count_result);
  std::vector<std::uint32_t> candidates;
  candidates.reserve(count);
  for (std::uint32_t index = 0; index < count; ++index) {
    if (FormatMatchesPath(
            archive_path,
            ReadString(get_handler_property_, index, kExtension))) {
      candidates.push_back(index);
    }
  }
  for (std::uint32_t index = 0; index < count; ++index) {
    if (std::find(candidates.begin(), candidates.end(), index) == candidates.end()) {
      candidates.push_back(index);
    }
  }
  std::stable_sort(candidates.begin(), candidates.end(),
      [&](const std::uint32_t left, const std::uint32_t right) {
        return HandlerPreference(
                   archive_path, ReadString(get_handler_property_, left, kName)) <
               HandlerPreference(
                   archive_path, ReadString(get_handler_property_, right, kName));
      });

  const std::wstring requested = NormalizeEntryPath(std::wstring(entry_path));
  for (const std::uint32_t format_index : candidates) {
    const GUID class_id = ReadGuid(get_handler_property_, format_index);
    sevenzip::IInArchive* raw_archive = nullptr;
    const HRESULT create_result = create_object_(
        &class_id, &sevenzip::IID_IInArchive,
        reinterpret_cast<void**>(&raw_archive));
    if (FAILED(create_result) || raw_archive == nullptr) continue;
    ComPtr<sevenzip::IInArchive> archive(raw_archive);
    ComPtr<sevenzip::IInStream> stream(new FileInStream(archive_path));
    const std::uint64_t max_check_start = 1ULL << 24;
    ComPtr<ArchiveOpenCallback> open_callback(
        new ArchiveOpenCallback(password_provider, archive_path));
    if (archive->Open(stream.get(), &max_check_start, open_callback.get()) != S_OK) {
      continue;
    }
    ValidateArchiveOpenState(archive.get());

    std::uint32_t item_count = 0;
    const HRESULT items_result = archive->GetNumberOfItems(&item_count);
    if (FAILED(items_result)) throw _com_error(items_result);
    const std::wstring format =
        ReadString(get_handler_property_, format_index, kName);
    if (item_count == 1 && IsLayeredTarPath(format, archive_path)) {
      TemporaryFile temporary;
      ComPtr<ExtractCallback> outer_callback(new ExtractCallback(
          temporary.path(), CREATE_ALWAYS, maximum_bytes, password_provider));
      const std::uint32_t outer_item = 0;
      const HRESULT outer_result =
          archive->Extract(&outer_item, 1, 0, outer_callback.get());
      if (FAILED(outer_result) || outer_callback->operation_result() != 0) {
        throw std::runtime_error(
            "unable to expand the outer layer within the byte limit");
      }
      archive->Close();
      stream_entry(temporary.path(), entry_path, maximum_bytes, callback);
      return;
    }

    std::optional<std::uint32_t> selected;
    ArchiveEntry selected_entry;
    for (std::uint32_t item = 0; item < item_count; ++item) {
      ArchiveEntry entry = ReadEntry(archive.get(), item);
      if (NormalizeEntryPath(entry.path) == requested) {
        if (selected.has_value()) {
          throw std::runtime_error("entry path is ambiguous after normalization");
        }
        selected = item;
        selected_entry = std::move(entry);
      }
    }
    if (!selected.has_value()) {
      archive->Close();
      throw std::runtime_error("entry was not found in the archive");
    }
    if (selected_entry.is_directory) {
      throw std::invalid_argument("the selected entry is a directory");
    }
    if (selected_entry.size.has_value() && *selected_entry.size > maximum_bytes) {
      throw std::runtime_error("entry exceeds the configured byte limit");
    }

    ComPtr<StreamingExtractCallback> stream_callback(
        new StreamingExtractCallback(callback, maximum_bytes,
                                     password_provider));
    const std::uint32_t selected_index = *selected;
    const HRESULT result =
        archive->Extract(&selected_index, 1, 0, stream_callback.get());
    if (stream_callback->callback_error()) {
      std::rethrow_exception(stream_callback->callback_error());
    }
    if (FAILED(result) || stream_callback->operation_result() != 0) {
      throw std::runtime_error("7-Zip could not stream the selected entry");
    }
    archive->Close();
    return;
  }
  throw std::runtime_error("no 7-Zip handler accepted the archive");
}

SevenZipLibrary::~SevenZipLibrary() {
  if (password_.has_value() && !password_->empty()) {
    ::SecureZeroMemory(password_->data(), password_->size() * sizeof(wchar_t));
  }
  if (module_ != nullptr) {
    ::FreeLibrary(module_);
  }
}

std::optional<std::wstring> SevenZipLibrary::acquire_password() const {
  if (password_.has_value()) return password_;
  password_requested_ = true;
  if (!allow_password_prompt_) return std::nullopt;

  CREDUI_INFOW info{};
  info.cbSize = sizeof(info);
  // Keep Explorer independent while the isolated host owns credential UI.
  // The launcher grants this process foreground activation explicitly.
  info.hwndParent = nullptr;
  info.pszCaptionText = L"ArchiveFolder";
  info.pszMessageText = L"Enter the password for this archive.";
  std::array<wchar_t, CREDUI_MAX_USERNAME_LENGTH + 1> username{};
  std::array<wchar_t, CREDUI_MAX_PASSWORD_LENGTH + 1> password{};
  wcscpy_s(username.data(), username.size(), L"Archive password");
  BOOL save = FALSE;
  const DWORD result = ::CredUIPromptForCredentialsW(
      &info, L"ArchiveFolder archive", nullptr, 0, username.data(),
      static_cast<ULONG>(username.size()), password.data(),
      static_cast<ULONG>(password.size()), &save,
      CREDUI_FLAGS_ALWAYS_SHOW_UI | CREDUI_FLAGS_DO_NOT_PERSIST |
          CREDUI_FLAGS_EXCLUDE_CERTIFICATES |
          CREDUI_FLAGS_GENERIC_CREDENTIALS | CREDUI_FLAGS_KEEP_USERNAME);
  ::SecureZeroMemory(username.data(), username.size() * sizeof(wchar_t));
  if (result == ERROR_CANCELLED) {
    ::SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
    return std::nullopt;
  }
  if (result != NO_ERROR) {
    ::SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
    throw std::system_error(static_cast<int>(result), std::system_category(),
                            "CredUIPromptForCredentialsW");
  }
  password_ = password.data();
  ::SecureZeroMemory(password.data(), password.size() * sizeof(wchar_t));
  return password_;
}

std::wstring_view SevenZipLibrary::id() const noexcept { return L"sevenzip"; }

const std::filesystem::path& SevenZipLibrary::path() const noexcept {
  return path_;
}

std::vector<ArchiveFormat> SevenZipLibrary::formats() const {
  std::uint32_t count = 0;
  const HRESULT result = get_number_of_formats_(&count);
  if (FAILED(result)) {
    throw _com_error(result);
  }

  std::vector<ArchiveFormat> output;
  output.reserve(count);
  for (std::uint32_t index = 0; index < count; ++index) {
    ArchiveFormat format;
    format.name = ReadString(get_handler_property_, index, kName);
    format.extensions = SplitSpaceSeparated(
        ReadString(get_handler_property_, index, kExtension));
    format.additional_extensions = SplitSpaceSeparated(
        ReadString(get_handler_property_, index, kAdditionalExtension));
    format.can_update = ReadBool(get_handler_property_, index, kUpdate);
    format.flags = ReadUInt32(get_handler_property_, index, kFlags);
    output.push_back(std::move(format));
  }
  return output;
}

}  // namespace archivefolder
