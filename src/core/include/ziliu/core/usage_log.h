#pragma once

#include "ziliu/core/engine.h"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Typing-trace usage log: the event model, its one-line text encoding, and the
// de-identified monthly aggregation. Platform independent; storage
// (encryption, ACLs, file layout) belongs to the Broker and the stats tool.
//
// Privacy contract (enforced by SessionHost and the Broker, tested in core):
// - only ordinary sessions produce events; restricted sessions (IS_PRIVATE
//   fields, user-listed private programs) never do, and password/PIN fields
//   never reach the Broker at all;
// - an event never contains the left-context text, only its length; deleted
//   text is logged only when it is text Ziliu itself committed in the session;
// - raw events stay on this machine; only UsageSummary leaves it.
namespace ziliu::core::usage {

enum class EventKind : std::uint8_t {
  kSelect,   // A candidate was chosen (space, digit, or partial selection).
  kCancel,   // The composition was reset with pinyin pending (Esc, or Enter
             // committing the raw letters: then a kText/kRawText event follows).
  kAbandon,  // The composition ended without either: every letter was deleted,
             // or the session closed (focus loss) with pinyin pending.
  kText,     // Text committed without the engine: punctuation or raw letters.
  kDelete,   // One Backspace after a commit removed text Ziliu had committed.
};

enum class TextOrigin : std::uint8_t {
  kCandidate,
  kPunctuation,
  kRawText,  // Raw letters (Enter, mode switch) or the start-up fallback.
};

enum class StepKind : std::uint8_t {
  kLetter,     // value: the lowercase letter.
  kSeparator,
  kBackspace,  // Inside the composition. value: 1 if it undid a partial selection.
  kPageUp,     // value: the page shown afterwards (0 = first).
  kPageDown,
  kSelect,     // value: the index chosen on the page.
};

// One handled key of a composition and the candidate page shown after it.
struct Step {
  std::uint32_t offset_ms = 0;  // Since the composition's first key.
  StepKind kind = StepKind::kLetter;
  std::uint32_t value = 0;
  // Absent: the same page as after the previous step.
  std::optional<std::vector<std::wstring>> candidates;
  bool operator==(const Step&) const = default;
};

inline constexpr std::size_t kMaximumKeys = 128;
inline constexpr std::size_t kMaximumLoggedCandidates = 9;
inline constexpr std::size_t kMaximumCandidateLength = 64;
inline constexpr std::size_t kMaximumSteps = 256;

struct Event {
  std::int64_t time_ms = 0;      // Unix epoch milliseconds, stamped by the writer.
  std::string engine;            // "rime", "cassotis" or "stub"; set by the writer.
  std::uint64_t run = 0;         // Random per Broker process; makes `session` unique.
  std::uint64_t session = 0;     // Broker session id.
  std::uint64_t composition = 0; // 1-based composition counter within the session.
  EventKind kind = EventKind::kSelect;
  std::wstring keys;             // Letters and ' typed in this composition (lowercase).
  std::wstring preedit;          // Engine preedit immediately before the event.
  std::uint32_t page = 0;        // Engine page shown when selecting (0 = first).
  std::uint32_t index = 0;       // Index on that page.
  std::uint32_t page_size = 0;   // Configured candidates per page.
  std::wstring chosen;           // Text of the chosen candidate (kSelect only).
  std::wstring commit;           // Text committed by this event (may be empty on
                                 // a partial selection that does not commit yet);
                                 // for kDelete, the text that was removed.
  bool partial = false;          // The composition continued after this selection;
                                 // for kDelete, part of that commit still remains.
  std::uint32_t backspaces = 0;  // Backspaces inside this composition so far.
  std::uint32_t left_context_length = 0;  // UTF-16 units; the text is never kept.
  std::uint32_t duration_ms = 0; // From the composition's first key to this event.
  bool traditional = false;
  std::vector<std::wstring> candidates;  // The page as shown, truncated.
  // Cassotis only: the short-word ranking group containing `chosen` (features
  // are numbers; candidate texts stay in the encrypted local log). Training
  // data for the personal ranker; never part of any aggregate.
  std::optional<RankingGroup> ranking;
  // "z3" fields. Identifies a commit within the session (1-based, 0 = none);
  // kDelete names the commit it removed text from, so deletions and the retype
  // that follows can be tied to the original selection.
  std::uint64_t commit_id = 0;
  TextOrigin origin = TextOrigin::kCandidate;  // Of `commit`, or of the deleted text.
  // The client reports commits and deletions after a commit in this session.
  // False (older client): a missing kDelete says nothing.
  bool edits_observed = false;
  // kDelete: the document text before the caret was read and matched. False:
  // the program exposes no text, so the deletion is assumed from key order.
  bool verified = false;
  std::vector<Step> steps;          // Keys since the composition's previous event.
  std::uint32_t dropped_steps = 0;  // Keys beyond kMaximumSteps.

  bool operator==(const Event&) const = default;

