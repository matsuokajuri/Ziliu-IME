#include "ziliu/core/evaluation.h"

#include "ziliu/core/usage_log.h"

#include <algorithm>

namespace ziliu::core::evaluation {
namespace {

std::vector<std::string_view> SplitTabs(std::string_view line) {
  std::vector<std::string_view> fields;
  for (std::size_t start = 0;;) {
    const auto tab = line.find('\t', start);
    fields.push_back(line.substr(start, tab == line.npos ? line.npos : tab - start));
    if (tab == line.npos) return fields;
    start = tab + 1;
  }
}

}  // namespace

LoadResult LoadCases(std::string_view text) {
  LoadResult result;
  if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
  bool header = true;
  std::size_t number = 0;
  for (std::size_t start = 0; start <= text.size();) {
    const auto newline = text.find('\n', start);
    auto line = text.substr(start, newline == text.npos ? text.npos : newline - start);
    start = newline == text.npos ? text.size() + 1 : newline + 1;
    ++number;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (line.empty() || line[0] == '#') continue;
    const auto fields = SplitTabs(line);
    if (header) {
      header = false;
      if (fields.size() == 5 && fields[0] == "id") continue;
      result.error = "missing header line";
      return result;
    }
    auto context = usage::FromUtf8(fields.size() == 5 ? fields[2] : "");
    auto pinyin = usage::FromUtf8(fields.size() == 5 ? fields[3] : "");
    auto expected = usage::FromUtf8(fields.size() == 5 ? fields[4] : "");
    if (fields.size() != 5 || !context || !pinyin || !expected || pinyin->empty() ||
        expected->empty() ||
        !std::all_of(pinyin->begin(), pinyin->end(),
                     [](wchar_t c) { return (c >= L'a' && c <= L'z') || c == L'\''; })) {
      result.cases.clear();
      result.error = "line " + std::to_string(number) + ": invalid case";
      return result;
    }
    result.cases.push_back({std::string(fields[0]), std::string(fields[1]), std::move(*context),
                            std::move(*pinyin), std::move(*expected)});
  }
  if (result.cases.empty()) result.error = "no cases";
  return result;
}

void Prepare(Engine& engine) {
  engine.SetChineseCandidatesOnly(true);
  engine.SetTraditional(false);
  engine.SetCandidatePageSize(kPageSize);
}

Outcome Run(Engine& engine, std::wstring_view left_context, std::wstring_view pinyin,
            std::wstring_view expected) {
  Outcome outcome;
  engine.Reset();
  engine.SetLeftContext(left_context);
  for (const wchar_t key : pinyin) {
    const bool accepted = key == L'\'' ? engine.ProcessSeparator() : engine.ProcessLetter(key);
    if (!accepted) {
      outcome.declined = true;
      break;
    }
  }
  if (!outcome.declined) {
    const auto candidates = engine.Snapshot().candidates;
    for (std::size_t i = 0; i < candidates.size() && i < kPageSize; ++i) {
      outcome.top.push_back(candidates[i].text);
      if (outcome.rank < 0 && candidates[i].text == expected) {
        outcome.rank = static_cast<int>(i);
      }
    }
  }
  engine.Reset();
  return outcome;
}

void Tally::Add(const Outcome& outcome) {
  ++cases;
  if (outcome.rank == 0) ++top1;
  if (outcome.rank >= 0 && outcome.rank < 3) ++top3;
  if (outcome.rank >= 0) ++page;
}

}  // namespace ziliu::core::evaluation
