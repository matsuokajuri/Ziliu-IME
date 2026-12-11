#pragma once

#include "ziliu/core/engine.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

// First-choice evaluation shared by ZiliuEval and the monthly updater.
// Running a case types pinyin and reads the first page; it never selects, so
// an engine learns nothing from being evaluated.
namespace ziliu::core::evaluation {

inline constexpr std::size_t kPageSize = 9;

struct Case {
  std::string id;
  std::string category;
  std::wstring left_context;
  std::wstring pinyin;  // a-z and ' (syllable separator).
  std::wstring expected;
};

struct LoadResult {
  std::vector<Case> cases;
  std::string error;  // Empty on success.
};

// UTF-8 TSV with header "id category left_context pinyin expected"; '#' lines
// and blank lines are ignored; an optional BOM and CRLF are accepted.
[[nodiscard]] LoadResult LoadCases(std::string_view text);

struct Outcome {
  int rank = -1;  // Position of `expected` on the first page; -1 if absent.
  bool declined = false;
  std::vector<std::wstring> top;
};

// Prepares an engine for evaluation (Chinese only, simplified, 9 per page).
void Prepare(Engine& engine);
[[nodiscard]] Outcome Run(Engine& engine, std::wstring_view left_context,
                          std::wstring_view pinyin, std::wstring_view expected);

struct Tally {
  std::size_t cases = 0;
  std::size_t top1 = 0;
  std::size_t top3 = 0;
  std::size_t page = 0;
  void Add(const Outcome& outcome);
  [[nodiscard]] double top1_rate() const noexcept {
    return cases == 0 ? 0.0 : static_cast<double>(top1) / static_cast<double>(cases);
  }
};

}  // namespace ziliu::core::evaluation
