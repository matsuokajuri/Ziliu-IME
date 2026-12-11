#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Monthly de-identified statistics export, shared by ZiliuUsageStats and the
// monthly updater (ZiliuUpdate). See docs/USAGE-LOG.md.
namespace ziliu::usage_export {

inline constexpr wchar_t kStatsFolderName[] = L"Ziliu-Stats";

// "My Drive" of the Google Drive for desktop volume (label "Google Drive").
[[nodiscard]] std::optional<std::filesystem::path> FindGoogleMyDrive();
// FindGoogleMyDrive() / Ziliu-Stats, or nullopt.
[[nodiscard]] std::optional<std::filesystem::path> DefaultStatsDirectory();
[[nodiscard]] bool WriteAtomically(const std::filesystem::path& path, std::string_view contents);

struct MonthResult {
  std::string month;
  std::uint64_t events = 0;
  std::uint64_t selections = 0;
  std::uint64_t first_choice = 0;
  std::size_t word_rows = 0;
  std::size_t rejected_lines = 0;
};
struct ExportResult {
  bool ok = false;
  std::string error;
  std::vector<MonthResult> months;
};
// Writes README.txt, usage-YYYY-MM.json and word-picks-YYYY-MM.tsv for every
// month of the log (or only `only_month`).
[[nodiscard]] ExportResult Export(const std::filesystem::path& log_dir,
                                  const std::filesystem::path& out_dir,
                                  std::uint32_t minimum_word_count = 2,
                                  const std::optional<std::string>& only_month = std::nullopt);

}  // namespace ziliu::usage_export
