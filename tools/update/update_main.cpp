// ZiliuUpdate: the monthly, unattended local update (docs/MONTHLY-UPDATE.md).
//
//   1. Export de-identified statistics to <My Drive>\Ziliu-Stats.
//   2. Retrain the personal short-word ranker from the local raw log (the log
//      never leaves this machine). Too little data: skip and say why.
//   3. Pick up the newest unprocessed user-dictionary patch from
//      Ziliu-Stats\patches (pure data; malformed files are ignored).
//   4. Verify the candidate against the current version on ziliu-eval-v1 and
//      on last week's log, each in its own private engine host on copies of
//      the user dictionary. Stage it only if eval first-choice does not drop
//      AND the log hit rate improves; otherwise keep the current version.
//   5. Write a short report (no sentences) to Ziliu-Stats\reports.
// The Broker installs a staged update while the user is idle (no visible
// change) and keeps the previous version for one-click rollback:
//   ZiliuUpdate.exe --rollback      ZiliuUpdate.exe --status
#include "usage_export.h"
#include "ziliu/broker/usage_store.h"
#include "ziliu/core/evaluation.h"
#include "ziliu/core/personal_ranker.h"
#include "ziliu/core/usage_log.h"
#include "ziliu/core/user_patch.h"

#if defined(ZILIU_UPDATE_CASSOTIS)
#include "cassotis_engine.h"
#include "cassotis_update.h"
#endif

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
namespace usage = ziliu::core::usage;
namespace store = ziliu::broker::usage_store;
namespace ranker = ziliu::core::ranker;
namespace patch = ziliu::core::user_patch;
namespace evaluation = ziliu::core::evaluation;
namespace exporter = ziliu::usage_export;

// Training needs enough logged choices, and enough of them where the stock
// ranker's first choice was not what the user picked: without such
// disagreements there is nothing to learn.
constexpr std::size_t kMinimumTrainingGroups = 300;
constexpr std::size_t kMinimumDisagreements = 30;
// The log comparison needs at least this many recent whole selections.
constexpr std::size_t kMinimumRecentSelections = 30;
constexpr std::size_t kMaximumRecentSelections = 400;
constexpr std::int64_t kWeekMilliseconds = 7LL * 24 * 60 * 60 * 1000;

struct Options {
  bool rollback = false;
  bool status = false;
  bool skip_stats = false;
  std::optional<fs::path> stats_dir;
  std::optional<fs::path> log_dir;
  std::optional<fs::path> cases;
  std::optional<fs::path> runtime;
};

fs::path ExecutableDirectory() {
  std::wstring path(32768, L'\0');
  const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  path.resize(length);
  return fs::path(path).parent_path();
}

std::optional<fs::path> LocalUpdateDirectory() {
  std::wstring buffer(32768, L'\0');
  const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer.data(),
                                               static_cast<DWORD>(buffer.size()));
  if (length == 0 || length >= buffer.size()) return std::nullopt;
  buffer.resize(length);
  return fs::path(buffer) / L"Ziliu" / L"Update";
}

std::string Utf8(const fs::path& path) { return usage::ToUtf8(path.wstring()); }

std::string Rate(std::size_t part, std::size_t whole) {
  char buffer[48];
  std::snprintf(buffer, sizeof(buffer), "%zu/%zu (%.1f%%)", part, whole,
                whole == 0 ? 0.0 : 100.0 * static_cast<double>(part) / static_cast<double>(whole));
  return buffer;
}

std::string Fixed(double value) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.4f", value);
  return buffer;
}

std::string Timestamp(const char* format) {
  const auto now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
  std::tm local{};
  localtime_s(&local, &now);
  char buffer[40];
  std::strftime(buffer, sizeof(buffer), format, &local);
  return buffer;
}

std::optional<std::string> ReadFileText(const fs::path& path, std::size_t limit) {
  std::error_code error;
  const auto size = fs::file_size(path, error);
  if (error || size > limit) return std::nullopt;
  std::ifstream stream(path, std::ios::binary);
  std::string text((std::istreambuf_iterator<char>(stream)), {});
  if (!stream.eof() && stream.fail()) return std::nullopt;
  return text;
}

