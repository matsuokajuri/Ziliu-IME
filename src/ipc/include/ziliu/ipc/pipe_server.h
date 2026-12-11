#pragma once

#include "ziliu/core/session_host.h"
#include "ziliu/core/broker_instance.h"
#include "ziliu/ipc/pipe_client.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ziliu::ipc {

class PipeServer final {
 public:
  using SettingsProvider = std::function<std::optional<std::string>()>;
  using ThemeResourceProvider = std::function<std::optional<std::vector<std::byte>>(
      std::string_view theme_id, std::string_view resource, std::uint32_t offset)>;
  using QuickMenuProvider = std::function<bool(std::int32_t x, std::int32_t y)>;
  using MenuActionProvider = std::function<bool(std::uint32_t action)>;
  using InstanceIdProvider = std::function<core::BrokerInstanceId()>;
  explicit PipeServer(std::wstring pipe_name = kBrokerPipeName,
                      core::SessionHost::EngineFactory engine_factory =
                          core::CreateStubEngineForSession,
                      SettingsProvider settings_provider = {},
                      ThemeResourceProvider theme_resource_provider = {},
                      QuickMenuProvider quick_menu_provider = {},
                      MenuActionProvider menu_action_provider = {},
                      InstanceIdProvider instance_id_provider = {});

  PipeServer(const PipeServer&) = delete;
  PipeServer& operator=(const PipeServer&) = delete;

  // Must be called before Run(); the observer runs on the serving thread.
  void SetUsageObserver(core::SessionHost::UsageObserver observer) {
    session_host_.SetUsageObserver(std::move(observer));
  }

  // Thread-safe idle signals (see SessionHost).
  [[nodiscard]] std::uint64_t last_request_ms() const noexcept {
    return session_host_.last_request_ms();
  }
  [[nodiscard]] bool any_composing() const noexcept { return session_host_.any_composing(); }

  [[nodiscard]] int Run();
  void Stop();

 private:
  [[nodiscard]] bool ServeClient(void* pipe_handle);

  std::wstring pipe_name_;
  core::SessionHost session_host_;
  SettingsProvider settings_provider_;
  ThemeResourceProvider theme_resource_provider_;
  QuickMenuProvider quick_menu_provider_;
  MenuActionProvider menu_action_provider_;
  const core::BrokerInstanceId broker_instance_;
  std::atomic_bool stopping_ = false;
};

}  // namespace ziliu::ipc
