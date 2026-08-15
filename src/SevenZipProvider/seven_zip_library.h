#pragma once

#include "archive_provider.h"

#include <Windows.h>

#include <filesystem>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace archivefolder {

using EntryChunkCallback =
    std::function<void(std::span<const std::byte> chunk)>;

struct ArchiveEntry {
  std::wstring path;
  bool is_directory = false;
  bool encrypted = false;
  std::optional<std::uint64_t> size;
  std::optional<std::uint64_t> packed_size;
  std::optional<FILETIME> modified_time;
  std::wstring method;
};

struct ArchiveListing {
  std::wstring format;
  std::vector<ArchiveEntry> entries;
};

class SevenZipLibrary final : public IArchiveProvider {
 public:
  explicit SevenZipLibrary(const std::filesystem::path& library_path,
                           bool allow_password_prompt = true);
  ~SevenZipLibrary() override;

  SevenZipLibrary(const SevenZipLibrary&) = delete;
  SevenZipLibrary& operator=(const SevenZipLibrary&) = delete;

  [[nodiscard]] std::wstring_view id() const noexcept override;
  [[nodiscard]] std::vector<ArchiveFormat> formats() const override;
  [[nodiscard]] ArchiveListing list(const std::filesystem::path& archive_path) const;
  void extract_to_file(const std::filesystem::path& archive_path,
                       std::wstring_view entry_path,
                       const std::filesystem::path& destination_path,
                       std::uint64_t maximum_bytes = 1ULL << 30) const;
  void stream_entry(const std::filesystem::path& archive_path,
                    std::wstring_view entry_path,
                    std::uint64_t maximum_bytes,
                    const EntryChunkCallback& callback) const;
  [[nodiscard]] const std::filesystem::path& path() const noexcept;

 private:
  using GetNumberOfFormatsFn = HRESULT(WINAPI*)(std::uint32_t*);
  using GetHandlerProperty2Fn = HRESULT(WINAPI*)(
      std::uint32_t, PROPID, PROPVARIANT*);
  using CreateObjectFn = HRESULT(WINAPI*)(const GUID*, const GUID*, void**);

  HMODULE module_ = nullptr;
  GetNumberOfFormatsFn get_number_of_formats_ = nullptr;
  GetHandlerProperty2Fn get_handler_property_ = nullptr;
  CreateObjectFn create_object_ = nullptr;
  std::filesystem::path path_;
  [[nodiscard]] std::optional<std::wstring> acquire_password() const;
  bool allow_password_prompt_ = true;
  mutable bool password_requested_ = false;
  mutable std::optional<std::wstring> password_;
};

}  // namespace archivefolder