  // Absolute rank of the chosen candidate, assuming full earlier pages.
  [[nodiscard]] std::uint32_t rank() const noexcept { return page * page_size + index; }
};

inline constexpr std::size_t kMaximumRankingRows = 16;

// Bounded, single-line UTF-8 encoding without a trailing newline ("z3"; "z2"
// lines without a trace and "z1" lines without ranking are still decoded). Fields are clipped to the limits
// above. Decode rejects anything malformed.
[[nodiscard]] std::string EncodeEvent(const Event& event);
[[nodiscard]] std::optional<Event> DecodeEvent(std::string_view line);

[[nodiscard]] std::string ToUtf8(std::wstring_view text);
[[nodiscard]] std::optional<std::wstring> FromUtf8(std::string_view text);

// Pinyin letters of `keys` without separators.
[[nodiscard]] std::wstring PinyinLetters(std::wstring_view keys);

struct RateBucket {
  std::uint64_t selections = 0;  // Final or partial selections counted.
  std::uint64_t first_choice = 0;  // Of those, rank 0.
  bool operator==(const RateBucket&) const = default;
};

// A short word (1–4 CJK characters) the user picked below the first place,
// or picked after correcting an earlier pick of the same pinyin. These rows
// are the raw material for a user-dictionary patch.
struct WordPick {
  std::wstring pinyin;      // Letters only.
  std::wstring word;        // What the user wanted.
  std::wstring shown_first; // What the engine ranked first at the time.
  std::uint64_t picks = 0;      // Times chosen below first place.
  std::uint64_t corrections = 0;  // Times chosen after deleting a wrong pick.
  std::uint64_t rank_sum = 0;     // Sum of ranks, for the mean.
  bool operator==(const WordPick&) const = default;
};

struct AggregateOptions {
  // Observed correction: a commit was fully deleted and the same pinyin was
  // retyped within this window of the deletion, giving different text.
  // Inferred correction (events of older clients only): the previous
  // composition in the session had the same pinyin and a different word, picked
  // within this window; no deletion was seen.
  std::uint32_t correction_window_ms = 60'000;
  // WordPick rows need at least this many observations to be reported.
  std::uint32_t minimum_word_count = 2;
  std::size_t maximum_word_rows = 2000;
};

struct UsageSummary {
  std::uint64_t events = 0;
  std::uint64_t selections = 0;        // kSelect events.
  std::uint64_t partial_selections = 0;
  std::uint64_t cancels = 0;
  std::uint64_t compositions = 0;      // Distinct (run, session, composition).
  std::uint64_t compositions_with_backspace = 0;
  std::uint64_t corrections = 0;       // corrections_observed + corrections_inferred.
  std::uint64_t corrections_observed = 0;
  std::uint64_t corrections_inferred = 0;
  // The old inference matched but deletions were observable and none was seen:
  // two intended words, or a deletion by mouse. Not part of `corrections`.
  std::uint64_t corrections_unconfirmed = 0;
  std::uint64_t abandoned = 0;         // kAbandon events.
  // Keys inside compositions, from events that carry a trace.
  std::uint64_t traced_compositions = 0;
  std::uint64_t letter_keys = 0;       // Letters and separators.
  std::uint64_t composition_backspaces = 0;
  std::uint64_t page_turns = 0;
  std::uint64_t selections_after_paging = 0;
  std::uint64_t punctuation_commits = 0;
  std::uint64_t raw_text_commits = 0;
  // After commits.
  std::uint64_t backspaces_after_commit = 0;
  std::uint64_t backspaces_after_commit_verified = 0;
  std::uint64_t delete_runs = 0;       // Uninterrupted groups of those backspaces.
  std::uint64_t observed_commits = 0;  // Engine commits whose deletion would be seen.
  std::uint64_t commits_deleted = 0;   // Of those, fully deleted.
  std::uint64_t commits_trimmed = 0;   // Of those, partly deleted.
  std::uint64_t first_choice_kept = 0; // Of those, only first choices and untouched.
  std::uint64_t retyped_same_text = 0;       // Same pinyin, same text again.
  std::uint64_t retyped_other_input = 0;     // Different pinyin (a typing error).
  std::uint64_t retyped_after_trim = 0;      // After deleting part of a commit.
  RateBucket overall;
  std::map<std::string, RateBucket> by_engine;
  std::vector<std::uint64_t> rank_histogram;  // [0..8] then [9] = rank >= 9.
  // Left-context length buckets: "0", "1-15", "16-63", "64+".
  std::map<std::string, RateBucket> by_context;
  // Pinyin letter-count buckets: "1-2", "3-6", "7-12", "13+".
  std::map<std::string, RateBucket> by_length;
  std::uint32_t median_duration_ms = 0;  // Over selections.
  std::vector<WordPick> words;  // Sorted by (picks + corrections) desc.
  bool operator==(const UsageSummary&) const = default;
};

// Events must be in log order. Only aggregate counts and short CJK words leave
// this function: never keys or commits of longer selections, never preedits
// or candidate lists, never session identifiers.
[[nodiscard]] UsageSummary Aggregate(std::span<const Event> events,
                                     const AggregateOptions& options = {});

// Deterministic JSON for the summary (UTF-8, LF line endings).
[[nodiscard]] std::string SummaryToJson(const UsageSummary& summary, std::string_view month);
// Tab-separated WordPick rows with a header line.
[[nodiscard]] std::string WordPicksToTsv(const UsageSummary& summary);

}  // namespace ziliu::core::usage
