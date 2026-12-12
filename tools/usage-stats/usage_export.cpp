#include "usage_export.h"

#include "ziliu/broker/usage_store.h"
#include "ziliu/core/usage_log.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <fstream>

namespace ziliu::usage_export {
namespace {

namespace fs = std::filesystem;
namespace usage = ziliu::core::usage;
namespace store = ziliu::broker::usage_store;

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

}  // namespace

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

std::optional<fs::path> DefaultStatsDirectory() {
  const auto my_drive = FindGoogleMyDrive();
  if (!my_drive) return std::nullopt;
  return *my_drive / kStatsFolderName;
}

namespace {
constexpr std::string_view kReadme =
    "Ziliu usage statistics\n"
    "======================\n\n"
    "Written by ZiliuUsageStats.exe from the encrypted selection log that stays on the input\n"
    "machine (%LOCALAPPDATA%\\Ziliu\\UsageLog). Only aggregates are written here:\n\n"
    "- usage-YYYY-MM.json: counts, first-choice rates, rank histogram, rates by left-context\n"
    "  length and pinyin length, backspace and correction rates, median selection time,\n"
    "  key counts, and how often commits were deleted, retyped or kept.\n"
    "- word-picks-YYYY-MM.tsv: short words (1-4 Chinese characters) chosen below first place\n"
    "  or after deleting a wrong pick, seen at least --min-count times. Input for a future\n"
    "  user-dictionary patch.\n\n"
    "Never written: key traces, deleted text, sentences or longer commits, preedit, candidate\n"
    "pages, text before the caret, session identifiers, anything typed in restricted fields or private programs\n"
    "(those are never logged in the first place).\n";

}  // namespace

ExportResult Export(const fs::path& log_dir, const fs::path& out_dir,
                    std::uint32_t minimum_word_count, const std::optional<std::string>& only_month) {
  ExportResult result;
  std::error_code error;
  fs::create_directories(out_dir, error);
  if (error || !WriteAtomically(out_dir / L"README.txt", kReadme)) {
    result.error = "cannot write to the statistics folder";
    return result;
  }
  auto months = store::ListMonths(log_dir);
  if (only_month) {
    months.erase(std::remove_if(months.begin(), months.end(),
                                [&](const auto& m) { return m != *only_month; }),
                 months.end());
  }
  usage::AggregateOptions options;
  options.minimum_word_count = minimum_word_count;
  for (const auto& month : months) {
    const auto read = store::ReadMonth(log_dir, month);
    const auto summary = usage::Aggregate(read.events, options);
    const auto wide_month = usage::FromUtf8(month).value_or(L"invalid");
    if (!WriteAtomically(out_dir / (L"usage-" + wide_month + L".json"),
                         usage::SummaryToJson(summary, month)) ||
        !WriteAtomically(out_dir / (L"word-picks-" + wide_month + L".tsv"),
                         usage::WordPicksToTsv(summary))) {
      result.error = "writing statistics for " + month + " failed";
      return result;
    }
    result.months.push_back({month, summary.events, summary.selections,
                             summary.overall.first_choice, summary.words.size(),
                             read.rejected_lines});
  }
  result.ok = true;
  return result;
}

}  // namespace ziliu::usage_export
