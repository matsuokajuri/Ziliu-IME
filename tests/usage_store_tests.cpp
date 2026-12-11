// Raw usage log storage: DPAPI round trip, owner-only directory, the user's
// on/off switch and retention. Uses a disposable directory under the build
// tree; never touches %LOCALAPPDATA%\Ziliu.
#include "ziliu/broker/usage_store.h"

#include <windows.h>
#include <aclapi.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace {

namespace fs = std::filesystem;
namespace store = ziliu::broker::usage_store;
namespace usage = ziliu::core::usage;

int failures = 0;

void Expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

usage::Event Sample(std::wstring chosen) {
  usage::Event event;
  event.session = 1;
  event.composition = 1;
  event.keys = L"youxiang";
  event.chosen = chosen;
  event.commit = chosen;
  event.index = 1;
  event.page_size = 5;
  event.candidates = {L"又想", chosen};
  return event;
}

bool DirectoryIsOwnerOnly(const fs::path& directory) {
  PACL dacl = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (GetNamedSecurityInfoW(directory.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                            nullptr, nullptr, &dacl, nullptr, &descriptor) != ERROR_SUCCESS) {
    return false;
  }
  SECURITY_DESCRIPTOR_CONTROL control = 0;
  DWORD revision = 0;
  const bool protected_dacl = GetSecurityDescriptorControl(descriptor, &control, &revision) &&
                              (control & SE_DACL_PROTECTED) != 0;
  const bool two_aces = dacl != nullptr && dacl->AceCount == 2;
  LocalFree(descriptor);
  return protected_dacl && two_aces;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: ziliu_usage_store_tests <disposable-directory>\n";
    return 2;
  }
  const fs::path root = fs::path(argv[1]) /
                        (std::to_string(GetCurrentProcessId()) + "-" +
                         std::to_string(GetTickCount64()));
  const fs::path directory = root / "UsageLog";

  // DPAPI round trip; a tampered line is rejected rather than misread.
  const auto line = store::Protect("z1\tsecret");
  Expect(line.has_value() && line->find("secret") == std::string::npos, "line is encrypted");
  Expect(line && store::Unprotect(*line) == std::optional<std::string>("z1\tsecret"),
         "line decrypts for the same user");
  if (line) {
    std::string tampered = *line;
    tampered[tampered.size() / 2] = tampered[tampered.size() / 2] == 'A' ? 'B' : 'A';
    Expect(!store::Unprotect(tampered).has_value(), "tampered line rejected");
  }

  Expect(store::EnsurePrivateDirectory(directory), "private directory created");
  Expect(DirectoryIsOwnerOnly(directory), "directory DACL is protected: user and SYSTEM only");
  Expect(store::EnsurePrivateDirectory(directory), "existing directory accepted");

  // Disabled: nothing is written.
  {
    store::Writer writer("cassotis", [] { return false; }, directory);
    writer.Submit(Sample(L"邮箱"));
    writer.Flush();
  }
  Expect(store::ListMonths(directory).empty(), "disabled log writes nothing");

  // Enabled: encrypted lines that decode back to the submitted events.
  {
    store::Writer writer("cassotis", [] { return true; }, directory);
    writer.Submit(Sample(L"邮箱"));
    writer.Submit(Sample(L"油箱"));
    writer.Flush();
  }
  const auto months = store::ListMonths(directory);
  Expect(months.size() == 1, "one month file written");
  if (months.size() == 1) {
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::system_clock::now().time_since_epoch())
                            .count();
    Expect(months[0] == store::LocalMonth(now_ms), "file named after the local month");
    std::ifstream raw(store::MonthFile(directory, months[0]), std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(raw)), {});
    Expect(bytes.find("youxiang") == std::string::npos &&
               bytes.find(usage::ToUtf8(L"邮箱")) == std::string::npos,
           "no plaintext on disk");
    const auto read = store::ReadMonth(directory, months[0]);
    Expect(read.rejected_lines == 0 && read.events.size() == 2, "both events read back");
    if (read.events.size() == 2) {
      Expect(read.events[0].chosen == L"邮箱" && read.events[1].chosen == L"油箱" &&
                 read.events[0].engine == "cassotis" && read.events[0].run != 0 &&
                 read.events[0].run == read.events[1].run && read.events[0].time_ms > 0,
             "writer stamps engine, run and time");
    }
  }

  // Retention: months at least kRetentionMonths old are deleted.
  for (const char* month : {"2026-01", "2026-06", "2026-07"}) {
    std::ofstream(store::MonthFile(directory, month)) << "x\n";
  }
  store::Prune(directory, "2026-12");
  const auto kept = store::ListMonths(directory);
  Expect(std::find(kept.begin(), kept.end(), "2026-01") == kept.end() &&
             std::find(kept.begin(), kept.end(), "2026-06") == kept.end() &&
             std::find(kept.begin(), kept.end(), "2026-07") != kept.end(),
         "old months pruned, recent kept");
  const auto garbage = store::ReadMonth(directory, "2026-07");
  Expect(garbage.events.empty() && garbage.rejected_lines == 1, "undecodable line counted");

  std::error_code error;
  fs::remove_all(root, error);
  if (failures != 0) {
    std::cerr << failures << " usage store test(s) failed\n";
    return EXIT_FAILURE;
  }
  std::cout << "usage store tests passed\n";
  return EXIT_SUCCESS;
}
