// ZiliuEval: first-choice hit rate of the real engine on a fixed evaluation set.
//
// For every case it resets the engine, passes the left context, types the
// pinyin and reads the first candidate page. It never selects or commits, so
// nothing is learned; engine state lives in a fresh disposable directory, so
// the user's own dictionaries are never read or written.
//
// Case file: UTF-8 TSV with header "id category left_context pinyin expected";
// blank lines and lines starting with '#' are ignored; "'" in pinyin is a
// syllable separator.
#include "ziliu/core/engine.h"
#include "ziliu/core/evaluation.h"
#include "ziliu/core/usage_log.h"

#if defined(ZILIU_EVAL_RIME)
#include "ziliu/broker/rime_engine.h"
#endif
#if defined(ZILIU_EVAL_CASSOTIS)
#include "cassotis_engine.h"
#endif

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using ziliu::core::Engine;
using ziliu::core::usage::ToUtf8;

namespace evaluation = ziliu::core::evaluation;

std::string Clean(std::wstring_view text) {
  std::string out = ToUtf8(text);
  std::replace(out.begin(), out.end(), '\t', ' ');
  return out;
}

std::string Rate(std::size_t part, std::size_t whole) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.4f",
                whole == 0 ? 0.0 : static_cast<double>(part) / static_cast<double>(whole));
  return buffer;
}

fs::path ExecutableDirectory() {
  std::wstring path(32768, L'\0');
  const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  path.resize(length);
  return fs::path(path).parent_path();
}

std::unique_ptr<Engine> CreateEngine(const std::wstring& name, const fs::path& state,
                                     const std::optional<fs::path>& runtime, std::string* error) {
  if (name == L"stub") return ziliu::core::CreateStubEngine();
#if defined(ZILIU_EVAL_RIME)
  if (name == L"rime" || name.starts_with(L"rime-")) {
    if (!fs::exists(ExecutableDirectory() / L"rime.dll")) {
      *error = "rime.dll is not beside ZiliuEval.exe (run scripts/fetch-librime-runtime.ps1)";
      return nullptr;
    }
    // Must precede the first runtime use: deploys into the disposable state.
    SetEnvironmentVariableW(L"ZILIU_RIME_USER_DATA_DIR", (state / L"rime").c_str());
    // "rime" is Rime Ice; "rime-frost" and "rime-wanxiang" name the others.
    auto scheme = ziliu::core::PinyinScheme::kIce;
    for (const auto other :
         {ziliu::core::PinyinScheme::kFrost, ziliu::core::PinyinScheme::kWanxiang}) {
      if (name == L"rime-" + fs::path(ziliu::core::PinyinSchemeName(other)).wstring()) scheme = other;
    }
    if (!ziliu::broker::SchemeAvailable(scheme)) {
      *error = "the scheme's data is not installed beside ZiliuEval.exe";
      return nullptr;
    }
    ziliu::broker::WarmUpEngineRuntime(scheme);
    auto engine = ziliu::broker::CreateEngine(false);
    // CreateEngine falls back to the stub when the runtime fails; refuse that.
    if (engine) {
      engine->Reset();
      engine->ProcessLetter(L'd');
      engine->ProcessLetter(L'e');
      const auto snapshot = engine->Snapshot();
      engine->Reset();
      if (snapshot.candidates.empty() || snapshot.candidates.front().text == L"de") {
        *error = "the Rime runtime did not load";
        return nullptr;
      }
    }
    return engine;
  }
#endif
#if defined(ZILIU_EVAL_CASSOTIS)
  if (name == L"cassotis") {
    const auto dir = runtime.value_or(ExecutableDirectory() / L"cassotis");
    // Each engine keeps its host transport alive; the factory can go out of scope.
    const auto factory = ziliu::cassotis::CreateEngineFactory(
        dir / L"ZiliuCassotisHost.exe", dir / L"dict_sc.db", dir / L"dict_tc.db",
        state / L"cassotis-user.db");
    const auto ready_by = std::chrono::steady_clock::now() + std::chrono::seconds(60);
    std::unique_ptr<Engine> engine;
    while (!(engine = factory(false)) && std::chrono::steady_clock::now() < ready_by) {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!engine) *error = "the Cassotis host did not become ready";
    return engine;
  }
#endif
  static_cast<void>(runtime);
  *error = "engine not available in this build";
  return nullptr;
}

