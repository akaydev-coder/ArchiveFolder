#include "ipc_protocol.h"
#include "seven_zip_library.h"

#include <Windows.h>

#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string_view>
#include <vector>

namespace {

void PrintExtensions(const std::vector<std::wstring>& extensions) {
  for (std::size_t index = 0; index < extensions.size(); ++index) {
    if (index != 0) {
      std::wcout << L',';
    }
    std::wcout << extensions[index];
  }
}

int ListFormats(const std::filesystem::path& path) {
  archivefolder::SevenZipLibrary library(path);
  const auto formats = library.formats();
  std::wcout << L"provider\tname\tupdate\textensions\tadditional\tflags\n";
  for (const auto& format : formats) {
    std::wcout << library.id() << L'\t' << format.name << L'\t'
               << (format.can_update ? L"yes" : L"no") << L'\t';
    PrintExtensions(format.extensions);
    std::wcout << L'\t';
    PrintExtensions(format.additional_extensions);
    std::wcout << L"\t0x" << std::hex << format.flags << std::dec << L'\n';
  }
  std::wcout << L"formats=" << formats.size() << L'\n';
  return 0;
}

std::wstring FormatTimestamp(const std::optional<FILETIME>& value) {
  if (!value.has_value()) {
    return L"-";
  }
  SYSTEMTIME utc{};
  if (!::FileTimeToSystemTime(&*value, &utc)) {
    return L"-";
  }
  std::wostringstream output;
  output << std::setfill(L'0') << std::setw(4) << utc.wYear << L'-'
         << std::setw(2) << utc.wMonth << L'-' << std::setw(2) << utc.wDay
         << L'T' << std::setw(2) << utc.wHour << L':' << std::setw(2)
         << utc.wMinute << L':' << std::setw(2) << utc.wSecond << L'Z';
  return output.str();
}

void PrintNumber(const std::optional<std::uint64_t>& value) {
  if (value.has_value()) {
    std::wcout << *value;
  } else {
    std::wcout << L'-';
  }
}

int PrintListing(const archivefolder::ArchiveListing& listing) {
  std::wcout << L"format=" << listing.format << L"\n";
  std::wcout << L"type\tsize\tpacked\tencrypted\tmodified_utc\tmethod\tpath\n";
  for (const auto& entry : listing.entries) {
    std::wcout << (entry.is_directory ? L"dir" : L"file") << L'\t';
    PrintNumber(entry.size);
    std::wcout << L'\t';
    PrintNumber(entry.packed_size);
    std::wcout << L'\t' << (entry.encrypted ? L"yes" : L"no") << L'\t'
               << FormatTimestamp(entry.modified_time) << L'\t' << entry.method
               << L'\t' << entry.path << L'\n';
  }
  std::wcout << L"entries=" << listing.entries.size() << L'\n';
  return 0;
}

int ListArchive(const std::filesystem::path& library_path,
                const std::filesystem::path& archive_path) {
  archivefolder::SevenZipLibrary library(library_path);
  return PrintListing(library.list(archive_path));
}

int ExtractEntry(const std::filesystem::path& library_path,
                 const std::filesystem::path& archive_path,
                 const std::wstring_view entry_path,
                 const std::filesystem::path& destination_path) {
  archivefolder::SevenZipLibrary library(library_path);
  library.extract_to_file(archive_path, entry_path, destination_path);
  std::wcout << L"extracted=" << entry_path << L'\n'
             << L"destination=" << destination_path.wstring() << L'\n'
             << L"bytes=" << std::filesystem::file_size(destination_path) << L'\n';
  return 0;
}

int ExtractEntries(const std::filesystem::path& library_path,
                   const std::filesystem::path& archive_path,
                   const int argc, wchar_t* argv[]) {
  archivefolder::SevenZipLibrary library(library_path);
  std::vector<std::filesystem::path> committed;
  try {
    for (int index = 4; index < argc; index += 2) {
      const std::filesystem::path destination(argv[index + 1]);
      library.extract_to_file(archive_path, argv[index], destination);
      committed.push_back(destination);
    }
  } catch (...) {
    for (const auto& path : committed) {
      std::error_code ignored;
      std::filesystem::remove(path, ignored);
    }
    throw;
  }
  std::wcout << L"batch-extracted=" << committed.size() << L'\n';
  return 0;
}

}  // namespace

