#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "shell_snapshot.h"

#include <Windows.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace archivefolder::shell {

struct EntryExtraction final {
  std::wstring entry_path;
  std::filesystem::path destination_path;
};

struct InteractiveHostSession;

class ArchiveHostSession final {
 public:
  ~ArchiveHostSession();
  ArchiveHostSession(const ArchiveHostSession&) = delete;
  ArchiveHostSession& operator=(const ArchiveHostSession&) = delete;
  void extract(std::wstring_view entry_path,
               const std::filesystem::path& destination_path);
  void extract(const std::vector<EntryExtraction>& entries);

 private:
  class Impl;
  explicit ArchiveHostSession(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
  friend struct InteractiveHostSession;
  friend InteractiveHostSession LaunchInteractiveHostSession(
      const std::filesystem::path&, const std::filesystem::path&,
      const std::filesystem::path&, DWORD);
};

struct InteractiveHostSession final {
  std::shared_ptr<const ShellSnapshot> snapshot;
  std::shared_ptr<ArchiveHostSession> session;
};

[[nodiscard]] InteractiveHostSession LaunchInteractiveHostSession(
    const std::filesystem::path& host_path,
    const std::filesystem::path& library_path,
    const std::filesystem::path& archive_path,
    DWORD timeout_milliseconds);

[[nodiscard]] std::shared_ptr<const ShellSnapshot> LaunchHostAndLoadSnapshot(
    const std::filesystem::path& host_path,
    const std::filesystem::path& library_path,
    const std::filesystem::path& archive_path,
    DWORD timeout_milliseconds,
    bool interactive_listing = false);

void LaunchHostAndExtractEntry(
    const std::filesystem::path& host_path,
    const std::filesystem::path& library_path,
    const std::filesystem::path& archive_path,
    std::wstring_view entry_path,
    const std::filesystem::path& destination_path,
    DWORD timeout_milliseconds);

void LaunchHostAndExtractEntries(
    const std::filesystem::path& host_path,
    const std::filesystem::path& library_path,
    const std::filesystem::path& archive_path,
    const std::vector<EntryExtraction>& entries,
    DWORD timeout_milliseconds);

}  // namespace archivefolder::shell
