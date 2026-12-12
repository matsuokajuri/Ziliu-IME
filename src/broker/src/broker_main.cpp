#ifdef ZILIU_ENABLE_CASSOTIS
#include "cassotis_engine.h"
#include "cassotis_update.h"
#else
#include "ziliu/broker/rime_engine.h"
#endif
#include "ziliu/broker/usage_store.h"
#include "ziliu/core/settings.h"
#include "ziliu/core/theme_catalog.h"
#include "ziliu/ipc/pipe_server.h"

#include <windows.h>
#include <shellapi.h>

#include <array>
#include <algorithm>
#include <chrono>
#include <thread>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <string_view>
#include <vector>

namespace {

constexpr wchar_t kBrokerMutexName[] = L"Local\\Ziliu.Broker.Singleton.v1";

std::optional<std::filesystem::path> SettingsFilePath() {
  std::array<wchar_t, 32768> local_data{};
  const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local_data.data(),
                                               static_cast<DWORD>(local_data.size()));
  if (length == 0 || length >= local_data.size()) {
    return std::nullopt;
  }
  return std::filesystem::path(local_data.data()) / L"Ziliu" / L"settings.ini";
}

std::optional<std::string> ReadSettingsForClient() {
  // The client supplies no path. Only this user's canonical settings are exposed,
  // after PipeServer's same-user/session authentication and impersonation cleanup.
  const auto path = SettingsFilePath();
  if (!path.has_value()) {
    return std::nullopt;
  }
  std::error_code error;
  if (!std::filesystem::exists(*path, error)) {
    if (error) {
      return std::nullopt;
    }
    return ziliu::core::SerializeSettings({});
  }
  std::ifstream stream(*path, std::ios::binary);
  if (!stream) {
    return std::nullopt;
  }
  std::array<char, 16385> buffer{};
  stream.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
  if (stream.bad() || stream.gcount() == static_cast<std::streamsize>(buffer.size())) {
    return std::nullopt;
  }
  return ziliu::core::SerializeSettings(ziliu::core::ParseSettings(
      std::string_view(buffer.data(), static_cast<std::size_t>(stream.gcount()))));
}

std::optional<std::vector<std::byte>> ReadActiveThemeResource(
    std::string_view theme_id, std::string_view resource, std::uint32_t offset) {
  const auto settings_text = ReadSettingsForClient();
  if (!settings_text.has_value() ||
      ziliu::core::ParseSettings(*settings_text).active_theme_id != theme_id ||
      (!resource.empty() && !ziliu::core::IsSafeThemeAssetPath(resource))) {
    return std::nullopt;
  }
  std::array<wchar_t, 32768> local_data{};
  const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local_data.data(),
                                               static_cast<DWORD>(local_data.size()));
  if (length == 0 || length >= local_data.size()) {
    return std::nullopt;
  }
  const auto themes_directory = std::filesystem::path(local_data.data()) / L"Ziliu" / L"Themes";
  const auto installed = ziliu::core::LoadInstalledTheme(themes_directory, theme_id);
  if (!installed.has_value()) {
    return std::nullopt;
  }
  std::filesystem::path path = installed->directory;
  if (resource.empty()) {
    path /= L"manifest.json";
  } else {
    const auto relative = std::filesystem::path(std::u8string_view(
        reinterpret_cast<const char8_t*>(resource.data()), resource.size()));
    for (const auto& part : relative) {
      path /= part;
      std::error_code error;
      if (std::filesystem::is_symlink(std::filesystem::symlink_status(path, error)) || error) {
        return std::nullopt;
      }
    }
  }
  std::error_code error;
  const auto status = std::filesystem::symlink_status(path, error);
  if (error || !std::filesystem::is_regular_file(status) || std::filesystem::is_symlink(status)) {
    return std::nullopt;
  }
  const auto size = std::filesystem::file_size(path, error);
  const std::size_t limit = resource.empty() ? ziliu::core::kMaximumThemeManifestBytes
                                              : ziliu::core::kMaximumThemeAssetBytes;
  if (error || size > limit || offset > size) {
    return std::nullopt;
  }
  const auto count = static_cast<std::size_t>(std::min<std::uintmax_t>(
      size - offset, ziliu::core::ipc::kMaximumThemeChunkBytes));
  std::vector<std::byte> bytes(count);
  if (count == 0) {
    return bytes;
  }
  std::ifstream stream(path, std::ios::binary);
  if (!stream || !stream.seekg(offset) ||
      !stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(count))) {
    return std::nullopt;
  }
  return bytes;
}

