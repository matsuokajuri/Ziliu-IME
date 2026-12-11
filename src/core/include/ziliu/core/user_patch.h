#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// User-dictionary patch produced in the cloud and picked up from the synced
// Drive folder (Ziliu-Stats\patches\user-dict-patch-YYYYMMDD.v1.tsv). A patch
// is pure data: it can only add, re-weight or remove user words. It is never
// executed or interpreted beyond the rules below, and ANY violation rejects the
// whole file. Specification: docs/MONTHLY-UPDATE.md.
//
//   ziliu-user-dict-patch<TAB>v1          first line, exactly
//   # comment                             optional, anywhere after line 1
//   op<TAB>pinyin<TAB>word<TAB>weight     data lines, 4 fields
//
//   op      add     increase the word's weight by `weight` (creates it)
//           set     remove the word, then add it with weight `weight`
//           remove  delete the word; weight must be empty
//   pinyin  a-z syllables, optionally separated by single ', 1..48 letters
//   word    1..16 Chinese characters (no Latin, digits, punctuation or spaces)
//   weight  integer 1..50 for add/set
// At most 2000 data lines, at most 256 KiB, UTF-8 without NUL, each
// (pinyin, word) pair at most once.
namespace ziliu::core::user_patch {

inline constexpr std::size_t kMaximumBytes = 256 * 1024;
inline constexpr std::size_t kMaximumOperations = 2000;
inline constexpr std::uint32_t kMaximumWeight = 50;
inline constexpr std::size_t kMaximumPinyinLetters = 48;
inline constexpr std::size_t kMaximumWordCharacters = 16;

enum class OpKind : std::uint8_t { kAdd, kSet, kRemove };

struct Operation {
  OpKind kind = OpKind::kAdd;
  std::string pinyin;  // Lowercase letters and ', as given.
  std::string word;    // UTF-8.
  std::uint32_t weight = 0;
  bool operator==(const Operation&) const = default;
};

struct ParseResult {
  std::vector<Operation> operations;
  std::string error;  // Empty on success; first problem otherwise ("line 7: ...").
  [[nodiscard]] bool ok() const noexcept { return error.empty(); }
};

[[nodiscard]] ParseResult Parse(std::string_view text);

// Normalized instructions for ZiliuCassotisHost --user-patch, one per line:
//   R<TAB>pinyin<TAB>word         remove
//   A<TAB>pinyin<TAB>word<TAB>n   add n
// `set` becomes R then A.
[[nodiscard]] std::string ToHostInstructions(const std::vector<Operation>& operations);

struct Summary {
  std::size_t add = 0;
  std::size_t set = 0;
  std::size_t remove = 0;
};
[[nodiscard]] Summary Summarize(const std::vector<Operation>& operations);

// True for a file name the updater picks up: user-dict-patch-YYYYMMDD.v1.tsv.
[[nodiscard]] bool IsPatchFileName(std::string_view name);

}  // namespace ziliu::core::user_patch
