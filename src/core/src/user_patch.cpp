#include "ziliu/core/user_patch.h"

#include "ziliu/core/engine.h"
#include "ziliu/core/usage_log.h"

#include <algorithm>
#include <charconv>
#include <set>
#include <utility>

namespace ziliu::core::user_patch {
namespace {

constexpr std::string_view kHeader = "ziliu-user-dict-patch\tv1";

std::vector<std::string_view> Split(std::string_view line, char separator) {
  std::vector<std::string_view> fields;
  for (std::size_t start = 0;;) {
    const auto at = line.find(separator, start);
    fields.push_back(line.substr(start, at == line.npos ? line.npos : at - start));
    if (at == line.npos) return fields;
    start = at + 1;
  }
}

bool ValidPinyin(std::string_view pinyin) {
  std::size_t letters = 0;
  char previous = '\'';
  for (const char c : pinyin) {
    if (c >= 'a' && c <= 'z') {
      ++letters;
    } else if (c != '\'' || previous == '\'') {
      return false;  // Only a-z; ' only between letters, never doubled or leading.
    }
    previous = c;
  }
  return letters >= 1 && letters <= kMaximumPinyinLetters && previous != '\'';
}

bool ValidWord(std::string_view word) {
  const auto wide = usage::FromUtf8(word);
  if (!wide || wide->empty() || !IsChineseCandidate(*wide)) return false;
  std::size_t characters = 0;
  for (const wchar_t c : *wide) {
    if (!(sizeof(wchar_t) == 2 && c >= 0xDC00 && c <= 0xDFFF)) ++characters;
  }
  return characters <= kMaximumWordCharacters;
}

std::optional<std::uint32_t> Weight(std::string_view text) {
  std::uint32_t value = 0;
  if (text.empty() || text.size() > 2 || text.front() == '0') return std::nullopt;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size() || value < 1 ||
      value > kMaximumWeight) {
    return std::nullopt;
  }
  return value;
}

}  // namespace

ParseResult Parse(std::string_view text) {
  ParseResult result;
  const auto fail = [&](std::size_t line, std::string reason) {
    result.operations.clear();
    result.error = (line == 0 ? std::string() : "line " + std::to_string(line) + ": ") + reason;
    return result;
  };
  if (text.size() > kMaximumBytes) return fail(0, "file too large");
  if (text.find('\0') != text.npos) return fail(0, "NUL byte");
  if (!usage::FromUtf8(text)) return fail(0, "not UTF-8");
  if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);

  std::set<std::pair<std::string, std::string>> seen;
  std::size_t number = 0;
  for (auto line : Split(text, '\n')) {
    ++number;
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    if (number == 1) {
      if (line != kHeader) return fail(1, "missing header 'ziliu-user-dict-patch<TAB>v1'");
      continue;
    }
    if (line.empty() || line.front() == '#') continue;
    const auto fields = Split(line, '\t');
    if (fields.size() != 4) return fail(number, "expected 4 tab-separated fields");
    Operation op;
    if (fields[0] == "add") {
      op.kind = OpKind::kAdd;
    } else if (fields[0] == "set") {
      op.kind = OpKind::kSet;
    } else if (fields[0] == "remove") {
      op.kind = OpKind::kRemove;
    } else {
      return fail(number, "unknown operation");
    }
    if (!ValidPinyin(fields[1])) return fail(number, "invalid pinyin");
    if (!ValidWord(fields[2])) return fail(number, "invalid word");
    if (op.kind == OpKind::kRemove) {
      if (!fields[3].empty()) return fail(number, "remove takes no weight");
    } else {
      const auto weight = Weight(fields[3]);
      if (!weight) return fail(number, "weight must be 1..50");
      op.weight = *weight;
    }
    op.pinyin = std::string(fields[1]);
    op.word = std::string(fields[2]);
    if (!seen.emplace(op.pinyin, op.word).second) return fail(number, "duplicate entry");
    if (result.operations.size() >= kMaximumOperations) return fail(number, "too many entries");
    result.operations.push_back(std::move(op));
  }
  if (number == 0 || (number == 1 && text.empty())) return fail(1, "empty file");
  return result;
}

std::string ToHostInstructions(const std::vector<Operation>& operations) {
  std::string out;
  for (const auto& op : operations) {
    if (op.kind != OpKind::kAdd) out += "R\t" + op.pinyin + "\t" + op.word + "\n";
    if (op.kind != OpKind::kRemove) {
      out += "A\t" + op.pinyin + "\t" + op.word + "\t" + std::to_string(op.weight) + "\n";
    }
  }
  return out;
}

Summary Summarize(const std::vector<Operation>& operations) {
  Summary summary;
  for (const auto& op : operations) {
    switch (op.kind) {
      case OpKind::kAdd: ++summary.add; break;
      case OpKind::kSet: ++summary.set; break;
      case OpKind::kRemove: ++summary.remove; break;
    }
  }
  return summary;
}

bool IsPatchFileName(std::string_view name) {
  constexpr std::string_view kPrefix = "user-dict-patch-";
  constexpr std::string_view kSuffix = ".v1.tsv";
  if (name.size() != kPrefix.size() + 8 + kSuffix.size() || !name.starts_with(kPrefix) ||
      !name.ends_with(kSuffix)) {
    return false;
  }
  const auto digits = name.substr(kPrefix.size(), 8);
  return std::all_of(digits.begin(), digits.end(), [](char c) { return c >= '0' && c <= '9'; });
}

}  // namespace ziliu::core::user_patch