std::string Sha256(std::string_view data) {
  BCRYPT_ALG_HANDLE algorithm = nullptr;
  std::array<unsigned char, 32> digest{};
  if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
    return {};
  }
  const auto status = BCryptHash(algorithm, nullptr, 0,
                                 reinterpret_cast<PUCHAR>(const_cast<char*>(data.data())),
                                 static_cast<ULONG>(data.size()), digest.data(),
                                 static_cast<ULONG>(digest.size()));
  BCryptCloseAlgorithmProvider(algorithm, 0);
  if (status != 0) return {};
  std::string hex;
  for (const auto byte : digest) {
    char pair[3];
    std::snprintf(pair, sizeof(pair), "%02x", byte);
    hex += pair;
  }
  return hex;
}

// The run's report: short facts only, never typed text.
class Report {
 public:
  void Line(std::string text) { lines_.push_back(std::move(text)); }
  void Section(std::string title) {
    lines_.push_back("");
    lines_.push_back("## " + std::move(title));
  }
  [[nodiscard]] std::string Text() const {
    std::string out;
    for (const auto& line : lines_) out += line + "\n";
    return out;
  }

 private:
  std::vector<std::string> lines_;
};

std::vector<usage::Event> LoadAllEvents(const fs::path& log_dir) {
  std::vector<usage::Event> events;
  for (const auto& month : store::ListMonths(log_dir)) {
    auto read = store::ReadMonth(log_dir, month);
    events.insert(events.end(), std::make_move_iterator(read.events.begin()),
                  std::make_move_iterator(read.events.end()));
  }
  std::stable_sort(events.begin(), events.end(),
                   [](const auto& a, const auto& b) { return a.time_ms < b.time_ms; });
  return events;
}

std::vector<ranker::Group> TrainingGroups(const std::vector<usage::Event>& events,
                                          std::size_t* disagreements) {
  std::vector<ranker::Group> groups;
  *disagreements = 0;
  for (const auto& event : events) {
    if (event.kind != usage::EventKind::kSelect || !event.ranking || event.chosen.empty()) {
      continue;
    }
    ranker::Group group;
    std::optional<std::size_t> chosen;
    for (const auto& row : event.ranking->rows) {
      if (row.text == event.chosen && !chosen) chosen = group.base.size();
      ranker::Features features{};
      std::copy(row.features.begin(), row.features.end(), features.begin());
      features[ziliu::core::kRankingFeatureCount] = event.ranking->with_context ? 1.0 : 0.0;
      group.features.push_back(features);
      group.base.push_back(row.base_score);
    }
    if (!chosen || group.base.size() < 2) continue;
    group.chosen = *chosen;
    const auto best = static_cast<std::size_t>(
        std::max_element(group.base.begin(), group.base.end()) - group.base.begin());
    if (best != group.chosen) ++*disagreements;
    groups.push_back(std::move(group));
  }
  return groups;
}

struct Replay {
  std::wstring keys;
  std::wstring chosen;
};

// Last week's whole selections (one complete pick per composition).
std::vector<Replay> RecentSelections(const std::vector<usage::Event>& events) {
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count();
  std::vector<Replay> recent;
  for (auto it = events.rbegin(); it != events.rend() && recent.size() < kMaximumRecentSelections;
       ++it) {
    const auto& event = *it;
    if (event.time_ms < now - kWeekMilliseconds) break;
    if (event.kind != usage::EventKind::kSelect || event.engine != "cassotis" || event.partial ||
        event.chosen.empty() || event.commit != event.chosen || event.keys.empty() ||
        !std::all_of(event.keys.begin(), event.keys.end(),
                     [](wchar_t c) { return (c >= L'a' && c <= L'z') || c == L'\''; })) {
      continue;
    }
    recent.push_back({event.keys, event.chosen});
  }
  return recent;
}

struct PatchCandidate {
  fs::path file;
  std::string sha;
  std::vector<patch::Operation> operations;
};

std::map<std::string, std::string> LoadPatchState(const fs::path& state) {
  std::map<std::string, std::string> processed;
  std::ifstream stream(state, std::ios::binary);
  std::string line;
  while (std::getline(stream, line)) {
    const auto tab = line.find('\t');
    if (tab != line.npos) processed[line.substr(0, tab)] = line.substr(tab + 1);
  }
  return processed;
}

void RecordPatch(const fs::path& state, const std::string& sha, const std::string& status) {
  std::ofstream stream(state, std::ios::binary | std::ios::app);
  stream << sha << '\t' << status << '\n';
}

