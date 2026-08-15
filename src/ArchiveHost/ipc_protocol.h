#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include "seven_zip_library.h"

#include <filesystem>
#include <string_view>
#include <vector>

namespace archivefolder::ipc {

inline constexpr std::uint16_t kProtocolVersion = 1;
inline constexpr std::uint32_t kMaximumPayloadBytes = 8U << 20;

int ServeOnce(const std::filesystem::path& library_path,
              std::wstring_view pipe_token,
              bool interactive_listing = false);
int ServeSession(const std::filesystem::path& library_path,
                 std::wstring_view pipe_token);

ArchiveListing RequestListing(std::wstring_view pipe_token,
                              const std::filesystem::path& archive_path);

void RequestEntryToFile(std::wstring_view pipe_token,
                        const std::filesystem::path& archive_path,
                        std::wstring_view entry_path,
                        const std::filesystem::path& destination_path,
                        std::uint64_t maximum_bytes = 1ULL << 30);

struct SessionExtraction final {
  std::wstring entry_path;
  std::filesystem::path destination_path;
};

void RequestSessionExtractions(
    std::wstring_view pipe_token,
    const std::filesystem::path& archive_path,
    const std::vector<SessionExtraction>& entries,
    std::uint64_t maximum_bytes = 1ULL << 30);

}  // namespace archivefolder::ipc
