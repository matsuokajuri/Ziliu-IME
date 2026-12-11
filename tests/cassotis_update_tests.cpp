// Hand-over of a verified update from ZiliuUpdate to the Broker: staging,
// install with backup, one-step rollback, and the private ranking-trace text.
// Uses a disposable directory; starts no engine host.
#include "cassotis_engine.h"
#include "cassotis_update.h"

#include <windows.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

namespace fs = std::filesystem;
namespace update = ziliu::cassotis::update;

int failures = 0;

void Expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

void Write(const fs::path& path, const std::string& text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

std::string Read(const fs::path& path) {
  std::ifstream stream(path, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(stream)), {});
}

void TestInstallAndRollback(const fs::path& root) {
  const update::Paths paths{root / "Cassotis"};
  Write(paths.user_db(), "db-v1");
  Write(fs::path(paths.user_db()) += L"-wal", "wal-v1");
  Expect(update::CheckPending(paths) == update::Pending::kNone, "nothing pending at first");
  Expect(!update::HasRollbackPoint(paths), "no rollback point before any install");

  // First update: a ranker and a patch; no ranker was active before.
  Expect(update::Stage(paths, std::string("ranker-v1"), std::string("A\tni\t你\t1\n"), "first"),
         "staged");
  Expect(update::CheckPending(paths) == update::Pending::kUpdate, "update pending");
  // The live dictionary keeps changing until the Broker installs.
  Write(paths.user_db(), "db-v2");
  const auto installed = update::InstallPending(paths);
  Expect(installed.ok && installed.patch == paths.pending_patch(), "installed with a patch");
  Expect(Read(paths.active_ranker()) == "ranker-v1", "ranker active");
  Expect(Read(paths.pending_patch()) == "A\tni\t你\t1\n", "patch handed over");
  Expect(Read(paths.backup_dir() / "user.db") == "db-v2" &&
             Read(paths.backup_dir() / "user.db-wal") == "wal-v1",
         "dictionary backed up as it was at install time");
  Expect(!fs::exists(paths.staged_dir()), "staging removed");
  Expect(update::HasRollbackPoint(paths), "rollback point exists");

  // The host applies the patch and learns; then the user rolls back.
  Write(paths.user_db(), "db-patched");
  fs::remove(fs::path(paths.user_db()) += L"-wal");
  Write(fs::path(paths.user_db()) += L"-shm", "shm");
  Expect(update::RequestRollback(paths), "rollback requested");
  Expect(update::Stage(paths, std::string("ranker-v2"), std::nullopt, "superseded"),
         "an update staged after the request");
  Expect(update::CheckPending(paths) == update::Pending::kRollback, "rollback wins");
  const auto rolled = update::InstallPending(paths);
  Expect(rolled.ok && rolled.patch.empty(), "rolled back");
  Expect(Read(paths.user_db()) == "db-v2" &&
             Read(fs::path(paths.user_db()) += L"-wal") == "wal-v1" &&
             !fs::exists(fs::path(paths.user_db()) += L"-shm"),
         "dictionary restored with its WAL, stale SHM removed");
  Expect(!fs::exists(paths.active_ranker()), "no ranker, as before the update");
  Expect(!fs::exists(paths.staged_dir()) && !fs::exists(paths.rollback_request()) &&
             !fs::exists(paths.pending_patch()),
         "pending work cleared");
  Expect(!update::HasRollbackPoint(paths), "one step back only");
  Expect(update::CheckPending(paths) == update::Pending::kNone, "nothing pending after rollback");

  // A second install keeps the previous ranker for rollback.
  Expect(update::Stage(paths, std::string("ranker-a"), std::nullopt, "a"), "staged a");
  Expect(update::InstallPending(paths).ok, "installed a");
  Expect(update::Stage(paths, std::string("ranker-b"), std::nullopt, "b"), "staged b");
  const auto b = update::InstallPending(paths);
  Expect(b.ok && b.patch.empty() && Read(paths.active_ranker()) == "ranker-b" &&
             Read(paths.previous_ranker()) == "ranker-a",
         "previous ranker kept");
  Expect(update::RequestRollback(paths) && update::InstallPending(paths).ok &&
             Read(paths.active_ranker()) == "ranker-a",
         "rollback restores the previous ranker");
  const auto history = Read(paths.history());
  Expect(history.find("installed: b") != std::string::npos &&
             history.find("rolled back") != std::string::npos,
         "history records installs and rollbacks");

  const auto none = update::Rollback(paths);
  Expect(!none.ok, "rollback without a rollback point does nothing");
}

void TestTraceParsing() {
  std::wstring row = L"R\t邮箱";
  for (int i = 0; i < 36; ++i) row += L"\t" + std::to_wstring(i) + L".5";
  row += L"\t-1.25E-3";
  const auto groups =
      ziliu::cassotis::ParseRankingTrace(L"G\t0\n" + row + L"\nG\t1\n" + row + L"\n" + row);
  Expect(groups.size() == 2 && !groups[0].with_context && groups[1].with_context &&
             groups[1].rows.size() == 2,
         "groups and rows parsed");
  if (!groups.empty() && !groups[0].rows.empty()) {
    Expect(groups[0].rows[0].text == L"邮箱" && groups[0].rows[0].features[35] == 35.5 &&
               groups[0].rows[0].base_score == -1.25e-3,
           "row values parsed");
  }
  Expect(ziliu::cassotis::ParseRankingTrace(row).empty(), "row before a group rejected");
  Expect(ziliu::cassotis::ParseRankingTrace(L"G\t0\nR\tx\t1").empty(), "short row rejected");
  std::wstring nan = row;
  nan.replace(nan.rfind(L'\t') + 1, std::wstring::npos, L"nan");
  Expect(ziliu::cassotis::ParseRankingTrace(L"G\t1\n" + nan).empty(), "NaN rejected");
  Expect(ziliu::cassotis::ParseRankingTrace(L"").empty(), "empty trace is no groups");
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const fs::path root = fs::path(argv[1]) / (std::to_string(GetCurrentProcessId()) + "-" +
                                             std::to_string(GetTickCount64()));
  TestInstallAndRollback(root);
  TestTraceParsing();
  std::error_code error;
  fs::remove_all(root, error);
  if (failures != 0) {
    std::cerr << failures << " Cassotis update test(s) failed\n";
    return EXIT_FAILURE;
  }
  std::cout << "Cassotis update tests passed\n";
  return EXIT_SUCCESS;
}