std::optional<PatchCandidate> PickPatch(const fs::path& stats_dir, const fs::path& state,
                                        Report* report) {
  const auto patches = stats_dir / L"patches";
  std::vector<fs::path> files;
  std::error_code error;
  for (fs::directory_iterator it(patches, error), end; !error && it != end; it.increment(error)) {
    if (it->is_regular_file(error) && patch::IsPatchFileName(Utf8(it->path().filename()))) {
      files.push_back(it->path());
    }
  }
  if (files.empty()) {
    report->Line("- no patch file in Ziliu-Stats\\patches");
    return std::nullopt;
  }
  std::sort(files.begin(), files.end());
  const auto processed = LoadPatchState(state);
  // Newest first; older unprocessed files are superseded by a newer one.
  for (auto it = files.rbegin(); it != files.rend(); ++it) {
    const auto name = Utf8(it->filename());
    const auto text = ReadFileText(*it, patch::kMaximumBytes);
    if (!text) {
      report->Line("- " + name + ": unreadable or too large, ignored");
      return std::nullopt;
    }
    const auto sha = Sha256(*text);
    if (const auto found = processed.find(sha); found != processed.end()) {
      report->Line("- " + name + ": already processed (" + found->second + ")");
      return std::nullopt;
    }
    auto parsed = patch::Parse(*text);
    if (!parsed.ok()) {
      report->Line("- " + name + ": invalid, ignored (" + parsed.error + ")");
      RecordPatch(state, sha, "invalid " + name);
      return std::nullopt;
    }
    if (parsed.operations.empty()) {
      report->Line("- " + name + ": no entries");
      RecordPatch(state, sha, "empty " + name);
      return std::nullopt;
    }
    const auto summary = patch::Summarize(parsed.operations);
    report->Line("- " + name + ": valid, add " + std::to_string(summary.add) + ", set " +
                 std::to_string(summary.set) + ", remove " + std::to_string(summary.remove));
    return PatchCandidate{*it, sha, std::move(parsed.operations)};
  }
  return std::nullopt;
}

#if defined(ZILIU_UPDATE_CASSOTIS)
namespace cassotis_update = ziliu::cassotis::update;

struct ArmResult {
  bool ok = false;
  std::string error;
  evaluation::Tally eval;
  std::size_t log_hits = 0;
  std::size_t log_total = 0;
};

bool CopyDatabase(const fs::path& from, const fs::path& to) {
  std::error_code error;
  fs::create_directories(to.parent_path(), error);
  if (!fs::exists(from, error)) return true;  // No user dictionary yet: start empty.
  if (!fs::copy_file(from, to, fs::copy_options::overwrite_existing, error)) return false;
  auto wal = from;
  wal += L"-wal";
  auto to_wal = to;
  to_wal += L"-wal";
  if (fs::exists(wal, error)) {
    return fs::copy_file(wal, to_wal, fs::copy_options::overwrite_existing, error);
  }
  return true;
}

// One verification arm: a private host on a copy of the user dictionary, with
// the given ranker and patch. Typing only, never selecting: nothing is learned.
ArmResult RunArm(const fs::path& runtime, const fs::path& dir, const fs::path& live_user_db,
                 const fs::path& ranker_file, const fs::path& patch_file,
                 const std::vector<evaluation::Case>& cases, const std::vector<Replay>& recent) {
  ArmResult result;
  if (!CopyDatabase(live_user_db, dir / L"user.db")) {
    result.error = "copying the user dictionary failed";
    return result;
  }
  ziliu::cassotis::HostOptions options;
  options.personal_ranker = ranker_file;
  options.user_patch = patch_file;
  auto engine = [&]() -> std::unique_ptr<ziliu::core::Engine> {
    const auto factory = ziliu::cassotis::CreateEngineFactory(
        runtime / L"ZiliuCassotisHost.exe", runtime / L"dict_sc.db", runtime / L"dict_tc.db",
        dir / L"user.db", options);
    const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(120);
    std::unique_ptr<ziliu::core::Engine> created;
    while (!(created = factory(false)) && std::chrono::steady_clock::now() < until) {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    return created;
  }();
  if (!engine) {
    result.error = "the verification host did not start";
    return result;
  }
  evaluation::Prepare(*engine);
  for (const auto& sample : cases) {
    result.eval.Add(evaluation::Run(*engine, sample.left_context, sample.pinyin, sample.expected));
  }
  for (const auto& replay : recent) {
    const auto outcome = evaluation::Run(*engine, L"", replay.keys, replay.chosen);
    ++result.log_total;
    if (outcome.rank == 0) ++result.log_hits;
  }
  result.ok = engine->Healthy();
  if (!result.ok) result.error = "the verification host failed during the run";
  return result;
}
#endif

void Print(std::wstring_view text) {
  const auto utf8 = usage::ToUtf8(text);
  DWORD written = 0;
  WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), utf8.data(), static_cast<DWORD>(utf8.size()),
            &written, nullptr);
}

