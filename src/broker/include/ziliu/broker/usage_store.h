#pragma once

#include "ziliu/core/usage_log.h"

#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Local, per-user storage of the raw usage log.
//
// Layout: %LOCALAPPDATA%\Ziliu\UsageLog\selection-YYYY-MM.zlog (override with
// ZILIU_USAGE_LOG_DIR for tests). The directory carries a protected DACL that
// grants access only to the current user and SYSTEM. Each line is one event,
// encrypted with DPAPI for the current user (CryptProtectData) and Base64
// encoded, so a copied file is unreadable for other accounts and machines.
// Files older than kRetentionMonths are deleted by the writer.
namespace ziliu::broker::usage_store {

inline constexpr int kRetentionMonths = 6;

[[nodiscard]] std::optional<std::filesystem::path> LogDirectory();
// Creates the directory if needed and (re)applies the owner-only DACL.
[[nodiscard]] bool EnsurePrivateDirectory(const std::filesystem::path& directory);
[[nodiscard]] std::optional<std::string> Protect(std::string_view plain);
[[nodiscard]] std::optional<std::string> Unprotect(std::string_view line);
// "YYYY-MM" of a Unix-epoch millisecond time in local time.
[[nodiscard]] std::string LocalMonth(std::int64_t time_ms);
[[nodiscard]] std::filesystem::path MonthFile(const std::filesystem::path& directory,
                                              std::string_view month);
// Months present in the directory, sorted ascending.
[[nodiscard]] std::vector<std::string> ListMonths(const std::filesystem::path& directory);
// Decrypts and decodes one month file; undecodable lines are counted, not fatal.
struct ReadResult {
  std::vector<core::usage::Event> events;
  std::size_t rejected_lines = 0;
};
[[nodiscard]] ReadResult ReadMonth(const std::filesystem::path& directory, std::string_view month);
// Deletes month files older than `keep_months` before `current_month`.
void Prune(const std::filesystem::path& directory, std::string_view current_month,
           int keep_months = kRetentionMonths);

// Background writer used by the Broker. Submit() only stamps and enqueues; the
// worker thread checks `enabled` (the user's setting), encrypts and appends.
// It waits on a condition variable and never polls.
class Writer final {
 public:
  Writer(std::string engine_name, std::function<bool()> enabled,
         std::optional<std::filesystem::path> directory = std::nullopt);
  ~Writer();
  Writer(const Writer&) = delete;
  Writer& operator=(const Writer&) = delete;

  void Submit(core::usage::Event&& event);
  // Blocks until everything submitted so far has been handled (tests only).
  void Flush();

 private:
  void Run(std::stop_token stop);
  void WriteBatch(std::vector<core::usage::Event>& batch);

  static constexpr std::size_t kMaximumQueued = 4096;
  const std::string engine_name_;
  const std::function<bool()> enabled_;
  const std::optional<std::filesystem::path> directory_override_;
  const std::uint64_t run_;
  std::mutex mutex_;
  std::condition_variable_any changed_;
  std::vector<core::usage::Event> queue_;
  std::uint64_t submitted_ = 0;
  std::uint64_t handled_ = 0;
  std::string pruned_month_;
  std::jthread worker_;
};

}  // namespace ziliu::broker::usage_store
