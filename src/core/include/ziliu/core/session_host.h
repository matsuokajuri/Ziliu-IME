#pragma once

#include "ziliu/core/engine.h"
#include "ziliu/core/ipc_protocol.h"
#include "ziliu/core/usage_log.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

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

  // Receives one usage event per selection, ended composition, other commit or
  // deletion after a commit of an ordinary session. Restricted sessions never produce events. Called on the
  // request thread: it must only enqueue, never block or touch the disk.
  using UsageObserver = std::function<void(usage::Event&&)>;
  // Monotonic milliseconds; injectable for deterministic tests.
  using MonotonicClock = std::function<std::uint64_t()>;

  explicit SessionHost(EngineFactory engine_factory = CreateStubEngineForSession);

  void SetUsageObserver(UsageObserver observer, MonotonicClock clock = {});

  [[nodiscard]] ipc::Response Handle(const ipc::Request& request);
  [[nodiscard]] std::size_t session_count() const noexcept { return sessions_.size(); }

  // Thread-safe idle signals for background maintenance (e.g. swapping in a
  // verified engine update): monotonic time of the last request, and whether
  // any session currently has uncommitted input.
  [[nodiscard]] std::uint64_t last_request_ms() const noexcept { return last_request_ms_.load(); }
  [[nodiscard]] bool any_composing() const noexcept { return composing_sessions_.load() != 0; }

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
    std::size_t preedit_letters = 0;  // In the preedit after the last request.
    std::uint32_t page = 0;
    std::uint32_t page_size = 5;
    std::uint32_t pending_left_context_length = 0;
    std::uint32_t left_context_length = 0;
    std::uint64_t started_ms = 0;
    bool traditional = false;
    std::vector<usage::Step> steps;  // Since the composition's previous event.
    std::uint32_t dropped_steps = 0;
    std::vector<std::wstring> shown;  // Candidate page after the last step.
    // The end of what this session committed, newest last, bounded. A reported
    // deletion is logged with its text only if it matches this trail.
    struct Committed {
      std::uint64_t id = 0;
      usage::TextOrigin origin = usage::TextOrigin::kCandidate;
      std::uint64_t composition = 0;
      std::wstring text;
    };
    std::vector<Committed> committed;
    std::uint64_t last_commit_id = 0;
    bool edits_observed = false;
    bool has_input = false;  // Preedit pending after the last request (all sessions).
  };

  [[nodiscard]] std::uint64_t CreateSession(bool restricted);
  [[nodiscard]] bool Tracking(const Session& session) const noexcept {
    return usage_observer_ && !session.restricted;
  }
  void TrackKey(Session& session, wchar_t key);
  void TrackStep(Session& session, usage::StepKind kind, std::uint32_t value,
                 const CompositionSnapshot& shown);
  static void RememberCommit(Session& session, usage::TextOrigin origin, std::wstring_view text);
  // kReportEdit: false when the request is malformed.
  [[nodiscard]] bool TrackEdit(std::uint64_t session_id, Session& session,
                               const ipc::Request& request);
  void Emit(std::uint64_t session_id, Session& session, usage::EventKind kind,
            const CompositionSnapshot& before, std::uint32_t index, std::wstring chosen,
            std::wstring commit, bool partial,
            std::optional<RankingGroup> ranking = std::nullopt);

  EngineFactory engine_factory_;
  void SetHasInput(Session& session, bool has_input) noexcept;

  UsageObserver usage_observer_;
  MonotonicClock clock_;
  std::atomic<std::uint64_t> last_request_ms_{0};
  std::atomic<std::size_t> composing_sessions_{0};
  std::unordered_map<std::uint64_t, Session> sessions_;
  std::uint64_t next_session_id_ = 1;
};

}  // namespace ziliu::core