int Status() {
  const auto local = LocalUpdateDirectory();
  if (local) {
    std::error_code error;
    Print(L"Local reports: " + (*local / L"reports").wstring() + L"\n");
    const auto last = ReadFileText(*local / L"last-run.txt", 1 << 20);
    if (last) Print(usage::FromUtf8(*last).value_or(L"") + L"\n");
  }
#if defined(ZILIU_UPDATE_CASSOTIS)
  if (const auto paths = cassotis_update::DefaultPaths()) {
    Print(std::wstring(L"Rollback point: ") +
          (cassotis_update::HasRollbackPoint(*paths) ? L"yes" : L"no") + L"\n");
    Print(std::wstring(L"Pending: ") +
          (cassotis_update::CheckPending(*paths) == cassotis_update::Pending::kNone
               ? L"none"
               : L"waiting for the Broker to be idle") +
          L"\n");
    if (const auto history = ReadFileText(paths->history(), 1 << 20)) {
      Print(L"History (" + paths->history().wstring() + L"):\n" +
            usage::FromUtf8(*history).value_or(L"") + L"\n");
    }
  }
#endif
  return 0;
}

int RequestRollback() {
#if defined(ZILIU_UPDATE_CASSOTIS)
  const auto paths = cassotis_update::DefaultPaths();
  if (!paths || !cassotis_update::HasRollbackPoint(*paths)) {
    Print(L"No rollback point: nothing was installed since the last rollback.\n");
    return 1;
  }
  if (!cassotis_update::RequestRollback(*paths)) {
    Print(L"Could not record the rollback request.\n");
    return 1;
  }
  cassotis_update::SignalBroker();
  Print(L"Rollback requested. The Broker restores the previous ranker and user dictionary\n"
        L"the next time input is idle for three minutes (or when it next starts).\n");
  return 0;
#else
  Print(L"This build has no Cassotis engine; there is nothing to roll back.\n");
  return 1;
#endif
}

