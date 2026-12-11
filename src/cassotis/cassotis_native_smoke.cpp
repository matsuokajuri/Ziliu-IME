#include "cassotis_engine.h"

#include <array>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <string_view>
#include <thread>

#include <Windows.h>

namespace {
using namespace std::chrono_literals;

struct Case {
  std::wstring_view input;
  std::wstring_view expected;
};

int Error(const char* reason) {
  std::cerr << reason << '\n';
  return 1;
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
  if (argc != 3) return Error("Expected runtime and disposable test-state paths.");
  const auto runtime = std::filesystem::path(argv[1]);
  const auto folder = std::filesystem::path(argv[2]) /
      (std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
  std::error_code error;
  if (!std::filesystem::create_directories(folder, error) || error) {
    return Error("Could not create a unique disposable test-state directory.");
  }

  auto create = ziliu::cassotis::CreateEngineFactory(runtime / L"ZiliuCassotisHost.exe",
      runtime / L"dict_sc.db", runtime / L"dict_tc.db", folder / L"user.db");
  if (!create(true)) return Error("Private-input engine unavailable.");

  const auto ready_by = std::chrono::steady_clock::now() + 13s;
  std::unique_ptr<ziliu::core::Engine> engine;
  while (!(engine = create(false)) && std::chrono::steady_clock::now() < ready_by) {
    std::this_thread::sleep_for(20ms);
  }
  if (!engine) return Error("Native child did not become ready.");

  constexpr std::array cases{
      Case{L"nihao", L"你好"}, Case{L"nh", L"你好"}, Case{L"nih", L"你好"},
      Case{L"jintiantianqizhenhao", L"今天天气真好"}};
  for (std::size_t index = 0; index < cases.size(); ++index) {
    engine->Reset();
    for (auto letter : cases[index].input) {
      if (!engine->ProcessLetter(letter)) {
        std::cerr << "Native engine declined key in fixture " << index << '\n';
        return 1;
      }
    }
    const auto candidates = engine->Snapshot().candidates;
    if (candidates.empty() || candidates.front().text != cases[index].expected) {
      std::cerr << "Unexpected first candidate in fixture " << index << '\n';
      return 1;
    }
    const auto selected = engine->Select(0);
    if (!selected.consumed || selected.commit != cases[index].expected) {
      std::cerr << "Unexpected native commit in fixture " << index << '\n';
      return 1;
    }
  }
  std::cout << "Native Windows Broker adapter received candidates and committed "
            << cases.size() << " fixtures.\n";
  return 0;
}
