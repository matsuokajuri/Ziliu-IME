#include "ziliu/core/session_host.h"

#include <algorithm>
#include <chrono>
#include <cwctype>
#include <limits>
#include <optional>
#include <utility>

namespace ziliu::core {

namespace {

std::uint64_t SteadyMilliseconds() {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
}

// The last group that contains the chosen text: with a context, Cassotis
// scores the plain view first and decides on the context view afterwards.
std::optional<RankingGroup> PickRankingGroup(std::vector<RankingGroup>& groups,
                                             std::wstring_view chosen) {
  if (chosen.empty()) return std::nullopt;
  for (auto it = groups.rbegin(); it != groups.rend(); ++it) {
    for (const auto& row : it->rows) {
      if (row.text == chosen) return std::move(*it);
    }
  }
  return std::nullopt;
}

std::uint32_t ClampToU32(std::uint64_t value) {
  return static_cast<std::uint32_t>(
      std::min<std::uint64_t>(value, std::numeric_limits<std::uint32_t>::max()));
}

}  // namespace

SessionHost::SessionHost(EngineFactory engine_factory)
    : engine_factory_(std::move(engine_factory)) {}

void SessionHost::SetUsageObserver(UsageObserver observer, MonotonicClock clock) {
  usage_observer_ = std::move(observer);
  clock_ = clock ? std::move(clock) : MonotonicClock(SteadyMilliseconds);
}

void SessionHost::SetHasInput(Session& session, bool has_input) noexcept {
  if (session.has_input == has_input) return;
  session.has_input = has_input;
  if (has_input) {
    composing_sessions_.fetch_add(1);
  } else {
    composing_sessions_.fetch_sub(1);
  }
}

void SessionHost::TrackKey(Session& session, wchar_t key) {
  if (!session.composing) {
    session.composing = true;
    ++session.composition;
    session.keys.clear();
    session.backspaces = 0;
    session.page = 0;
    session.left_context_length = std::exchange(session.pending_left_context_length, 0);
    session.started_ms = clock_();
  }
  if (session.keys.size() < usage::kMaximumKeys) {
    session.keys.push_back(key == L'\'' ? key : static_cast<wchar_t>(std::towlower(key)));
  }
}

void SessionHost::Emit(std::uint64_t session_id, Session& session, usage::EventKind kind,
                       const CompositionSnapshot& before, std::uint32_t index,
                       std::wstring chosen, std::wstring commit, bool partial,
                       std::optional<RankingGroup> ranking) {
  usage::Event event;
  event.session = session_id;
  event.composition = session.composition;
  event.kind = kind;
  event.keys = session.keys;
  event.preedit = before.preedit;
  event.page = session.page;
  event.index = index;
  event.page_size = session.page_size;
  event.chosen = std::move(chosen);
  event.commit = std::move(commit);
  event.partial = partial;
  event.backspaces = session.backspaces;
  event.left_context_length = session.left_context_length;
  const auto now = clock_();
  event.duration_ms = ClampToU32(now >= session.started_ms ? now - session.started_ms : 0);
  event.traditional = session.traditional;
  const auto count = std::min(before.candidates.size(), usage::kMaximumLoggedCandidates);
  event.candidates.reserve(count);
  for (std::size_t i = 0; i < count; ++i) {
    event.candidates.push_back(before.candidates[i].text);
  }
  event.ranking = std::move(ranking);
  usage_observer_(std::move(event));
}

std::uint64_t SessionHost::CreateSession(bool restricted) {
  // Unsigned increment below can reach zero only after issuing UINT64_MAX.
  // Exhaustion is terminal for this host: never reuse a closed session's ID.
  if (next_session_id_ == 0) {
    return 0;
  }
  auto engine = engine_factory_ ? engine_factory_(restricted) : nullptr;
  if (engine == nullptr) {
    return 0;
  }
  const std::uint64_t session_id = next_session_id_++;
  sessions_.emplace(session_id, Session(std::move(engine), restricted));
  return session_id;
}

ipc::Response SessionHost::Handle(const ipc::Request& request) {
  last_request_ms_.store(SteadyMilliseconds());
  ipc::Response response;
  response.request_id = request.request_id;
  response.session_id = request.session_id;

  if (request.command == ipc::Command::kPing) {
    return response;
  }
  if (request.command == ipc::Command::kCreateSession) {
    if (request.session_id != 0 || request.value > 1) {
      response.status = ipc::Status::kInvalidRequest;
      return response;
    }
    response.session_id = CreateSession(request.value != 0);
    if (response.session_id == 0) {
      response.status = ipc::Status::kInternalError;
    } else {
      const Session& session = sessions_.at(response.session_id);
      response.input_revision = session.input_revision;
      response.candidate_revision = session.candidate_revision;
      response.dictionary_epoch = session.engine->DictionaryEpoch();
    }
    return response;
  }

  const auto found = sessions_.find(request.session_id);
  if (found == sessions_.end()) {
    response.status = ipc::Status::kSessionNotFound;
    return response;
  }
  Session& session = found->second;
  Engine& engine = *session.engine;
  if (request.command != ipc::Command::kCloseSession && !engine.Healthy()) {
    SetHasInput(session, false);
    sessions_.erase(found);
    response.status = ipc::Status::kSessionNotFound;
    return response;
  }
  if (request.command == ipc::Command::kGetSessionState) {
    if (request.value != 0 || !request.theme_id.empty() || !request.resource.empty() ||
        request.point_x != 0 || request.point_y != 0) {
      response.status = ipc::Status::kInvalidRequest;
      return response;
    }
    response.input_revision = session.input_revision;
    response.candidate_revision = session.candidate_revision;
    response.dictionary_epoch = engine.DictionaryEpoch();
    return response;
  }
  const bool tracking = Tracking(session);
  // A selection is reported after the engine has run, once it is known whether
  // the composition continues (partial selection).
  struct PendingSelection {
    CompositionSnapshot before;
    std::uint32_t index = 0;
    std::wstring chosen;
    std::wstring commit;
    std::optional<RankingGroup> ranking;
  };
  std::optional<PendingSelection> pending_selection;
  const auto advance_revisions = [&session](bool input_changed) {
    static_cast<void>(AdvanceSessionRevisions(&session.input_revision,
                                              &session.candidate_revision,
                                              input_changed));
  };

  switch (request.command) {
    case ipc::Command::kCloseSession:
      SetHasInput(session, false);
      sessions_.erase(found);
      return response;
    case ipc::Command::kReset:
      advance_revisions(true);
      if (tracking && session.composing) {
        const auto before = engine.Snapshot();
        if (!before.empty()) {
          Emit(request.session_id, session, usage::EventKind::kCancel, before, 0, {}, {}, false);
        }
      }
      engine.Reset();
      response.consumed = true;
      break;
    case ipc::Command::kInputLetter: {
      if (request.value > static_cast<std::uint32_t>(WCHAR_MAX)) {
        response.status = ipc::Status::kInvalidRequest;
        return response;
      }
      const auto letter = static_cast<wchar_t>(request.value);
      if (std::iswalpha(letter) != 0) {
        advance_revisions(true);
        response.consumed = engine.ProcessLetter(letter);
        if (tracking && response.consumed) TrackKey(session, letter);
      }
      break;
    }
    case ipc::Command::kBackspace:
      advance_revisions(true);
      response.consumed = engine.Backspace();
      if (tracking && response.consumed && session.composing) {
        ++session.backspaces;
        if (!session.keys.empty()) session.keys.pop_back();
      }
      break;
    case ipc::Command::kPageUp:
      advance_revisions(false);
      response.consumed = engine.PageUp();
      if (response.consumed && session.page > 0) --session.page;
      break;
    case ipc::Command::kPageDown:
      advance_revisions(false);
      response.consumed = engine.PageDown();
      if (response.consumed) ++session.page;
      break;
    case ipc::Command::kSetCandidatePageSize:
      if (request.value == 0 || request.value > ipc::kMaximumCandidatesPerPage) {
        response.status = ipc::Status::kInvalidRequest;
        return response;
      }
      advance_revisions(false);
      engine.SetCandidatePageSize(request.value);
      session.page_size = request.value;
      response.consumed = true;
      break;
    case ipc::Command::kSetCandidateWindowPageCount:
      if (request.value == 0 || request.value > ipc::kMaximumCandidateWindowPages) {
        response.status = ipc::Status::kInvalidRequest;
        return response;
      }
      advance_revisions(false);
      engine.SetCandidateWindowPageCount(request.value);
      response.consumed = true;
      break;
    case ipc::Command::kSetTraditional:
      advance_revisions(false);
      engine.SetTraditional(request.value != 0);
      session.traditional = request.value != 0;
      response.consumed = true;
      break;
    case ipc::Command::kSetChineseCandidatesOnly:
      advance_revisions(false);
      engine.SetChineseCandidatesOnly(request.value != 0);
      response.consumed = true;
      break;
    case ipc::Command::kSetLeftContext:
      // Restricted fields must never feed document text to an engine, even if
      // a client misbehaves; drop it instead of failing the session.
      if (session.restricted) {
        response.consumed = false;
        break;
      }
      advance_revisions(false);
      engine.SetLeftContext(request.left_context);
      // Only the length is kept for the usage log; the text is never stored.
      session.pending_left_context_length = ClampToU32(request.left_context.size());
      response.consumed = true;
      break;
    case ipc::Command::kInputSeparator:
      advance_revisions(true);
      response.consumed = engine.ProcessSeparator();
      if (tracking && response.consumed && session.composing) TrackKey(session, L'\'');
      break;
    case ipc::Command::kSelectCandidate: {
      advance_revisions(true);
      std::optional<CompositionSnapshot> before;
      std::vector<RankingGroup> groups;
      if (tracking && session.composing) {
        before = engine.Snapshot();
        groups = engine.LastRankingGroups();
      }
      auto selection = engine.Select(request.value);
      if (before.has_value() && selection.consumed) {
        std::wstring chosen = request.value < before->candidates.size()
                                  ? before->candidates[request.value].text
                                  : std::wstring();
        auto ranking = PickRankingGroup(groups, chosen);
        pending_selection = PendingSelection{std::move(*before), request.value,
                                             std::move(chosen), selection.commit,
                                             std::move(ranking)};
      }
      response.consumed = selection.consumed;
      response.commit = std::move(selection.commit);
      break;
    }
    case ipc::Command::kPing:
    case ipc::Command::kCreateSession:
      break;
    case ipc::Command::kGetSettings:
    case ipc::Command::kGetThemeResource:
    case ipc::Command::kOpenQuickMenu:
    case ipc::Command::kRunMenuAction:
    case ipc::Command::kGetSessionState:
      response.status = ipc::Status::kUnsupported;
      return response;
    default:
      response.status = ipc::Status::kUnsupported;
      return response;
  }
  response.input_revision = session.input_revision;
  response.candidate_revision = session.candidate_revision;
  auto versioned = engine.SnapshotWithDictionaryEpoch();
  response.snapshot = std::move(versioned.snapshot);
  response.dictionary_epoch = versioned.dictionary_epoch;
  SetHasInput(session, !response.snapshot.empty());
  if (tracking) {
    const bool continues = !response.snapshot.empty();
    if (pending_selection.has_value()) {
      Emit(request.session_id, session, usage::EventKind::kSelect, pending_selection->before,
           pending_selection->index, std::move(pending_selection->chosen),
           std::move(pending_selection->commit), continues,
           std::move(pending_selection->ranking));
      session.page = 0;
    }
    if (!continues) session.composing = false;
  }
  return response;
}

}  // namespace ziliu::core
