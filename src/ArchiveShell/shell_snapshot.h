#pragma once

#include <ShlObj.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace archivefolder::shell {

inline constexpr std::uint64_t kPasswordStatusItemId =
    ~std::uint64_t{0} - 1;

struct ShellItem final {
  std::uint64_t id = 0;
  std::uint64_t parent_id = 0;
  std::wstring name;
  bool is_directory = false;
  std::optional<std::uint64_t> size;
  std::optional<std::uint64_t> packed_size;
  std::wstring method;
  std::optional<FILETIME> modified_time;
  bool is_status = false;
  bool encrypted = false;
};

class ShellSnapshot final {
 public:
  explicit ShellSnapshot(std::vector<ShellItem> items,
                         std::uint64_t generation = 1);

  [[nodiscard]] std::uint64_t generation() const noexcept { return generation_; }

  [[nodiscard]] const ShellItem* find(std::uint64_t id) const noexcept;
  [[nodiscard]] const ShellItem* find_child(std::uint64_t parent_id,
                                             std::wstring_view name) const noexcept;
  [[nodiscard]] std::vector<std::uint64_t> children(std::uint64_t parent_id,
                                                     SHCONTF flags) const;
  [[nodiscard]] int compare(std::uint64_t left, std::uint64_t right) const;

 private:
  std::vector<ShellItem> items_;
  std::uint64_t generation_ = 0;
};

[[nodiscard]] std::shared_ptr<const ShellSnapshot> EmptySnapshot();
[[nodiscard]] std::shared_ptr<const ShellSnapshot> FailureSnapshot();
[[nodiscard]] std::shared_ptr<const ShellSnapshot> PasswordRequiredSnapshot();
[[nodiscard]] std::shared_ptr<const ShellSnapshot> SmokeTestSnapshot();
[[nodiscard]] PITEMID_CHILD CreateItemPidl(const ShellItem& item,
                                           const ShellSnapshot& snapshot);
[[nodiscard]] std::uint64_t ValidateItemPidl(PCUITEMID_CHILD pidl,
                                             const ShellSnapshot& snapshot);
[[nodiscard]] PITEMID_CHILD CreateArchiveRootPidl(std::wstring_view path);
[[nodiscard]] std::optional<std::wstring> TryGetArchiveRootSegmentPath(
    PCUITEMID_CHILD pidl);
[[nodiscard]] std::optional<std::wstring> TryGetArchiveRootPath(
    PCUITEMID_CHILD pidl);

}  // namespace archivefolder::shell
