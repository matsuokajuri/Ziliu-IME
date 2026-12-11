#include "cassotis_engine.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <thread>

#include <Windows.h>
#include <TlHelp32.h>

// Headless adapter smoke test. It starts only private ZiliuCassotisHost.exe
// children with a disposable user dictionary; it never opens a window, sends
// keyboard input to the desktop, registers an input method or reads the real
// user profile. The only processes it terminates are its own children.
namespace {
using namespace std::chrono_literals;
using Engine = ziliu::core::Engine;
using Factory = ziliu::core::SessionHost::EngineFactory;

struct Case {
  std::wstring_view input;
  std::wstring_view expected;
};

int Error(const char* reason) {
  std::cerr << "FAILED: " << reason << '\n';
  return 1;
}

std::unique_ptr<Engine> WaitForEngine(const Factory& create, bool restricted) {
  const auto ready_by = std::chrono::steady_clock::now() + 45s;
  std::unique_ptr<Engine> engine;
  while (!(engine = create(restricted)) && std::chrono::steady_clock::now() < ready_by) {
    std::this_thread::sleep_for(20ms);
  }
  return engine;
}

bool Type(Engine& engine, std::wstring_view input) {
  for (auto letter : input) {
    if (!engine.ProcessLetter(letter)) return false;
  }
  return true;
}

bool CommitsFirst(Engine& engine, const Case& sample) {
  engine.Reset();
  if (!Type(engine, sample.input)) return false;
  const auto candidates = engine.Snapshot().candidates;
  if (candidates.empty() || candidates.front().text != sample.expected) return false;
  const auto selected = engine.Select(0);
  return selected.consumed && selected.commit == sample.expected;
}

std::string Utf8(std::wstring_view text) {
  if (text.empty()) return {};
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                                       nullptr, 0, nullptr, nullptr);
  std::string out(static_cast<std::size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size,
                      nullptr, nullptr);
  return out;
}

std::wstring TopCandidates(Engine& engine, std::wstring_view left, std::wstring_view input) {
  engine.Reset();
  engine.SetLeftContext(left);
  if (!Type(engine, input)) return L"<declined>";
  std::wstring out;
  const auto candidates = engine.Snapshot().candidates;
  for (std::size_t i = 0; i < candidates.size() && i < 5; ++i) {
    if (i) out += L' ';
    out += candidates[i].text;
  }
  engine.Reset();
  return out;
}

int KillOwnHostChildren() {
  const DWORD self = GetCurrentProcessId();
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return 0;
  int killed = 0;
  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
    if (entry.th32ParentProcessID != self ||
        _wcsicmp(entry.szExeFile, L"ZiliuCassotisHost.exe") != 0) continue;
    HANDLE child = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, entry.th32ProcessID);
    if (!child) continue;
    if (TerminateProcess(child, 9)) {
      WaitForSingleObject(child, 5000);
      ++killed;
    }
    CloseHandle(child);
  }
  CloseHandle(snapshot);
  return killed;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc != 3) return Error("Expected runtime and disposable test-state paths.");
  SetConsoleOutputCP(CP_UTF8);
  const auto runtime = std::filesystem::path(argv[1]);
  const auto folder = std::filesystem::path(argv[2]) /
      (std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  std::error_code error;
  if (!std::filesystem::create_directories(folder, error) || error) {
    return Error("Could not create a unique disposable test-state directory.");
  }

  const auto create = ziliu::cassotis::CreateEngineFactory(runtime / L"ZiliuCassotisHost.exe",
      runtime / L"dict_sc.db", runtime / L"dict_tc.db", folder / L"user.db");
  const auto started = std::chrono::steady_clock::now();
  auto engine = WaitForEngine(create, false);
  if (!engine) return Error("Native child did not become ready.");
  std::cout << "ordinary host ready after "
            << std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - started).count() << " ms\n";

  constexpr std::array cases{
      Case{L"nihao", L"你好"}, Case{L"nh", L"你好"}, Case{L"nih", L"你好"},
      Case{L"jintiantianqizhenhao", L"今天天气真好"}};
  for (const auto& sample : cases) {
    if (!CommitsFirst(*engine, sample)) return Error("ordinary fixture did not commit the expected first candidate");
  }

  // Dictionary generation: available while idle, advances across a commit.
  const auto epoch_before = engine->DictionaryEpoch();
  if (epoch_before == 0 || (epoch_before & 1U) != 0) return Error("idle dictionary epoch unavailable");
  if (!CommitsFirst(*engine, cases[0])) return Error("epoch fixture commit failed");
  const auto epoch_after = engine->DictionaryEpoch();
  if (epoch_after <= epoch_before) return Error("dictionary epoch did not advance after learning");
  const auto paired = engine->SnapshotWithDictionaryEpoch();
  if (paired.dictionary_epoch == 0) return Error("snapshot is not labelled with its generation");

  // Left context reaches the engine (ranking itself is upstream's decision).
  const auto car = TopCandidates(*engine, L"我的汽车快没油了，得先去加满", L"youxiang");
  const auto mail = TopCandidates(*engine, L"请把合同扫描后发到我的电子", L"youxiang");
  const auto none = TopCandidates(*engine, L"", L"youxiang");
  if (car.empty() || mail.empty() || none.empty() || car == L"<declined>" || mail == L"<declined>")
    return Error("left-context fixture produced no candidates");
  std::cout << "youxiang | car context: " << Utf8(car) << "\n"
            << "youxiang | mail context: " << Utf8(mail) << "\n"
            << "youxiang | no context: " << Utf8(none) << "\n";
  // Pinned upstream 2.8.0 ranks 油箱/邮箱 first for these contexts; at minimum
  // the two contexts must not produce the same order, or context never arrived.
  if (car == mail) return Error("left context had no effect on ranking");

  // Restricted fields: real engine in a separate host without user dictionary.
  auto restricted = WaitForEngine(create, true);
  if (!restricted) return Error("restricted (no-learning) host did not become ready");
  if (!CommitsFirst(*restricted, cases[0])) return Error("restricted host did not commit 你好");
  restricted->SetLeftContext(L"must be ignored");
  if (!CommitsFirst(*restricted, cases[1])) return Error("restricted host broke after left context");
  restricted.reset();

  // Crash recovery: kill our own children; the next request fails, the engine
  // reports itself unhealthy, and a fresh engine becomes available.
  const auto last_epoch = engine->DictionaryEpoch();
  if (KillOwnHostChildren() < 1) return Error("could not terminate the test's own host child");
  static_cast<void>(engine->ProcessLetter(L'n'));
  if (engine->Healthy()) return Error("engine stayed healthy after its host died");
  if (engine->DictionaryEpoch() != 0) return Error("dead engine still reports a dictionary epoch");
  const auto restart_began = std::chrono::steady_clock::now();
  auto revived = WaitForEngine(create, false);
  if (!revived) return Error("host was not restarted after failure");
  std::cout << "host restarted after "
            << std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - restart_began).count() << " ms\n";
  if (!CommitsFirst(*revived, cases[3])) return Error("restarted host did not commit the long sentence");
  if (revived->DictionaryEpoch() <= last_epoch)
    return Error("dictionary epoch was reused after restart");
  engine.reset();

  std::cout << "Native Windows Broker adapter passed ordinary, restricted, epoch, "
               "left-context and restart checks.\n";
  return 0;
}
