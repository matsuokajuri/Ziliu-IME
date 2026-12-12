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

std::vector<std::wstring> PageTexts(const CompositionSnapshot& snapshot) {
  std::vector<std::wstring> texts;
  const auto count = std::min(snapshot.candidates.size(), usage::kMaximumLoggedCandidates);
  texts.reserve(count);
  for (std::size_t i = 0; i < count; ++i) texts.push_back(snapshot.candidates[i].text);
  return texts;
}

std::size_t PreeditLetters(const CompositionSnapshot& snapshot) {
  return static_cast<std::size_t>(
      std::count_if(snapshot.preedit.begin(), snapshot.preedit.end(), [](wchar_t c) {
        return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z');
      }));
}

// Longer than the client's own trail, so every deletion it reports fits.
constexpr std::size_t kMaximumTrail = 4 * ipc::kMaximumEditCharacters;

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
    session.left_context_length = std::exchange(session.pending_left_context_length, 0);
    session.started_ms = clock_();
    session.steps.clear();
    session.dropped_steps = 0;
  }
  session.page = 0;  // New input always shows the first page again.
  if (session.keys.size() < usage::kMaximumKeys) {
    session.keys.push_back(key == L'\'' ? key : static_cast<wchar_t>(std::towlower(key)));
  }
}

void SessionHost::TrackStep(Session& session, usage::StepKind kind, std::uint32_t value,
                            const CompositionSnapshot& shown) {
  if (session.steps.size() >= usage::kMaximumSteps) {
    ++session.dropped_steps;
    return;
  }
  const auto now = clock_();
  usage::Step step{ClampToU32(now >= session.started_ms ? now - session.started_ms : 0), kind,
                   value, std::nullopt};
  auto page = PageTexts(shown);
  // Each event stands alone: its first step always carries the page.
  if (session.steps.empty() || page != session.shown) {
    step.candidates = page;
    session.shown = std::move(page);
  }
  session.steps.push_back(std::move(step));
}

void SessionHost::RememberCommit(Session& session, usage::TextOrigin origin,
                                 std::wstring_view text) {
  ++session.last_commit_id;
  if (text.empty()) return;
  session.committed.push_back(
      {session.last_commit_id, origin, session.composition, std::wstring(text)});
  std::size_t total = 0;
  for (const auto& entry : session.committed) total += entry.text.size();
  while (session.committed.size() > 1 && total > kMaximumTrail) {
    total -= session.committed.front().text.size();
    session.committed.erase(session.committed.begin());
  }
}

