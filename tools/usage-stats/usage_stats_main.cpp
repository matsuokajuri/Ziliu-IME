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

constexpr wchar_t kStatsFolderName[] = L"Ziliu-Stats";

// UTF-8 console output: wide iostreams in the C locale stop at the first
// non-ASCII character (e.g. the Japanese "My Drive" folder name).
void Print(std::FILE* stream, std::wstring_view text) {
  const auto utf8 = usage::ToUtf8(text);
  std::fwrite(utf8.data(), 1, utf8.size(), stream);
}

std::optional<fs::path> FindMyDriveInRoot(const fs::path& root) {
  // Localized names of the "My Drive" root; fall back to the only visible folder.
  constexpr std::wstring_view kKnown[] = {L"My Drive", L"マイドライブ", L"我的云端硬盘",
                                          L"我的雲端硬碟", L"내 드라이브", L"Meine Ablage",
                                          L"Mon Drive", L"Mi unidad"};
  std::vector<fs::path> visible;
  std::error_code error;
  for (fs::directory_iterator it(root, error), end; !error && it != end; it.increment(error)) {
    const auto name = it->path().filename().wstring();
    const DWORD attributes = GetFileAttributesW(it->path().c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
        (attributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0 || name.empty() ||
        name[0] == L'.' || name[0] == L'$') {
      continue;
    }
    for (const auto known : kKnown) {
      if (name == known) return it->path();
    }
    visible.push_back(it->path());
  }
  if (visible.size() == 1) return visible.front();
  return std::nullopt;
}

// Google Drive for desktop mounts a virtual drive labelled "Google Drive".
std::optional<fs::path> FindGoogleMyDrive() {
  const DWORD drives = GetLogicalDrives();
  for (wchar_t letter = L'A'; letter <= L'Z'; ++letter) {
    if ((drives & (1u << (letter - L'A'))) == 0) continue;
    const std::wstring root = std::wstring(1, letter) + L":\\";
    std::array<wchar_t, MAX_PATH + 1> label{};
    std::array<wchar_t, MAX_PATH + 1> file_system{};
    const UINT type = GetDriveTypeW(root.c_str());
    if (type != DRIVE_FIXED && type != DRIVE_REMOTE && type != DRIVE_REMOVABLE) continue;
    if (!GetVolumeInformationW(root.c_str(), label.data(), static_cast<DWORD>(label.size()),
                               nullptr, nullptr, nullptr, file_system.data(),
                               static_cast<DWORD>(file_system.size()))) {
      continue;
    }
    if (std::wstring_view(label.data()) != L"Google Drive") continue;
    if (auto my_drive = FindMyDriveInRoot(root)) return my_drive;
  }
  return std::nullopt;
}

bool WriteAtomically(const fs::path& path, std::string_view contents) {
  auto temporary = path;
  temporary += L".tmp";
  {
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    if (!stream.good()) return false;
  }
  if (!MoveFileExW(temporary.c_str(), path.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    std::error_code error;
    fs::remove(temporary, error);
    return false;
  }
  return true;
}

constexpr std::string_view kReadme =
    "Ziliu usage statistics\n"
    "======================\n\n"
    "Written by ZiliuUsageStats.exe from the encrypted selection log that stays on the input\n"
    "machine (%LOCALAPPDATA%\\Ziliu\\UsageLog). Only aggregates are written here:\n\n"
    "- usage-YYYY-MM.json: counts, first-choice rates, rank histogram, rates by left-context\n"
    "  length and pinyin length, backspace and correction rates, median selection time.\n"
    "- word-picks-YYYY-MM.tsv: short words (1-4 Chinese characters) chosen below first place\n"
    "  or after deleting a wrong pick, seen at least --min-count times. Input for a future\n"
    "  user-dictionary patch.\n\n"
    "Never written: sentences or longer commits, preedit, candidate pages, text before the\n"
    "caret, session identifiers, anything typed in restricted fields or private programs\n"
    "(those are never logged in the first place).\n";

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
    const auto my_drive = FindGoogleMyDrive();
    if (!my_drive) {
      Print(stderr, L"Google Drive for desktop \"My Drive\" folder was not found; pass --out.\n");
      return 3;
    }
    out_dir = *my_drive / kStatsFolderName;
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

  std::error_code error;
  fs::create_directories(*out_dir, error);
  if (error) {
    Print(stderr, L"Cannot create " + out_dir->wstring() + L"\n");
    return 4;
  }
  if (!WriteAtomically(*out_dir / L"README.txt", kReadme)) return 4;

  auto months = store::ListMonths(*log_dir);
  if (only_month) {
    months.erase(std::remove_if(months.begin(), months.end(),
                                [&](const auto& m) { return m != *only_month; }),
                 months.end());
  }
  usage::AggregateOptions options;
  options.minimum_word_count = min_count;
  for (const auto& month : months) {
    const auto read = store::ReadMonth(*log_dir, month);
    const auto summary = usage::Aggregate(read.events, options);
    const auto wide_month = usage::FromUtf8(month).value_or(L"invalid");
    if (!WriteAtomically(*out_dir / (L"usage-" + wide_month + L".json"),
                         usage::SummaryToJson(summary, month)) ||
        !WriteAtomically(*out_dir / (L"word-picks-" + wide_month + L".tsv"),
                         usage::WordPicksToTsv(summary))) {
      Print(stderr, L"Writing statistics for " + wide_month + L" failed.\n");
      return 4;
    }
    std::printf("%s: %llu events, %llu selections, first choice %llu, %zu word rows, "
                "%zu unreadable lines\n",
                month.c_str(), static_cast<unsigned long long>(summary.events),
                static_cast<unsigned long long>(summary.selections),
                static_cast<unsigned long long>(summary.overall.first_choice),
                summary.words.size(), read.rejected_lines);
  }
  if (months.empty()) std::printf("No usage log months found.\n");
  Print(stdout, L"Output: " + out_dir->wstring() + L"\n");
  return 0;
}
