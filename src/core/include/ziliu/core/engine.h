#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ziliu::core {

inline constexpr std::size_t kMaximumPinyinLetters = 64;

struct Candidate {
  std::wstring text;
  std::wstring annotation;
  double score = 0.0;

  bool operator==(const Candidate&) const = default;
};

struct CompositionSnapshot {
  std::wstring preedit;
  std::vector<Candidate> candidates;
  std::size_t highlighted_index = 0;
  bool has_previous_page = false;
  bool has_next_page = false;

  [[nodiscard]] bool empty() const noexcept { return preedit.empty(); }
  [[nodiscard]] std::wstring plain_text() const {
    std::wstring result;
    result.reserve(preedit.size());
    for (const wchar_t character : preedit) {
      if (character != L'\'' && character != L' ' && character != L'\t' && character != L'\r' &&
          character != L'\n') {
        result.push_back(character);
      }
    }
    return result;
  }
};

struct SelectionResult {
  bool consumed = false;
  std::wstring commit;

  bool operator==(const SelectionResult&) const = default;
};

struct VersionedCompositionSnapshot {
  CompositionSnapshot snapshot;
  std::uint64_t dictionary_epoch = 0;
};

[[nodiscard]] bool IsChineseCandidate(std::wstring_view text) noexcept;

// Features Cassotis' short-word choice ranker saw for one candidate (the 36
// "detail" features of nc_char_lm_choose_short, in its order) and the stock
// tree score. Local diagnostics for personal re-ranking; never exported.
inline constexpr std::size_t kRankingFeatureCount = 36;
struct RankingRow {
  std::wstring text;
  std::array<double, kRankingFeatureCount> features{};
  double base_score = 0.0;
  bool operator==(const RankingRow&) const = default;
};
struct RankingGroup {
  bool with_context = false;
  std::vector<RankingRow> rows;
  bool operator==(const RankingGroup&) const = default;
};

class Engine {
 public:
  virtual ~Engine() = default;

  virtual void Reset() = 0;
  virtual bool ProcessLetter(wchar_t letter) = 0;
  virtual bool ProcessSeparator() = 0;
  virtual bool Backspace() = 0;
  virtual bool PageUp() = 0;
  virtual bool PageDown() = 0;
  virtual void SetCandidatePageSize(std::size_t page_size) = 0;
  virtual void SetCandidateWindowPageCount(std::size_t page_count) = 0;
  virtual void SetTraditional(bool enabled) = 0;
  virtual void SetChineseCandidatesOnly(bool enabled) = 0;
  virtual SelectionResult Select(std::size_t candidate_index) = 0;
  [[nodiscard]] virtual CompositionSnapshot Snapshot() const = 0;
  // Ordinary-field text immediately before the caret (bounded, may be empty),
  // sent before a new composition starts. Engines that rank with context use
  // it for the next composition only; others ignore it. Never persist it.
  virtual void SetLeftContext(std::wstring_view text) { static_cast<void>(text); }
  // False once the engine can no longer serve this session (for example its
  // backing process restarted). The host then drops the session so the client
  // creates a fresh one instead of talking to a dead engine forever.
  [[nodiscard]] virtual bool Healthy() const noexcept { return true; }
  // Ranking groups the engine scored while producing the current candidates,
  // oldest first. Only engines with a trainable ranker return any. Called by
  // the Broker just before a selection is reported to the usage log.
  [[nodiscard]] virtual std::vector<RankingGroup> LastRankingGroups() { return {}; }
  // Zero means no trustworthy dictionary generation is available. Nonzero
  // generations must never be reused after a dictionary mutation, including
  // learning in another session or background work. Scope: broker + session.
  // Return zero while mutation may be in flight; recovery must not revive an
  // earlier generation. Exhaustion must fail closed rather than wrap/reuse.
  // This read must be nonblocking and must not itself mutate engine state.
  // Consumers still need a fresh check; it is not a lock or persistent version.
  [[nodiscard]] virtual std::uint64_t DictionaryEpoch() const noexcept { return 0; }
  // Engines whose lazy reads can mutate shared state must override this and
  // capture the completed generation within their serialized operation scope.
  [[nodiscard]] virtual VersionedCompositionSnapshot SnapshotWithDictionaryEpoch() const {
    const auto before = DictionaryEpoch();
    VersionedCompositionSnapshot result{Snapshot(), 0};
    const auto after = DictionaryEpoch();
    if (before != 0 && before == after) result.dictionary_epoch = after;
    return result;
  }
};

// Temporary deterministic engine used to validate the Windows shell before
// librime is connected. It deliberately contains no persistence or network IO.
[[nodiscard]] std::unique_ptr<Engine> CreateStubEngine();
[[nodiscard]] std::unique_ptr<Engine> CreateStubEngineForSession(bool restricted);

}  // namespace ziliu::core