int wmain(const int argc, wchar_t* argv[]) {
  try {
    if (argc == 3 && std::wstring_view(argv[1]) == L"--formats") {
      return ListFormats(argv[2]);
    }
    if (argc == 4 && std::wstring_view(argv[1]) == L"--list") {
      return ListArchive(argv[2], argv[3]);
    }
    if (argc == 6 && std::wstring_view(argv[1]) == L"--extract") {
      return ExtractEntry(argv[2], argv[3], argv[4], argv[5]);
    }
    if (argc >= 8 && argc % 2 == 0 &&
        std::wstring_view(argv[1]) == L"--extract-many") {
      if ((argc - 4) / 2 > 256) {
        throw std::invalid_argument("batch extraction count exceeds 256");
      }
      return ExtractEntries(argv[2], argv[3], argc, argv);
    }
    if (argc == 4 && (std::wstring_view(argv[1]) == L"--serve-once" ||
                      std::wstring_view(argv[1]) == L"--serve-once-interactive")) {
      return archivefolder::ipc::ServeOnce(
          argv[2], argv[3],
          std::wstring_view(argv[1]) == L"--serve-once-interactive");
    }
    if (argc == 4 && std::wstring_view(argv[1]) == L"--serve-session") {
      return archivefolder::ipc::ServeSession(argv[2], argv[3]);
    }
    if (argc == 4 && std::wstring_view(argv[1]) == L"--ipc-list") {
      return PrintListing(archivefolder::ipc::RequestListing(argv[2], argv[3]));
    }
    if (argc == 6 && std::wstring_view(argv[1]) == L"--ipc-extract") {
      archivefolder::ipc::RequestEntryToFile(argv[2], argv[3], argv[4], argv[5]);
      std::wcout << L"ipc-extracted=" << argv[4] << L'\n'
                 << L"destination=" << argv[5] << L'\n'
                 << L"bytes=" << std::filesystem::file_size(argv[5]) << L'\n';
      return 0;
    }
    if (argc >= 6 && argc % 2 == 0 &&
        std::wstring_view(argv[1]) == L"--ipc-session-extract") {
      std::vector<archivefolder::ipc::SessionExtraction> entries;
      for (int index = 4; index < argc; index += 2) {
        entries.push_back({argv[index], argv[index + 1]});
      }
      archivefolder::ipc::RequestSessionExtractions(argv[2], argv[3], entries);
      std::wcout << L"session-extracted=" << entries.size() << L'\n';
      return 0;
    }
    std::wcerr
        << L"Usage:\n"
        << L"  ArchiveHost.exe --formats <absolute-path-to-7z.dll>\n"
        << L"  ArchiveHost.exe --list <absolute-path-to-7z.dll> <absolute-archive-path>\n"
        << L"  ArchiveHost.exe --extract <absolute-path-to-7z.dll> "
           L"<absolute-archive-path> <entry-path> <absolute-new-file>\n"
        << L"  ArchiveHost.exe --extract-many <absolute-path-to-7z.dll> "
           L"<absolute-archive-path> (<entry-path> <absolute-new-file>){2,256}\n"
        << L"  ArchiveHost.exe --serve-once <absolute-path-to-7z.dll> <pipe-token>\n"
        << L"  ArchiveHost.exe --serve-session <absolute-path-to-7z.dll> <pipe-token>\n"
        << L"  ArchiveHost.exe --ipc-list <pipe-token> <absolute-archive-path>\n"
        << L"  ArchiveHost.exe --ipc-extract <pipe-token> <absolute-archive-path> "
           L"<entry-path> <absolute-new-file>\n";
    return 2;
  } catch (const std::exception& error) {
    std::cerr << "ArchiveHost: " << error.what() << '\n';
    return 1;
  }
}