int Usage() {
  std::cerr << "Usage: ZiliuEval --cases FILE [--engine rime|rime-frost|rime-wanxiang|cassotis|stub] [--runtime DIR]\n"
               "                 [--state DIR] [--report FILE.tsv] [--json FILE.json]\n";
  return 2;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  SetConsoleOutputCP(CP_UTF8);
  std::optional<fs::path> cases_path;
  std::wstring engine_name = L"rime";
  std::optional<fs::path> runtime;
  std::optional<fs::path> state_root;
  std::optional<fs::path> report_path;
  std::optional<fs::path> json_path;
  for (int i = 1; i < argc; ++i) {
    const std::wstring_view arg(argv[i]);
    if (i + 1 >= argc) return Usage();
    const std::wstring value(argv[++i]);
    if (arg == L"--cases") cases_path = value;
    else if (arg == L"--engine") engine_name = value;
    else if (arg == L"--runtime") runtime = value;
    else if (arg == L"--state") state_root = value;
    else if (arg == L"--report") report_path = value;
    else if (arg == L"--json") json_path = value;
    else return Usage();
  }
  if (!cases_path) return Usage();

  std::string error;
  std::ifstream case_stream(*cases_path, std::ios::binary);
  const std::string case_text((std::istreambuf_iterator<char>(case_stream)), {});
  const auto loaded = evaluation::LoadCases(case_text);
  if (!case_stream && case_text.empty()) {
    std::cerr << "Invalid case file: cannot open\n";
    return 2;
  }
  if (!loaded.error.empty()) {
    std::cerr << "Invalid case file: " << loaded.error << "\n";
    return 2;
  }
  const auto* cases = &loaded.cases;

  // A brand-new directory every run: no learned data from a previous run or
  // from the user's profile can influence the score.
  // Absolute: the engine host child process may run in another directory.
  const auto base = fs::absolute(state_root.value_or(fs::temp_directory_path() / L"ziliu-eval"));
  const auto state = base / (std::to_wstring(GetCurrentProcessId()) + L"-" +
                             std::to_wstring(GetTickCount64()));
  std::error_code fs_error;
  if (!fs::create_directories(state, fs_error) || fs_error) {
    std::cerr << "Cannot create the disposable state directory.\n";
    return 1;
  }

  const auto engine = CreateEngine(engine_name, state, runtime, &error);
  if (!engine) {
    std::cerr << "Engine unavailable: " << error << "\n";
    return 1;
  }
  evaluation::Prepare(*engine);

  evaluation::Tally total;
  std::map<std::string, evaluation::Tally> by_category;
  std::string report = "id\tcategory\tpinyin\texpected\trank\tfirst\ttop3\n";
  const auto started = std::chrono::steady_clock::now();
  for (const auto& sample : *cases) {
    const auto outcome =
        evaluation::Run(*engine, sample.left_context, sample.pinyin, sample.expected);
    total.Add(outcome);
    by_category[sample.category].Add(outcome);
    std::string top3;
    for (std::size_t i = 0; i < outcome.top.size() && i < 3; ++i) {
      if (i) top3 += " / ";
      top3 += Clean(outcome.top[i]);
    }
    report += sample.id + "\t" + sample.category + "\t" + Clean(sample.pinyin) + "\t" +
              Clean(sample.expected) + "\t" +
              (outcome.declined ? std::string("declined") : std::to_string(outcome.rank)) +
              "\t" + (outcome.top.empty() ? std::string() : Clean(outcome.top.front())) + "\t" +
              top3 + "\n";
  }
  const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - started)
                           .count();

  const std::string engine_utf8 = ToUtf8(engine_name);
  std::ostringstream text;
  text << "engine " << engine_utf8 << ": " << total.cases << " cases, top1 " << total.top1
       << " (" << Rate(total.top1, total.cases) << "), top3 " << total.top3 << " ("
       << Rate(total.top3, total.cases) << "), first page " << total.page << " ("
       << Rate(total.page, total.cases) << "), " << elapsed << " ms\n";
  for (const auto& [category, tally] : by_category) {
    text << "  " << category << ": " << tally.top1 << "/" << tally.cases << " top1 ("
         << Rate(tally.top1, tally.cases) << "), top3 " << tally.top3 << "/" << tally.cases
         << "\n";
  }
  std::cout << text.str();

  std::string json = "{\n  \"schema\": \"ziliu.eval-result.v1\",\n  \"engine\": \"" +
                     engine_utf8 + "\",\n  \"cases\": " + std::to_string(total.cases) +
                     ",\n  \"top1\": " + std::to_string(total.top1) +
                     ",\n  \"top1_rate\": " + Rate(total.top1, total.cases) +
                     ",\n  \"top3_rate\": " + Rate(total.top3, total.cases) +
                     ",\n  \"first_page_rate\": " + Rate(total.page, total.cases) +
                     ",\n  \"by_category\": {";
  bool first = true;
  for (const auto& [category, tally] : by_category) {
    json += std::string(first ? "\n" : ",\n") + "    \"" + category + "\": {\"cases\": " +
            std::to_string(tally.cases) + ", \"top1\": " + std::to_string(tally.top1) +
            ", \"top1_rate\": " + Rate(tally.top1, tally.cases) + "}";
    first = false;
  }
  json += "\n  }\n}\n";

  const auto write = [](const fs::path& path, const std::string& contents) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    return stream.good();
  };
  if ((report_path && !write(*report_path, report)) || (json_path && !write(*json_path, json))) {
    std::cerr << "Cannot write the report.\n";
    return 1;
  }
  return 0;
}