int RunUpdate(const Options& options) {
  Report report;
  report.Line("# Ziliu monthly update " + Timestamp("%Y-%m-%d %H:%M"));
  report.Line("Raw usage logs stay on the input machine; this report has counts only.");
  const auto local = LocalUpdateDirectory();
  if (!local) return 2;
  std::error_code error;
  fs::create_directories(*local / L"reports", error);
  const auto log_dir = options.log_dir ? options.log_dir : store::LogDirectory();
  const auto stats_dir = options.stats_dir ? options.stats_dir : exporter::DefaultStatsDirectory();

  // 1. Statistics.
  report.Section("1. Statistics export");
  if (options.skip_stats) {
    report.Line("- skipped (--skip-stats)");
  } else if (!stats_dir) {
    report.Line("- skipped: Google Drive for desktop \"My Drive\" not found");
  } else if (!log_dir) {
    report.Line("- skipped: no usage log directory");
  } else {
    const auto exported = exporter::Export(*log_dir, *stats_dir);
    if (!exported.ok) {
      report.Line("- failed: " + exported.error);
    } else {
      report.Line("- written to the statistics folder, months: " +
                  std::to_string(exported.months.size()));
      for (const auto& month : exported.months) {
        report.Line("  - " + month.month + ": " +
                    Rate(static_cast<std::size_t>(month.first_choice),
                         static_cast<std::size_t>(month.selections)) +
                    " first choice");
      }
    }
  }

  const auto events = log_dir ? LoadAllEvents(*log_dir) : std::vector<usage::Event>{};

  // 2. Ranker training.
  report.Section("2. Personal ranker retraining");
  std::optional<std::string> new_ranker;
  std::size_t disagreements = 0;
  const auto groups = TrainingGroups(events, &disagreements);
  report.Line("- logged choices with ranking features: " + std::to_string(groups.size()) +
              " (stock ranker disagreed with the user: " + std::to_string(disagreements) + ")");
  if (groups.size() < kMinimumTrainingGroups) {
    report.Line("- skipped: not enough data (need " + std::to_string(kMinimumTrainingGroups) +
                " choices; only the Cassotis build records ranking features)");
  } else if (disagreements < kMinimumDisagreements) {
    report.Line("- skipped: not enough choices that differ from the stock ranker (need " +
                std::to_string(kMinimumDisagreements) + ")");
  } else {
    const auto trained = ranker::Train(groups);
    report.Line("- trained on " + std::to_string(trained.train_groups) +
                " older choices, checked on " +
                std::to_string(trained.validation_before.groups) + " newest choices");
    report.Line("- held-out first choice: stock " +
                Rate(trained.validation_before.top1, trained.validation_before.groups) +
                ", with personal ranker " +
                Rate(trained.validation_after.top1, trained.validation_after.groups) +
                "; loss " + Fixed(trained.validation_before.loss) + " -> " +
                Fixed(trained.validation_after.loss));
    if (trained.model.empty() ||
        trained.validation_after.loss >= trained.validation_before.loss) {
      report.Line("- no tree improved the held-out choices: no new ranker");
    } else {
      report.Line("- candidate ranker: " + std::to_string(trained.model.trees.size()) + " trees");
      new_ranker = ranker::Serialize(trained.model);
    }
  }

  // 3. Patch pickup.
  report.Section("3. User-dictionary patch");
  std::optional<PatchCandidate> candidate_patch;
  const auto patch_state = *local / L"processed-patches.txt";
  if (!stats_dir) {
    report.Line("- skipped: Google Drive folder not found");
  } else {
    candidate_patch = PickPatch(*stats_dir, patch_state, &report);
  }

  // 4. Verification and staging.
  report.Section("4. Verification");
  std::string decision = "kept the current version";
  if (!new_ranker && !candidate_patch) {
    report.Line("- nothing new to verify");
  } else {
#if defined(ZILIU_UPDATE_CASSOTIS)
    const auto paths = cassotis_update::DefaultPaths();
    const auto runtime = options.runtime.value_or(ExecutableDirectory() / L"cassotis");
    const auto cases_path = options.cases.value_or(ExecutableDirectory() / L"eval" /
                                                   L"ziliu-eval-v1.tsv");
    const auto case_text = ReadFileText(cases_path, 4 << 20);
    const auto cases = evaluation::LoadCases(case_text.value_or(""));
    const auto recent = RecentSelections(events);
    if (!paths) {
      report.Line("- skipped: no Cassotis data directory");
    } else if (!ziliu::cassotis::HostSupportsExtensions(runtime / L"ZiliuCassotisHost.exe")) {
      report.Line("- skipped: the Cassotis host at the runtime path lacks the Ziliu extensions");
    } else if (!cases.error.empty()) {
      report.Line("- skipped: evaluation set unavailable (" + cases.error + ")");
    } else if (recent.size() < kMinimumRecentSelections) {
      report.Line("- not verified: only " + std::to_string(recent.size()) +
                  " whole Cassotis selections in the last 7 days (need " +
                  std::to_string(kMinimumRecentSelections) + "); will retry next month");
    } else {
      const auto work = *local / (L"verify-" + std::to_wstring(GetCurrentProcessId()));
      fs::remove_all(work, error);
      fs::create_directories(work, error);
      const auto current_ranker = paths->active_ranker();
      fs::path candidate_ranker = current_ranker;
      if (new_ranker) {
        candidate_ranker = work / L"candidate.zpr";
        std::ofstream(candidate_ranker, std::ios::binary) << *new_ranker;
      }
      fs::path patch_file;
      if (candidate_patch) {
        patch_file = work / L"candidate.ops";
        std::ofstream(patch_file, std::ios::binary)
            << patch::ToHostInstructions(candidate_patch->operations);
      }
      const auto before = RunArm(runtime, work / L"current", paths->user_db(), current_ranker,
                                 {}, cases.cases, recent);
      const auto after = before.ok ? RunArm(runtime, work / L"candidate", paths->user_db(),
                                            candidate_ranker, patch_file, cases.cases, recent)
                                   : ArmResult{};
      fs::remove_all(work, error);  // Removes the dictionary copies.
      if (!before.ok || !after.ok) {
        report.Line("- failed: " + (before.ok ? after.error : before.error));
      } else {
        report.Line("- ziliu-eval-v1 first choice: current " +
                    Rate(before.eval.top1, before.eval.cases) + ", candidate " +
                    Rate(after.eval.top1, after.eval.cases));
        report.Line("- last 7 days (" + std::to_string(recent.size()) +
                    " selections, replayed without left context) first choice: current " +
                    Rate(before.log_hits, before.log_total) + ", candidate " +
                    Rate(after.log_hits, after.log_total));
        const bool eval_ok = after.eval.top1 >= before.eval.top1;
        const bool log_better = after.log_hits > before.log_hits;
        if (eval_ok && log_better) {
          std::string summary = std::string(new_ranker ? "ranker" : "") +
                                (new_ranker && candidate_patch ? " + " : "") +
                                (candidate_patch ? "patch " + Utf8(candidate_patch->file.filename())
                                                 : "") +
                                "; eval " + std::to_string(after.eval.top1) + "/" +
                                std::to_string(after.eval.cases) + ", week " +
                                std::to_string(after.log_hits) + "/" +
                                std::to_string(after.log_total);
          const auto ops = candidate_patch ? std::optional<std::string>(patch::ToHostInstructions(
                                                 candidate_patch->operations))
                                           : std::nullopt;
          if (cassotis_update::Stage(*paths, new_ranker, ops, summary)) {
            cassotis_update::SignalBroker();
            decision = "accepted and staged; the Broker installs it when input is idle";
            if (candidate_patch) RecordPatch(patch_state, candidate_patch->sha, "accepted");
          } else {
            decision = "accepted, but staging failed; kept the current version";
          }
        } else {
          decision = std::string("rejected (") +
                     (!eval_ok ? "eval first choice dropped" : "log hit rate did not improve") +
                     "); kept the current version";
          if (candidate_patch) RecordPatch(patch_state, candidate_patch->sha, "rejected");
        }
      }
    }
#else
    report.Line("- skipped: this build has no Cassotis engine (default kernel: Rime)");
#endif
  }
  report.Line("- decision: " + decision);

  report.Section("5. Rollback");
#if defined(ZILIU_UPDATE_CASSOTIS)
  if (const auto paths = cassotis_update::DefaultPaths()) {
    report.Line(std::string("- previous version kept: ") +
                (cassotis_update::HasRollbackPoint(*paths) ? "yes" : "no (nothing installed yet)"));
  }
#endif
  report.Line("- to roll back: ZiliuUpdate.exe --rollback");

  const auto text = report.Text();
  const auto name = L"update-" + usage::FromUtf8(Timestamp("%Y%m%d-%H%M%S")).value_or(L"run") +
                    L".txt";
  static_cast<void>(exporter::WriteAtomically(*local / L"reports" / name, text));
  static_cast<void>(exporter::WriteAtomically(*local / L"last-run.txt", text));
  if (stats_dir) {
    fs::create_directories(*stats_dir / L"reports", error);
    static_cast<void>(exporter::WriteAtomically(*stats_dir / L"reports" / name, text));
  }
  return 0;
}

