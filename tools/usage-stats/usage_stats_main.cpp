// ZiliuUsageStats: turns this user's encrypted raw selection log into
// de-identified monthly statistics and writes them to a synced folder.
//
// Reads only %LOCALAPPDATA%\Ziliu\UsageLog (or --log-dir). Writes only the
// aggregate files below into --out, or by default into "Ziliu-Stats" under
// the Google Drive for desktop "My Drive" folder found on this machine:
//   usage-YYYY-MM.json        counts and first-choice rates
//   word-picks-YYYY-MM.tsv    short words (1-4 CJK characters) picked below
//                             first place or after a correction, with counts
// No sentence, preedit, candidate page, left context or session id is written.
// No network access: syncing is left to Google Drive for desktop.
#include "usage_export.h"
#include "ziliu/broker/usage_store.h"
#include "ziliu/core/usage_log.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace usage = ziliu::core::usage;
namespace store = ziliu::broker::usage_store;
namespace exporter = ziliu::usage_export;

// UTF-8 console output: wide iostreams in the C locale stop at the first
// non-ASCII character (e.g. the Japanese "My Drive" folder name).
void Print(std::FILE* stream, std::wstring_view text) {
  const auto utf8 = usage::ToUtf8(text);
  std::fwrite(utf8.data(), 1, utf8.size(), stream);
}

void PrintUsage() {
  Print(stderr, L"Usage: ZiliuUsageStats [--log-dir DIR] [--out DIR] [--month YYYY-MM]\n"
                L"                       [--min-count N] [--print-drive]\n");
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  SetConsoleOutputCP(CP_UTF8);
  std::optional<fs::path> log_dir;
  std::optional<fs::path> out_dir;
  std::optional<std::string> only_month;
  std::uint32_t min_count = 2;
  bool print_drive = false;
  for (int i = 1; i < argc; ++i) {
    const std::wstring_view arg(argv[i]);
    const auto next = [&]() -> std::optional<std::wstring> {
      if (i + 1 >= argc) return std::nullopt;
      return std::wstring(argv[++i]);
    };
    if (arg == L"--log-dir") {
      const auto value = next();
      if (!value) return PrintUsage(), 2;
      log_dir = *value;
    } else if (arg == L"--out") {
      const auto value = next();
      if (!value) return PrintUsage(), 2;
      out_dir = *value;
    } else if (arg == L"--month") {
      const auto value = next();
      if (!value || value->size() != 7) return PrintUsage(), 2;
      only_month = usage::ToUtf8(*value);
    } else if (arg == L"--min-count") {
      const auto value = next();
      if (!value) return PrintUsage(), 2;
      min_count = static_cast<std::uint32_t>(std::wcstoul(value->c_str(), nullptr, 10));
      if (min_count == 0) return PrintUsage(), 2;
    } else if (arg == L"--print-drive") {
      print_drive = true;
    } else {
      PrintUsage();
      return 2;
    }
  }

  if (!out_dir) {
    out_dir = exporter::DefaultStatsDirectory();
    if (!out_dir) {
      Print(stderr, L"Google Drive for desktop \"My Drive\" folder was not found; pass --out.\n");
      return 3;
    }
  }
  if (print_drive) {
    Print(stdout, out_dir->wstring() + L"\n");
    return 0;
  }
  if (!log_dir) log_dir = store::LogDirectory();
  if (!log_dir) {
    Print(stderr, L"Cannot resolve the usage log directory.\n");
    return 2;
  }

  const auto result = exporter::Export(*log_dir, *out_dir, min_count, only_month);
  if (!result.ok) {
    Print(stderr, usage::FromUtf8(result.error).value_or(L"export failed") + L"\n");
    return 4;
  }
  for (const auto& month : result.months) {
    std::printf("%s: %llu events, %llu selections, first choice %llu, %zu word rows, "
                "%zu unreadable lines\n",
                month.month.c_str(), static_cast<unsigned long long>(month.events),
                static_cast<unsigned long long>(month.selections),
                static_cast<unsigned long long>(month.first_choice), month.word_rows,
                month.rejected_lines);
  }
  if (result.months.empty()) std::printf("No usage log months found.\n");
  Print(stdout, L"Output: " + out_dir->wstring() + L"\n");
  return 0;
}
