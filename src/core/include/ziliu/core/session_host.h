#pragma once

#include "ziliu/core/engine.h"
#include "ziliu/core/ipc_protocol.h"
#include "ziliu/core/usage_log.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>

namespace ziliu::core {

// Advance the generations for an engine operation. If either counter is
// unavailable or would overflow, both remain permanently unavailable.
[[nodiscard]] inline bool AdvanceSessionRevisions(std::uint64_t* input_revision,
                                                  std::uint64_t* candidate_revision,
                                                  bool input_changed) noexcept {
  if (input_revision == nullptr || candidate_revision == nullptr ||
      input_revision == candidate_revision ||
      *input_revision == 0 || *candidate_revision == 0 ||
      *candidate_revision == UINT64_MAX ||
      (input_changed && *input_revision == UINT64_MAX)) {
    if (input_revision != nullptr) {
      *input_revision = 0;
    }
    if (candidate_revision != nullptr) {
      *candidate_revision = 0;
    }
    return false;
  }
  if (input_changed) {
    ++*input_revision;
  }
  ++*candidate_revision;
  return true;
}

class SessionHost final {
 public:
  using EngineFactory = std::function<std::unique_ptr<Engine>(bool restricted)>;

  // Receives one usage event per selection or cancelled composition of an
  // ordinary session. Restricted sessions never produce events. Called on the
  // request thread: it must only enqueue, never block or touch the disk.
  using UsageObserver = std::function<void(usage::Event&&)>;
  // Monotonic milliseconds; injectable for deterministic tests.
  using MonotonicClock = std::function<std::uint64_t()>;

  explicit SessionHost(EngineFactory engine_factory = CreateStubEngineForSession);

  void SetUsageObserver(UsageObserver observer, MonotonicClock clock = {});

  [[nodiscard]] ipc::Response Handle(const ipc::Request& request);
  [[nodiscard]] std::size_t session_count() const noexcept { return sessions_.size(); }

 private:
  struct Session final {
    Session(std::unique_ptr<Engine> value, bool is_restricted)
        : engine(std::move(value)), restricted(is_restricted) {}

    std::unique_ptr<Engine> engine;
    bool restricted = false;
    std::uint64_t input_revision = 1;
    std::uint64_t candidate_revision = 1;
    // Usage tracking for the current composition (ordinary sessions only).
    bool composing = false;
    std::uint64_t composition = 0;
    std::wstring keys;
    std::uint32_t backspaces = 0;
    std::uint32_t page = 0;
    std::uint32_t page_size = 5;
    std::uint32_t pending_left_context_length = 0;
    std::uint32_t left_context_length = 0;
    std::uint64_t started_ms = 0;
    bool traditional = false;
  };

  [[nodiscard]] std::uint64_t CreateSession(bool restricted);
  [[nodiscard]] bool Tracking(const Session& session) const noexcept {
    return usage_observer_ && !session.restricted;
  }
  void TrackKey(Session& session, wchar_t key);
  void Emit(std::uint64_t session_id, Session& session, usage::EventKind kind,
            const CompositionSnapshot& before, std::uint32_t index, std::wstring chosen,
            std::wstring commit, bool partial);

  EngineFactory engine_factory_;
  UsageObserver usage_observer_;
  MonotonicClock clock_;
  std::unordered_map<std::uint64_t, Session> sessions_;
  std::uint64_t next_session_id_ = 1;
};

}  // namespace ziliu::core
