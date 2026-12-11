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

// Candidate-selection usage log: the event model, its one-line text encoding,
// and the de-identified monthly aggregation. Platform independent; storage
// (encryption, ACLs, file layout) belongs to the Broker and the stats tool.
//
// Privacy contract (enforced by SessionHost and the Broker, tested in core):
// - only ordinary sessions produce events; restricted sessions (IS_PRIVATE
//   fields, user-listed private programs) never do, and password/PIN fields
//   never reach the Broker at all;
// - an event never contains the left-context text, only its length;
// - raw events stay on this machine; only UsageSummary leaves it.
namespace ziliu::core::usage {

enum class EventKind : std::uint8_t {
  kSelect,  // A candidate was chosen (space, digit, or partial selection).
  kCancel,  // The composition was reset with pinyin pending (Esc, or Enter
            // committing the raw letters; the Broker cannot tell them apart).
};

inline constexpr std::size_t kMaximumKeys = 128;
inline constexpr std::size_t kMaximumLoggedCandidates = 9;
inline constexpr std::size_t kMaximumCandidateLength = 64;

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
                                 // a partial selection that does not commit yet).
  bool partial = false;          // The composition continued after this selection.
  std::uint32_t backspaces = 0;  // Backspaces inside this composition so far.
  std::uint32_t left_context_length = 0;  // UTF-16 units; the text is never kept.
  std::uint32_t duration_ms = 0; // From the composition's first key to this event.
  bool traditional = false;
  std::vector<std::wstring> candidates;  // The page as shown, truncated.
  // Cassotis only: the short-word ranking group containing `chosen` (features
  // are numbers; candidate texts stay in the encrypted local log). Training
  // data for the personal ranker; never part of any aggregate.
  std::optional<RankingGroup> ranking;

  bool operator==(const Event&) const = default;

  // Absolute rank of the chosen candidate, assuming full earlier pages.
  [[nodiscard]] std::uint32_t rank() const noexcept { return page * page_size + index; }
};

inline constexpr std::size_t kMaximumRankingRows = 16;

// Bounded, single-line UTF-8 encoding without a trailing newline ("z2"; "z1"
// lines without ranking are still decoded). Fields are clipped to the limits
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
  // A correction is a selection whose pinyin equals the previous composition's
  // in the same session, picked within this window, with a different word.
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
  std::uint64_t corrections = 0;       // See AggregateOptions::correction_window_ms.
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
