#include "archive_provider.h"

namespace archivefolder {

std::vector<std::wstring> SplitSpaceSeparated(std::wstring_view value) {
  std::vector<std::wstring> result;
  std::size_t start = 0;
  while (start < value.size()) {
    while (start < value.size() && value[start] == L' ') {
      ++start;
    }
    if (start == value.size()) {
      break;
    }
    const auto end = value.find(L' ', start);
    result.emplace_back(value.substr(start, end - start));
    if (end == std::wstring_view::npos) {
      break;
    }
    start = end + 1;
  }
  return result;
}

}  // namespace archivefolder

