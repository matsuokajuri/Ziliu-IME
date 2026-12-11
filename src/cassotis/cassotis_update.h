#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

// Files of a verified Cassotis engine update and their hand-over from the
// monthly updater (ZiliuUpdate.exe) to the Broker. See docs/MONTHLY-UPDATE.md.
//
// %LOCALAPPDATA%\Ziliu\Cassotis\
//   user.db, user.db-wal          the live user dictionary (owned by the host)
//   ranker\active.zpr             personal ranker in use (absent: stock only)
//   ranker\previous.zpr           the one before the last update (rollback)
//   backup\user.db, user.db-wal   user dictionary just before the last update
//   update\staged\                complete update written by the updater:
//       ranker.zpr                  optional new personal ranker
//       user-patch.ops              optional verified host instructions
//       summary.txt                 one-line description (always present)
//   update\rollback.request       one-click rollback requested
//   update\pending-patch.ops      patch handed to the next host start, once
//   update\history.log            local history of installs and rollbacks
//
// The updater only stages (atomic directory rename) and signals; the Broker
// installs while the ordinary host is stopped, so the host never sees a file
// change under it. Installing always keeps the previous version.
namespace ziliu::cassotis::update {

inline constexpr wchar_t kStagedEventName[] = L"Local\\Ziliu.Cassotis.UpdateStaged";

struct Paths {
  std::filesystem::path base;
  [[nodiscard]] std::filesystem::path user_db() const { return base / L"user.db"; }
  [[nodiscard]] std::filesystem::path active_ranker() const {
    return base / L"ranker" / L"active.zpr";
  }
  [[nodiscard]] std::filesystem::path previous_ranker() const {
    return base / L"ranker" / L"previous.zpr";
  }
  [[nodiscard]] std::filesystem::path backup_dir() const { return base / L"backup"; }
  [[nodiscard]] std::filesystem::path update_dir() const { return base / L"update"; }
  [[nodiscard]] std::filesystem::path staged_dir() const { return update_dir() / L"staged"; }
  [[nodiscard]] std::filesystem::path rollback_request() const {
    return update_dir() / L"rollback.request";
  }
  [[nodiscard]] std::filesystem::path pending_patch() const {
    return update_dir() / L"pending-patch.ops";
  }
  [[nodiscard]] std::filesystem::path history() const { return update_dir() / L"history.log"; }
};

// %LOCALAPPDATA%\Ziliu\Cassotis (ZILIU_CASSOTIS_DATA_DIR overrides it for tests).
[[nodiscard]] std::optional<Paths> DefaultPaths();

enum class Pending { kNone, kUpdate, kRollback };
// A rollback request wins over a staged update (the update is discarded).
[[nodiscard]] Pending CheckPending(const Paths& paths);

struct InstallResult {
  bool ok = false;
  std::filesystem::path patch;  // One-time --user-patch for the next start, or empty.
  std::string message;
};

// Host must not be running. Backs up the user dictionary and the active
// ranker, installs the staged files and removes the staging directory.
[[nodiscard]] InstallResult InstallStaged(const Paths& paths);
// Host must not be running. Restores the backup user dictionary and previous
// ranker (learning since the update is undone) and clears the request.
[[nodiscard]] InstallResult Rollback(const Paths& paths);
// Whatever is pending, if anything (rollback first). Host must not be running.
[[nodiscard]] InstallResult InstallPending(const Paths& paths);

// Updater side. Writes a complete staging directory and renames it into
// place; replaces an older staged update that was never installed.
[[nodiscard]] bool Stage(const Paths& paths, const std::optional<std::string>& ranker,
                         const std::optional<std::string>& patch_ops, std::string_view summary);
[[nodiscard]] bool RequestRollback(const Paths& paths);
[[nodiscard]] bool HasRollbackPoint(const Paths& paths);
// Wakes a running Broker; harmless when none runs (it installs at start).
void SignalBroker();

void AppendHistory(const Paths& paths, std::string_view line);

}  // namespace ziliu::cassotis::update
