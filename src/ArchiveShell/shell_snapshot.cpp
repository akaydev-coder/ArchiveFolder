#include "shell_snapshot.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <limits>
#include <set>
#include <stdexcept>
#include <unordered_set>

namespace archivefolder::shell {
namespace {

constexpr std::uint32_t kPidlMagic = 0x44494641;  // "AFID"
constexpr std::uint32_t kArchiveRootMagic = 0x54524641;  // "AFRT"
constexpr std::uint16_t kPidlVersion = 1;
constexpr std::uint16_t kDirectoryFlag = 1;

#pragma pack(push, 1)
struct ItemPayload final {
  std::uint32_t magic;
  std::uint16_t version;
  std::uint16_t flags;
  std::uint64_t generation;
  std::uint64_t id;
};
struct ArchiveRootHeader final {
  std::uint32_t magic;
  std::uint16_t version;
  std::uint16_t path_characters;
};
#pragma pack(pop)

static_assert(sizeof(ItemPayload) == 24);
constexpr std::uint16_t kItemSize =
    static_cast<std::uint16_t>(sizeof(std::uint16_t) + sizeof(ItemPayload));

bool InvalidName(const std::wstring& name) {
  return name.empty() || name == L"." || name == L".." || name.size() > 255 ||
         name.find_first_of(L"\\/") != std::wstring::npos ||
         name.find(L'\0') != std::wstring::npos;
}

int CompareNames(const std::wstring& left, const std::wstring& right) {
  const int result = ::CompareStringOrdinal(left.c_str(),
                                             static_cast<int>(left.size()),
                                             right.c_str(),
                                             static_cast<int>(right.size()), TRUE);
  if (result == CSTR_LESS_THAN) return -1;
  if (result == CSTR_GREATER_THAN) return 1;
  if (left < right) return -1;
  if (left > right) return 1;
  return 0;
}

}  // namespace

ShellSnapshot::ShellSnapshot(std::vector<ShellItem> items,
                             const std::uint64_t generation)
    : items_(std::move(items)), generation_(generation) {
  if (generation_ == 0) {
    throw std::invalid_argument("snapshot generation must be nonzero");
  }
  std::unordered_set<std::uint64_t> ids;
  struct SiblingNameLess final {
    bool operator()(const std::pair<std::uint64_t, std::wstring>& left,
                    const std::pair<std::uint64_t, std::wstring>& right) const {
      if (left.first != right.first) return left.first < right.first;
      const int result = ::CompareStringOrdinal(
          left.second.data(), static_cast<int>(left.second.size()),
          right.second.data(), static_cast<int>(right.second.size()), TRUE);
      return result == CSTR_LESS_THAN;
    }
  };
  std::set<std::pair<std::uint64_t, std::wstring>, SiblingNameLess> names;
  ids.reserve(items_.size());
  for (const auto& item : items_) {
    if (item.id == 0 || !ids.insert(item.id).second) {
      throw std::invalid_argument("snapshot item IDs must be unique and nonzero");
    }
    if (InvalidName(item.name)) {
      throw std::invalid_argument("snapshot item name is invalid");
    }
    if (!names.emplace(item.parent_id, item.name).second) {
      throw std::invalid_argument("snapshot sibling names must be unique");
    }
    if (item.is_directory && (item.size.has_value() || item.packed_size.has_value())) {
      throw std::invalid_argument("snapshot directory cannot have stream sizes");
    }
  }
  for (const auto& item : items_) {
    if (item.parent_id == item.id ||
        (item.parent_id != 0 && ids.find(item.parent_id) == ids.end())) {
      throw std::invalid_argument("snapshot parent relationship is invalid");
    }
    if (item.parent_id != 0) {
      const ShellItem* parent = find(item.parent_id);
      if (parent == nullptr || !parent->is_directory) {
        throw std::invalid_argument("snapshot parent must be a directory");
      }
    }
    std::uint64_t cursor = item.parent_id;
    for (std::size_t depth = 0; cursor != 0; ++depth) {
      if (depth >= items_.size() || cursor == item.id) {
        throw std::invalid_argument("snapshot contains a parent cycle");
      }
      const ShellItem* parent = find(cursor);
      cursor = parent == nullptr ? 0 : parent->parent_id;
    }
  }
}

const ShellItem* ShellSnapshot::find(const std::uint64_t id) const noexcept {
  const auto match = std::find_if(items_.begin(), items_.end(),
                                  [id](const ShellItem& item) {
                                    return item.id == id;
                                  });
  return match == items_.end() ? nullptr : &*match;
}

const ShellItem* ShellSnapshot::find_child(const std::uint64_t parent_id,
                                           const std::wstring_view name) const noexcept {
  for (const auto& item : items_) {
    if (item.parent_id == parent_id &&
        ::CompareStringOrdinal(item.name.c_str(), static_cast<int>(item.name.size()),
                               name.data(), static_cast<int>(name.size()), TRUE) ==
            CSTR_EQUAL) {
      return &item;
    }
  }
  return nullptr;
}

std::vector<std::uint64_t> ShellSnapshot::children(
    const std::uint64_t parent_id, const SHCONTF flags) const {
  std::vector<const ShellItem*> matches;
  for (const auto& item : items_) {
    const bool included = item.parent_id == parent_id &&
        ((item.is_directory && (flags & SHCONTF_FOLDERS) != 0) ||
         (!item.is_directory && (flags & SHCONTF_NONFOLDERS) != 0));
    if (included) matches.push_back(&item);
  }
  std::sort(matches.begin(), matches.end(), [](const ShellItem* left,
                                                const ShellItem* right) {
    if (left->is_directory != right->is_directory) return left->is_directory;
    return CompareNames(left->name, right->name) < 0;
  });
  std::vector<std::uint64_t> output;
  output.reserve(matches.size());
  for (const auto* item : matches) output.push_back(item->id);
  return output;
}

int ShellSnapshot::compare(const std::uint64_t left,
                           const std::uint64_t right) const {
  const ShellItem* left_item = find(left);
  const ShellItem* right_item = find(right);
  if (left_item == nullptr || right_item == nullptr) {
    throw std::invalid_argument("snapshot comparison ID is unknown");
  }
  if (left_item->is_directory != right_item->is_directory) {
    return left_item->is_directory ? -1 : 1;
  }
  return CompareNames(left_item->name, right_item->name);
}

std::shared_ptr<const ShellSnapshot> EmptySnapshot() {
  static const auto snapshot = std::make_shared<const ShellSnapshot>(
      std::vector<ShellItem>{});
  return snapshot;
}

std::shared_ptr<const ShellSnapshot> FailureSnapshot() {
  static const auto snapshot = std::make_shared<const ShellSnapshot>(
      std::vector<ShellItem>{{
          (std::numeric_limits<std::uint64_t>::max)(), 0,
          L"Archive could not be opened", false, std::nullopt, std::nullopt,
          L"Corrupt, incomplete, or unsupported archive", std::nullopt,
          true}});
  return snapshot;
}

std::shared_ptr<const ShellSnapshot> PasswordRequiredSnapshot() {
  static const auto snapshot = std::make_shared<const ShellSnapshot>(
      std::vector<ShellItem>{{kPasswordStatusItemId, 0, L"Unlock archive",
                              false, std::nullopt, std::nullopt,
                              L"Password required", std::nullopt, true}});
  return snapshot;
}

std::shared_ptr<const ShellSnapshot> SmokeTestSnapshot() {
  static const auto snapshot = std::make_shared<const ShellSnapshot>(
      std::vector<ShellItem>{{1, 0, L"docs", true, std::nullopt, std::nullopt, L""},
                             {2, 0, L"hello.txt", false, 25, 27, L""},
                             {3, 1, L"readme.md", false, 51, 53, L"LZMA2"}});
  return snapshot;
}

PITEMID_CHILD CreateItemPidl(const ShellItem& item,
                             const ShellSnapshot& snapshot) {
  const std::size_t total = kItemSize + sizeof(std::uint16_t);
  auto* memory = static_cast<std::byte*>(::CoTaskMemAlloc(total));
  if (memory == nullptr) return nullptr;
  std::memset(memory, 0, total);
  std::memcpy(memory, &kItemSize, sizeof(kItemSize));
  const ItemPayload payload{
      kPidlMagic, kPidlVersion,
      static_cast<std::uint16_t>(item.is_directory ? kDirectoryFlag : 0),
      snapshot.generation(), item.id};
  std::memcpy(memory + sizeof(kItemSize), &payload, sizeof(payload));
  return reinterpret_cast<PITEMID_CHILD>(memory);
}

std::uint64_t ValidateItemPidl(const PCUITEMID_CHILD pidl,
                               const ShellSnapshot& snapshot) {
  if (pidl == nullptr || pidl->mkid.cb != kItemSize) {
    throw std::invalid_argument("PIDL has an invalid item size");
  }
  ItemPayload payload{};
  std::memcpy(&payload, pidl->mkid.abID, sizeof(payload));
  if (payload.magic != kPidlMagic || payload.version != kPidlVersion ||
      (payload.flags & ~kDirectoryFlag) != 0 ||
      payload.generation != snapshot.generation()) {
    throw std::invalid_argument("PIDL header is invalid");
  }
  const auto* terminal = reinterpret_cast<const std::uint16_t*>(
      reinterpret_cast<const std::byte*>(pidl) + kItemSize);
  if (*terminal != 0) throw std::invalid_argument("PIDL is not relative");
  const ShellItem* item = snapshot.find(payload.id);
  if (item == nullptr || item->is_directory != ((payload.flags & kDirectoryFlag) != 0)) {
    throw std::invalid_argument("PIDL does not match the current snapshot");
  }
  return payload.id;
}

PITEMID_CHILD CreateArchiveRootPidl(const std::wstring_view path) {
  constexpr std::size_t overhead =
      sizeof(std::uint16_t) + sizeof(ArchiveRootHeader);
  const std::size_t maximum_characters =
      ((std::numeric_limits<std::uint16_t>::max)() - overhead) /
      sizeof(wchar_t);
  if (path.empty() || path.size() > maximum_characters ||
      path.find(L'\0') != std::wstring_view::npos) {
    return nullptr;
  }
  const std::size_t item_size =
      overhead + path.size() * sizeof(wchar_t);
  const std::size_t total = item_size + sizeof(std::uint16_t);
  auto* memory = static_cast<std::byte*>(::CoTaskMemAlloc(total));
  if (memory == nullptr) return nullptr;
  std::memset(memory, 0, total);
  const auto encoded_size = static_cast<std::uint16_t>(item_size);
  std::memcpy(memory, &encoded_size, sizeof(encoded_size));
  const ArchiveRootHeader header{
      kArchiveRootMagic, kPidlVersion,
      static_cast<std::uint16_t>(path.size())};
  std::memcpy(memory + sizeof(encoded_size), &header, sizeof(header));
  std::memcpy(memory + overhead, path.data(),
              path.size() * sizeof(wchar_t));
  return reinterpret_cast<PITEMID_CHILD>(memory);
}

std::optional<std::wstring> TryGetArchiveRootSegmentPath(
    const PCUITEMID_CHILD pidl) {
  if (pidl == nullptr ||
      pidl->mkid.cb < sizeof(std::uint16_t) + sizeof(ArchiveRootHeader)) {
    return std::nullopt;
  }
  ArchiveRootHeader header{};
  std::memcpy(&header, pidl->mkid.abID, sizeof(header));
  const std::size_t expected = sizeof(std::uint16_t) + sizeof(header) +
                               static_cast<std::size_t>(header.path_characters) *
                                   sizeof(wchar_t);
  if (header.magic != kArchiveRootMagic || header.version != kPidlVersion ||
      header.path_characters == 0 || pidl->mkid.cb != expected) {
    return std::nullopt;
  }
  const auto* characters = reinterpret_cast<const wchar_t*>(
      reinterpret_cast<const std::byte*>(pidl) + sizeof(std::uint16_t) +
      sizeof(header));
  std::wstring path(characters, header.path_characters);
  if (path.find(L'\0') != std::wstring::npos) return std::nullopt;
  return path;
}

std::optional<std::wstring> TryGetArchiveRootPath(
    const PCUITEMID_CHILD pidl) {
  const auto path = TryGetArchiveRootSegmentPath(pidl);
  if (!path.has_value()) return std::nullopt;
  const PCUIDLIST_RELATIVE remainder = ILNext(pidl);
  if (remainder != nullptr && !ILIsEmpty(remainder)) return std::nullopt;
  return path;
}

}  // namespace archivefolder::shell
