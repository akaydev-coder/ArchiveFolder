#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace archivefolder {

struct ArchiveFormat final {
  std::wstring name;
  std::vector<std::wstring> extensions;
  std::vector<std::wstring> additional_extensions;
  bool can_update = false;
  std::uint32_t flags = 0;
};

class IArchiveProvider {
 public:
  virtual ~IArchiveProvider() = default;

  [[nodiscard]] virtual std::wstring_view id() const noexcept = 0;
  [[nodiscard]] virtual std::vector<ArchiveFormat> formats() const = 0;
};

[[nodiscard]] std::vector<std::wstring> SplitSpaceSeparated(
    std::wstring_view value);

}  // namespace archivefolder