bool OpenQuickMenuForClient(std::int32_t x, std::int32_t y) {
  std::array<wchar_t, 32768> module_path{};
  const DWORD length = GetModuleFileNameW(nullptr, module_path.data(),
                                          static_cast<DWORD>(module_path.size()));
  if (length == 0 || length >= module_path.size()) {
    return false;
  }
  const auto directory = std::filesystem::path(module_path.data()).parent_path();
  const auto settings = directory / L"ZiliuSettings.exe";
  std::error_code error;
  if (!std::filesystem::is_regular_file(settings, error) || error) {
    return false;
  }
  const std::wstring arguments =
      L"--quick-menu --x " + std::to_wstring(x) + L" --y " + std::to_wstring(y);
  const HINSTANCE launched = ShellExecuteW(nullptr, L"open", settings.c_str(),
                                           arguments.c_str(), directory.c_str(), SW_SHOWNORMAL);
  return reinterpret_cast<INT_PTR>(launched) > 32;
}

bool RunMenuActionForClient(std::uint32_t action) {
  if (action == 1) {
    const auto path = SettingsFilePath();
    const auto contents = ReadSettingsForClient();
    if (!path.has_value() || !contents.has_value()) {
      return false;
    }
    auto settings = ziliu::core::ParseSettings(*contents);
    settings.character_set = settings.character_set == ziliu::core::CharacterSet::kSimplified
                                 ? ziliu::core::CharacterSet::kTraditional
                                 : ziliu::core::CharacterSet::kSimplified;
    std::error_code error;
    std::filesystem::create_directories(path->parent_path(), error);
    if (error) {
      return false;
    }
    auto temporary = *path;
    temporary += L".broker.tmp";
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    const auto serialized = ziliu::core::SerializeSettings(settings);
    stream.write(serialized.data(), static_cast<std::streamsize>(serialized.size()));
    stream.flush();
    const bool written = stream.good();
    stream.close();
    if (!written || stream.fail() ||
        !MoveFileExW(temporary.c_str(), path->c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
      std::filesystem::remove(temporary, error);
      return false;
    }
    return true;
  }
  if (action == 2) {
    std::array<wchar_t, 32768> module_path{};
    const DWORD length = GetModuleFileNameW(nullptr, module_path.data(),
                                            static_cast<DWORD>(module_path.size()));
    if (length == 0 || length >= module_path.size()) {
      return false;
    }
    const auto directory = std::filesystem::path(module_path.data()).parent_path();
    const auto executable = directory / L"ZiliuSettings.exe";
    std::error_code error;
    if (!std::filesystem::is_regular_file(executable, error) || error) {
      return false;
    }
    const HINSTANCE launched = ShellExecuteW(nullptr, L"open", executable.c_str(), nullptr,
                                             directory.c_str(), SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(launched) > 32;
  }
  return false;
}

#ifdef ZILIU_ENABLE_CASSOTIS
namespace update = ziliu::cassotis::update;

ziliu::cassotis::Backend g_backend;

ziliu::core::SessionHost::EngineFactory BrokerEngineFactory() {
  std::array<wchar_t, 32768> executable{};
  const DWORD length = GetModuleFileNameW(nullptr, executable.data(),
                                          static_cast<DWORD>(executable.size()));
  if (length == 0 || length >= executable.size()) {
    return {};
  }
  const auto paths = update::DefaultPaths();
  if (!paths.has_value()) {
    return {};
  }
  // An update staged while no Broker ran is installed before the host starts.
  ziliu::cassotis::HostOptions options;
  options.personal_ranker = paths->active_ranker();
  const auto installed = update::InstallPending(*paths);
  if (installed.ok) options.user_patch = installed.patch;
  const auto runtime = std::filesystem::path(executable.data()).parent_path() / L"cassotis";
  g_backend = ziliu::cassotis::CreateBackend(runtime / L"ZiliuCassotisHost.exe",
                                             runtime / L"dict_sc.db", runtime / L"dict_tc.db",
                                             paths->user_db(), std::move(options));
  return g_backend.factory;
}

// Installs updates staged by ZiliuUpdate while the Broker runs. It waits on a
// named event (no polling while nothing is pending), then for the user to be
// idle, and swaps the files while the ordinary host is stopped. A host that
// does not come back within a minute is rolled back automatically.
class UpdateInstaller final {
 public:
  explicit UpdateInstaller(const ziliu::ipc::PipeServer& server) : server_(server) {
    staged_ = CreateEventW(nullptr, FALSE, FALSE, update::kStagedEventName);
    stop_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (staged_ != nullptr && stop_ != nullptr && g_backend.restart_with) {
      thread_ = std::jthread([this] { Run(); });
    }
  }
  ~UpdateInstaller() {
    if (stop_ != nullptr) SetEvent(stop_);
    if (thread_.joinable()) thread_.join();
    if (staged_ != nullptr) CloseHandle(staged_);
    if (stop_ != nullptr) CloseHandle(stop_);
  }
  UpdateInstaller(const UpdateInstaller&) = delete;
  UpdateInstaller& operator=(const UpdateInstaller&) = delete;

 private:
  static constexpr std::uint64_t kIdleMilliseconds = 3 * 60 * 1000;

  void Run() {
    const HANDLE handles[] = {stop_, staged_};
    for (;;) {
      const auto paths = update::DefaultPaths();
      const bool pending =
          paths.has_value() && update::CheckPending(*paths) != update::Pending::kNone;
      // Only while something is pending: re-check once a minute for idleness.
      const DWORD wait = WaitForMultipleObjects(2, handles, FALSE, pending ? 60'000 : INFINITE);
      if (wait == WAIT_OBJECT_0) return;
      if (!pending && wait != WAIT_OBJECT_0 + 1) continue;
      if (!paths.has_value() || update::CheckPending(*paths) == update::Pending::kNone) continue;
      const auto now = static_cast<std::uint64_t>(
          std::chrono::duration_cast<std::chrono::milliseconds>(
              std::chrono::steady_clock::now().time_since_epoch())
              .count());
      const auto last = server_.last_request_ms();
      if (server_.any_composing() || (last != 0 && now - last < kIdleMilliseconds)) continue;
      Install(*paths);
    }
  }

  void Install(const update::Paths& paths) {
    const bool rollback = update::CheckPending(paths) == update::Pending::kRollback;
    update::InstallResult result;
    if (!g_backend.restart_with([&] {
          result = update::InstallPending(paths);
          return result.ok ? result.patch : std::filesystem::path{};
        })) {
      return;  // The host was busy; try again on the next idle check.
    }
    if (g_backend.wait_ready(60'000)) {
      if (result.ok && !result.patch.empty()) {
        std::error_code error;
        std::filesystem::remove(result.patch, error);  // Applied once; never again.
      }
      return;
    }
    if (rollback || !result.ok) return;  // Nothing better to go back to.
    update::AppendHistory(paths, "new host did not start; rolling back automatically");
    static_cast<void>(update::RequestRollback(paths));
    static_cast<void>(g_backend.restart_with([&] {
      static_cast<void>(update::Rollback(paths));
      return std::filesystem::path{};
    }));
  }

  const ziliu::ipc::PipeServer& server_;
  HANDLE staged_ = nullptr;
  HANDLE stop_ = nullptr;
  std::jthread thread_;
};
#else
// One process serves one scheme. When the setting names another one, the next
// new session ends this Broker, which then starts its successor; the TIP
// buffers the keys meanwhile, as it does for any Broker start.
ziliu::core::PinyinScheme g_scheme = ziliu::core::PinyinScheme::kIce;
ziliu::ipc::PipeServer* g_server = nullptr;
bool g_restart = false;

ziliu::core::PinyinScheme ConfiguredScheme() {
  const auto settings = ReadSettingsForClient();
  const auto scheme = settings.has_value() ? ziliu::core::ParseSettings(*settings).pinyin_scheme
                                           : g_scheme;
  return ziliu::broker::SchemeAvailable(scheme) ? scheme : ziliu::core::PinyinScheme::kIce;
}

ziliu::core::SessionHost::EngineFactory BrokerEngineFactory() {
  g_scheme = ConfiguredScheme();
  ziliu::broker::WarmUpEngineRuntime(g_scheme);
  return [](bool restricted) -> std::unique_ptr<ziliu::core::Engine> {
    if (g_server != nullptr && !g_server->any_composing() && ConfiguredScheme() != g_scheme) {
      g_restart = true;
      g_server->Stop();
      return nullptr;
    }
    return ziliu::broker::CreateEngine(restricted);
  };
}

void StartSuccessor() {
  std::array<wchar_t, 32768> path{};
  const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  if (length == 0 || length >= path.size()) return;
  std::wstring command = L"\"" + std::wstring(path.data(), length) + L"\"";
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process{};
  if (CreateProcessW(path.data(), command.data(), nullptr, nullptr, FALSE,
                     CREATE_NO_WINDOW | DETACHED_PROCESS, nullptr, nullptr, &startup, &process)) {
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
  }
}
#endif

int RunBroker() {
  HANDLE mutex = CreateMutexW(nullptr, TRUE, kBrokerMutexName);
  if (mutex == nullptr) {
    return 1;
  }
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    CloseHandle(mutex);
    return 0;
  }

  auto engine_factory = BrokerEngineFactory();
  if (!engine_factory) {
    CloseHandle(mutex);
    return 1;
  }
  ziliu::ipc::PipeServer server(ziliu::ipc::kBrokerPipeName, std::move(engine_factory),
                               ReadSettingsForClient, ReadActiveThemeResource,
                               OpenQuickMenuForClient, RunMenuActionForClient);
#ifdef ZILIU_ENABLE_CASSOTIS
  constexpr char kEngineName[] = "cassotis";
#else
  const std::string kEngineName =
      std::string("rime-") + ziliu::core::PinyinSchemeName(g_scheme);
  g_server = &server;
#endif
  // Only ordinary sessions report events (SessionHost drops restricted ones);
  // the writer encrypts and appends them off the serving thread.
  ziliu::broker::usage_store::Writer usage_writer(kEngineName, [] {
    const auto settings = ReadSettingsForClient();
    return settings.has_value() && ziliu::core::ParseSettings(*settings).usage_log;
  });
  server.SetUsageObserver(
      [&usage_writer](ziliu::core::usage::Event&& event) { usage_writer.Submit(std::move(event)); });
#ifdef ZILIU_ENABLE_CASSOTIS
  UpdateInstaller installer(server);
#endif
  const int result = server.Run();
  CloseHandle(mutex);
#ifndef ZILIU_ENABLE_CASSOTIS
  g_server = nullptr;
  if (g_restart) StartSuccessor();
#endif
  return result;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous_instance, wchar_t* command_line,
                    int show_command) {
  static_cast<void>(instance);
  static_cast<void>(previous_instance);
  static_cast<void>(command_line);
  static_cast<void>(show_command);
  return RunBroker();
}