bool SessionHost::TrackEdit(std::uint64_t session_id, Session& session,
                            const ipc::Request& request) {
  const auto report = static_cast<ipc::EditReport>(request.value & 0xFFU);
  const std::size_t after_caret = request.value >> 8U;
  usage::Event event;
  event.session = session_id;
  event.composition = session.composition;
  event.page_size = session.page_size;
  event.traditional = session.traditional;
  event.edits_observed = true;
  switch (report) {
    case ipc::EditReport::kObserving:
      if (!request.edit_text.empty() || after_caret != 0) return false;
      session.edits_observed = true;
      return true;
    case ipc::EditReport::kPunctuation:
    case ipc::EditReport::kRawText: {
      if (request.edit_text.empty() || after_caret > request.edit_text.size()) return false;
      session.edits_observed = true;
      event.kind = usage::EventKind::kText;
      event.origin = report == ipc::EditReport::kPunctuation ? usage::TextOrigin::kPunctuation
                                                             : usage::TextOrigin::kRawText;
      event.commit = request.edit_text;
      RememberCommit(session, event.origin,
                     std::wstring_view(request.edit_text)
                         .substr(0, request.edit_text.size() - after_caret));
      event.commit_id = session.last_commit_id;
      break;
    }
    case ipc::EditReport::kDeletedVerified:
    case ipc::EditReport::kDeletedUnverified: {
      if (request.edit_text.empty() || after_caret != 0) return false;
      session.edits_observed = true;
      event.kind = usage::EventKind::kDelete;
      event.verified = report == ipc::EditReport::kDeletedVerified;
      // Only text this session committed may enter the log. Anything else is
      // counted without its text.
      if (!session.committed.empty() && session.committed.back().text.ends_with(request.edit_text)) {
        auto& last = session.committed.back();
        last.text.resize(last.text.size() - request.edit_text.size());
        event.commit = request.edit_text;
        event.commit_id = last.id;
        event.origin = last.origin;
        event.composition = last.composition;
        event.partial = !last.text.empty();
        if (last.text.empty()) session.committed.pop_back();
      } else {
        session.committed.clear();
      }
      break;
    }
    default:
      return false;
  }
  usage_observer_(std::move(event));
  return true;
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
  event.candidates = PageTexts(before);
  event.ranking = std::move(ranking);
  if (!event.commit.empty()) {
    RememberCommit(session, usage::TextOrigin::kCandidate, event.commit);
    event.commit_id = session.last_commit_id;
  }
  event.edits_observed = session.edits_observed;
  event.steps = std::exchange(session.steps, {});
  event.dropped_steps = std::exchange(session.dropped_steps, 0);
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
  const bool tracking = Tracking(session);
  const auto abandon = [&](const CompositionSnapshot& before) {
    if (tracking && session.composing) {
      Emit(request.session_id, session, usage::EventKind::kAbandon, before, 0, {}, {}, false);
      session.composing = false;
    }
  };
  if (request.command != ipc::Command::kCloseSession && !engine.Healthy()) {
    abandon({});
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
  if (request.command == ipc::Command::kReportEdit) {
    // Restricted sessions, and a Broker without a log, drop the report unread.
    response.consumed = tracking;
    if (tracking && !TrackEdit(request.session_id, session, request)) {
      response.consumed = false;
      response.status = ipc::Status::kInvalidRequest;
    }
    return response;
  }
  std::optional<std::pair<usage::StepKind, std::uint32_t>> step;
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
      if (tracking && session.composing) {
        abandon(engine.Healthy() ? engine.Snapshot() : CompositionSnapshot{});
      }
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
        if (tracking && response.consumed) {
          TrackKey(session, letter);
          step.emplace(usage::StepKind::kLetter, static_cast<std::uint32_t>(std::towlower(letter)));
        }
      }
      break;
    }
    case ipc::Command::kBackspace:
      advance_revisions(true);
      response.consumed = engine.Backspace();
      if (tracking && response.consumed && session.composing) {
        ++session.backspaces;
        session.page = 0;
        step.emplace(usage::StepKind::kBackspace, 0);
      }
      break;
    case ipc::Command::kPageUp:
      advance_revisions(false);
      response.consumed = engine.PageUp();
      if (response.consumed && session.page > 0) --session.page;
      if (response.consumed) step.emplace(usage::StepKind::kPageUp, session.page);
      break;
    case ipc::Command::kPageDown:
      advance_revisions(false);
      response.consumed = engine.PageDown();
      if (response.consumed) {
        ++session.page;
        step.emplace(usage::StepKind::kPageDown, session.page);
      }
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
      if (tracking && response.consumed && session.composing) {
        TrackKey(session, L'\'');
        step.emplace(usage::StepKind::kSeparator, 0);
      }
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
        step.emplace(usage::StepKind::kSelect, request.value);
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
    case ipc::Command::kReportEdit:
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
    const auto letters = PreeditLetters(response.snapshot);
    if (step && step->first == usage::StepKind::kBackspace) {
      // After a partial selection the engine's first Backspace takes the
      // selection back: its letters return and none was deleted.
      if (letters > session.preedit_letters) {
        step->second = 1;
      } else if (!session.keys.empty()) {
        session.keys.pop_back();
      }
    }
    session.preedit_letters = letters;
    if (step && session.composing) {
      TrackStep(session, step->first, step->second, response.snapshot);
    }
    if (pending_selection.has_value()) {
      Emit(request.session_id, session, usage::EventKind::kSelect, pending_selection->before,
           pending_selection->index, std::move(pending_selection->chosen),
           std::move(pending_selection->commit), continues,
           std::move(pending_selection->ranking));
      session.page = 0;
    } else if (!continues && request.command != ipc::Command::kReset) {
      abandon({});  // The last letter was deleted.
    }
    if (!continues) session.composing = false;
  }
  return response;
}

}  // namespace ziliu::core
