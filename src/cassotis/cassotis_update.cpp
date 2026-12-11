#include "cassotis_update.h"

#include <windows.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>

namespace ziliu::cassotis::update {
namespace {

namespace fs = std::filesystem;

bool Exists(const fs::path& path) {
  std::error_code error;
  return fs::is_regular_file(path, error);
}

bool Remove(const fs::path& path) {
  std::error_code error;
  fs::remove(path, error);
  return !error;
}

bool Copy(const fs::path& from, const fs::path& to) {
  std::error_code error;
  fs::create_directories(to.parent_path(), error);
  return fs::copy_file(from, to, fs::copy_options::overwrite_existing, error) && !error;
}

bool Move(const fs::path& from, const fs::path& to) {
  std::error_code error;
  fs::create_directories(to.parent_path(), error);
  return MoveFileExW(from.c_str(), to.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != FALSE;
}

bool WriteFileText(const fs::path& path, std::string_view text) {
  std::error_code error;
  fs::create_directories(path.parent_path(), error);
  std::ofstream stream(path, std::ios::binary | std::ios::trunc);
  stream.write(text.data(), static_cast<std::streamsize>(text.size()));
  return stream.good();
}

fs::path Wal(const fs::path& db) {
  auto wal = db;
  wal += L"-wal";
  return wal;
}
fs::path Shm(const fs::path& db) {
  auto shm = db;
  shm += L"-shm";
  return shm;
}
fs::path PreviousNone(const Paths& paths) { return paths.base / L"ranker" / L"previous.none"; }

std::string Now() {
  const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm local{};
  localtime_s(&local, &now);
  char buffer[32];
  std::strftime(buffer, sizeof(buffer), "%Y-%m-%d %H:%M:%S", &local);
  return buffer;
}

// SQLite in WAL mode: the database is the main file plus its -wal file.
bool CopyDatabase(const fs::path& from, const fs::path& to) {
  if (!Copy(from, to)) return false;
  if (Exists(Wal(from))) return Copy(Wal(from), Wal(to));
  return Remove(Wal(to));
}

}  // namespace

std::optional<Paths> DefaultPaths() {
  std::array<wchar_t, 32768> buffer{};
  DWORD length = GetEnvironmentVariableW(L"ZILIU_CASSOTIS_DATA_DIR", buffer.data(),
                                         static_cast<DWORD>(buffer.size()));
  if (length > 0 && length < buffer.size()) return Paths{fs::path(buffer.data())};
  length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer.data(),
                                   static_cast<DWORD>(buffer.size()));
  if (length == 0 || length >= buffer.size()) return std::nullopt;
  return Paths{fs::path(buffer.data()) / L"Ziliu" / L"Cassotis"};
}

Pending CheckPending(const Paths& paths) {
  if (Exists(paths.rollback_request())) return Pending::kRollback;
  if (Exists(paths.staged_dir() / L"summary.txt")) return Pending::kUpdate;
  return Pending::kNone;
}

InstallResult InstallStaged(const Paths& paths) {
  InstallResult result;
  const auto staged = paths.staged_dir();
  std::ifstream summary_stream(staged / L"summary.txt", std::ios::binary);
  std::string summary;
  std::getline(summary_stream, summary);
  summary_stream.close();
  if (!Exists(staged / L"summary.txt")) {
    result.message = "nothing staged";
    return result;
  }
  // Rollback point: the user dictionary and ranker exactly as they are now.
  if (Exists(paths.user_db()) &&
      !CopyDatabase(paths.user_db(), paths.backup_dir() / L"user.db")) {
    result.message = "backing up the user dictionary failed";
    return result;
  }
  if (Exists(paths.active_ranker())) {
    if (!Copy(paths.active_ranker(), paths.previous_ranker())) {
      result.message = "backing up the ranker failed";
      return result;
    }
    Remove(PreviousNone(paths));
  } else {
    Remove(paths.previous_ranker());
    if (!WriteFileText(PreviousNone(paths), "")) {
      result.message = "recording the ranker state failed";
      return result;
    }
  }
  if (Exists(staged / L"ranker.zpr") && !Move(staged / L"ranker.zpr", paths.active_ranker())) {
    result.message = "installing the ranker failed";
    return result;
  }
  Remove(paths.pending_patch());
  if (Exists(staged / L"user-patch.ops")) {
    if (!Move(staged / L"user-patch.ops", paths.pending_patch())) {
      result.message = "installing the user patch failed";
      return result;
    }
    result.patch = paths.pending_patch();
  }
  std::error_code error;
  fs::remove_all(staged, error);
  result.ok = true;
  result.message = "installed: " + summary;
  AppendHistory(paths, result.message);
  return result;
}

InstallResult Rollback(const Paths& paths) {
  InstallResult result;
  if (!HasRollbackPoint(paths)) {
    Remove(paths.rollback_request());
    result.message = "no rollback point";
    AppendHistory(paths, "rollback skipped: no rollback point");
    return result;
  }
  const auto backup = paths.backup_dir() / L"user.db";
  if (Exists(backup)) {
    if (!CopyDatabase(backup, paths.user_db())) {
      result.message = "restoring the user dictionary failed";
      return result;
    }
    Remove(Shm(paths.user_db()));
  }
  if (Exists(paths.previous_ranker())) {
    if (!Move(paths.previous_ranker(), paths.active_ranker())) {
      result.message = "restoring the ranker failed";
      return result;
    }
  } else if (Exists(PreviousNone(paths))) {
    if (!Remove(paths.active_ranker())) {
      result.message = "removing the ranker failed";
      return result;
    }
  }
  // One step back only: the rollback point is consumed.
  Remove(PreviousNone(paths));
  Remove(backup);
  Remove(Wal(backup));
  Remove(paths.pending_patch());
  std::error_code error;
  fs::remove_all(paths.staged_dir(), error);
  Remove(paths.rollback_request());
  result.ok = true;
  result.message = "rolled back to the previous version";
  AppendHistory(paths, result.message);
  return result;
}

InstallResult InstallPending(const Paths& paths) {
  switch (CheckPending(paths)) {
    case Pending::kRollback: return Rollback(paths);
    case Pending::kUpdate: return InstallStaged(paths);
    case Pending::kNone: break;
  }
  return {true, {}, "nothing pending"};
}

bool Stage(const Paths& paths, const std::optional<std::string>& ranker,
           const std::optional<std::string>& patch_ops, std::string_view summary) {
  std::error_code error;
  const auto temporary =
      paths.update_dir() / (L"staging-" + std::to_wstring(GetCurrentProcessId()));
  fs::remove_all(temporary, error);
  fs::create_directories(temporary, error);
  if (error) return false;
  if ((ranker && !WriteFileText(temporary / L"ranker.zpr", *ranker)) ||
      (patch_ops && !WriteFileText(temporary / L"user-patch.ops", *patch_ops)) ||
      !WriteFileText(temporary / L"summary.txt", std::string(summary) + "\n")) {
    fs::remove_all(temporary, error);
    return false;
  }
  fs::remove_all(paths.staged_dir(), error);
  if (!MoveFileExW(temporary.c_str(), paths.staged_dir().c_str(), MOVEFILE_WRITE_THROUGH)) {
    fs::remove_all(temporary, error);
    return false;
  }
  AppendHistory(paths, "staged: " + std::string(summary));
  return true;
}

bool RequestRollback(const Paths& paths) {
  std::error_code error;
  fs::create_directories(paths.update_dir(), error);
  return !error && WriteFileText(paths.rollback_request(), Now() + "\n");
}

bool HasRollbackPoint(const Paths& paths) {
  return Exists(paths.backup_dir() / L"user.db") || Exists(paths.previous_ranker()) ||
         Exists(PreviousNone(paths));
}

void SignalBroker() {
  HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, kStagedEventName);
  if (event == nullptr) return;
  SetEvent(event);
  CloseHandle(event);
}

void AppendHistory(const Paths& paths, std::string_view line) {
  std::error_code error;
  fs::create_directories(paths.update_dir(), error);
  std::ofstream stream(paths.history(), std::ios::binary | std::ios::app);
  stream << Now() << '\t' << line << '\n';
}

}  // namespace ziliu::cassotis::update