std::optional<Options> ParseArguments(int argc, wchar_t** argv) {
  Options options;
  for (int i = 1; i < argc; ++i) {
    const std::wstring_view arg(argv[i]);
    const auto value = [&]() -> std::optional<fs::path> {
      if (i + 1 >= argc) return std::nullopt;
      return fs::path(argv[++i]);
    };
    if (arg == L"--run") continue;
    if (arg == L"--rollback") { options.rollback = true; continue; }
    if (arg == L"--status") { options.status = true; continue; }
    if (arg == L"--skip-stats") { options.skip_stats = true; continue; }
    std::optional<fs::path> path;
    if (arg == L"--stats-dir" && (path = value())) { options.stats_dir = path; continue; }
    if (arg == L"--log-dir" && (path = value())) { options.log_dir = path; continue; }
    if (arg == L"--cases" && (path = value())) { options.cases = path; continue; }
    if (arg == L"--runtime" && (path = value())) { options.runtime = path; continue; }
    return std::nullopt;
  }
  return options;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, wchar_t*, int) {
  // Window-less for Task Scheduler; --status/--rollback print to the caller's console.
  if (AttachConsole(ATTACH_PARENT_PROCESS)) SetConsoleOutputCP(CP_UTF8);
  const auto options = ParseArguments(__argc, __wargv);
  if (!options) {
    Print(L"Usage: ZiliuUpdate [--run] [--skip-stats] [--stats-dir DIR] [--log-dir DIR]\n"
          L"                   [--cases FILE] [--runtime DIR] | --status | --rollback\n");
    return 2;
  }
  if (options->status) return Status();
  if (options->rollback) return RequestRollback();
  HANDLE single = CreateMutexW(nullptr, TRUE, L"Local\\Ziliu.MonthlyUpdate");
  if (single == nullptr || GetLastError() == ERROR_ALREADY_EXISTS) {
    if (single) CloseHandle(single);
    return 0;  // Another run is in progress.
  }
  SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);
  const int result = RunUpdate(*options);
  ReleaseMutex(single);
  CloseHandle(single);
  return result;
}
