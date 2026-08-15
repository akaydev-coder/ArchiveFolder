#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "shell_snapshot.h"

#include <Windows.h>

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace archivefolder::shell {

class IpcArchiveSession final {
 public:
  IpcArchiveSession(std::wstring pipe_token,
                    std::filesystem::path archive_path,
                    std::uint64_t generation,
                    DWORD timeout_milliseconds);
  ~IpcArchiveSession();
  IpcArchiveSession(const IpcArchiveSession&) = delete;
  IpcArchiveSession& operator=(const IpcArchiveSession&) = delete;

  [[nodiscard]] std::shared_ptr<const ShellSnapshot> list();
  void extract(std::wstring_view entry_path,
               const std::filesystem::path& destination_path);

 private:
  class Impl;
  std::unique_ptr<Impl> impl_;
};

[[nodiscard]] std::shared_ptr<const ShellSnapshot> LoadSnapshotFromIpc(
    std::wstring_view pipe_token, const std::filesystem::path& archive_path,
    std::uint64_t generation, DWORD timeout_milliseconds);

}  // namespace archivefolder::shell
