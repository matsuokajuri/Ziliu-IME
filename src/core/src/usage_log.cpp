#include "ziliu/core/usage_log.h"

#include "ziliu/core/engine.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace ziliu::core::usage {
namespace {

constexpr std::string_view kMagicV1 = "z1";
constexpr std::string_view kMagicV2 = "z2";
constexpr std::string_view kMagic = "z3";
constexpr std::size_t kFieldCountV1 = 20;
constexpr std::size_t kFieldCountV2 = 21;
constexpr std::size_t kFieldCount = 25;
// Indexed by EventKind, TextOrigin and StepKind.
constexpr std::string_view kEventKinds = "SCATD";
constexpr std::string_view kOrigins = "cpr";
constexpr std::string_view kStepKinds = "lsbudc";
constexpr char kRowSeparator = '\x1d';
constexpr char kTextEnd = '\x1e';
constexpr std::size_t kMaximumPreedit = kMaximumKeys * 2;
constexpr std::size_t kMaximumCommit = 256;
constexpr std::size_t kMaximumEngineName = 16;
constexpr char kCandidateSeparator = '\x1f';
// Short words only: longer selections are phrases or sentences and never leave
// the machine, even aggregated.
constexpr std::size_t kMaximumWordCodePoints = 4;
constexpr std::size_t kMaximumWordPinyinLetters = 24;

bool IsHighSurrogate(wchar_t value) {
  return sizeof(wchar_t) == 2 && value >= 0xD800 && value <= 0xDBFF;
}

std::wstring Clip(std::wstring_view text, std::size_t limit) {
  if (text.size() <= limit) return std::wstring(text);
  std::size_t cut = limit;
  if (cut > 0 && IsHighSurrogate(text[cut - 1])) --cut;
  return std::wstring(text.substr(0, cut));
}

void AppendCodePoint(std::uint32_t code_point, std::string* out) {
  if (code_point < 0x80) {
    out->push_back(static_cast<char>(code_point));
  } else if (code_point < 0x800) {
    out->push_back(static_cast<char>(0xC0 | (code_point >> 6)));
    out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  } else if (code_point < 0x10000) {
    out->push_back(static_cast<char>(0xE0 | (code_point >> 12)));
    out->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  } else {
    out->push_back(static_cast<char>(0xF0 | (code_point >> 18)));
    out->push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (code_point & 0x3F)));
  }
}

void AppendWide(std::uint32_t code_point, std::wstring* out) {
  if constexpr (sizeof(wchar_t) == 2) {
    if (code_point >= 0x10000) {
      code_point -= 0x10000;
      out->push_back(static_cast<wchar_t>(0xD800 + (code_point >> 10)));
      out->push_back(static_cast<wchar_t>(0xDC00 + (code_point & 0x3FF)));
      return;
    }
  }
  out->push_back(static_cast<wchar_t>(code_point));
}

std::size_t CodePointCount(std::wstring_view text) {
  std::size_t count = 0;
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (!(sizeof(wchar_t) == 2 && text[i] >= 0xDC00 && text[i] <= 0xDFFF)) ++count;
  }
  return count;
}

void AppendEscaped(std::string_view text, std::string* out) {
  for (const char c : text) {
    switch (c) {
      case '\\': out->append("\\\\"); break;
      case '\t': out->append("\\t"); break;
      case '\n': out->append("\\n"); break;
      case '\r': out->append("\\r"); break;
      case kCandidateSeparator: out->append("\\u"); break;
      case kRowSeparator: out->append("\\g"); break;
      case kTextEnd: out->append("\\e"); break;
      default: out->push_back(c); break;
    }
  }
}

std::optional<std::string> Unescape(std::string_view text) {
  std::string out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (c == '\n' || c == '\r' || c == kCandidateSeparator || c == kRowSeparator ||
        c == kTextEnd) {
      return std::nullopt;
    }
    if (c != '\\') {
      out.push_back(c);
      continue;
    }
    if (++i >= text.size()) return std::nullopt;
    switch (text[i]) {
      case '\\': out.push_back('\\'); break;
      case 't': out.push_back('\t'); break;
      case 'n': out.push_back('\n'); break;
      case 'r': out.push_back('\r'); break;
      case 'u': out.push_back(kCandidateSeparator); break;
      case 'g': out.push_back(kRowSeparator); break;
      case 'e': out.push_back(kTextEnd); break;
      default: return std::nullopt;
    }
  }
  return out;
}

std::optional<std::wstring> WideField(std::string_view field, std::size_t limit) {
  const auto unescaped = Unescape(field);
  if (!unescaped) return std::nullopt;
  auto wide = FromUtf8(*unescaped);
  if (!wide || wide->size() > limit) return std::nullopt;
  return wide;
}

template <typename Integer>
std::optional<Integer> IntegerField(std::string_view field, int base = 10) {
  Integer value{};
  if (field.empty()) return std::nullopt;
  const auto [end, error] = std::from_chars(field.data(), field.data() + field.size(), value, base);
  if (error != std::errc{} || end != field.data() + field.size()) return std::nullopt;
  return value;
}

std::optional<bool> FlagField(std::string_view field) {
  if (field == "0") return false;
  if (field == "1") return true;
  return std::nullopt;
}

void AppendField(std::string* out, std::string_view escaped_field) {
  out->push_back('\t');
  out->append(escaped_field);
}

void AppendText(std::string* out, std::wstring_view text, std::size_t limit) {
  out->push_back('\t');
  AppendEscaped(ToUtf8(Clip(text, limit)), out);
}

void AppendNumber(std::string* out, std::uint64_t value) {
  out->push_back('\t');
  out->append(std::to_string(value));
}

std::string ContextBucket(std::uint32_t length) {
  if (length == 0) return "0";
  if (length < 16) return "1-15";
  if (length < 64) return "16-63";
  return "64+";
}

std::string LengthBucket(std::size_t letters) {
  if (letters <= 2) return "1-2";
  if (letters <= 6) return "3-6";
  if (letters <= 12) return "7-12";
  return "13+";
}

void Count(RateBucket* bucket, bool first) {
  ++bucket->selections;
  if (first) ++bucket->first_choice;
}

bool IsReportableWord(std::wstring_view pinyin, std::wstring_view word) {
  const auto code_points = CodePointCount(word);
  return !pinyin.empty() && pinyin.size() <= kMaximumWordPinyinLetters && code_points >= 1 &&
         code_points <= kMaximumWordCodePoints && IsChineseCandidate(word);
}

void JsonString(std::string_view text, std::string* out) {
  out->push_back('"');
  for (const char c : text) {
    const auto byte = static_cast<unsigned char>(c);
    if (c == '"' || c == '\\') {
      out->push_back('\\');
      out->push_back(c);
    } else if (byte < 0x20) {
      char buffer[8];
      std::snprintf(buffer, sizeof(buffer), "\\u%04x", byte);
      out->append(buffer);
    } else {
      out->push_back(c);
    }
  }
  out->push_back('"');
}

std::string Ratio(std::uint64_t part, std::uint64_t whole) {
  if (whole == 0) return "null";
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.4f",
                static_cast<double>(part) / static_cast<double>(whole));
  return buffer;
}

void JsonBucket(const RateBucket& bucket, std::string* out) {
  *out += "{\"selections\": " + std::to_string(bucket.selections) +
          ", \"first_choice\": " + std::to_string(bucket.first_choice) +
          ", \"first_choice_rate\": " + Ratio(bucket.first_choice, bucket.selections) + "}";
}

void JsonBucketMap(const std::map<std::string, RateBucket>& buckets, std::string* out) {
  *out += "{";
  bool first = true;
  for (const auto& [name, bucket] : buckets) {
    if (!first) *out += ", ";
    first = false;
    JsonString(name, out);
    *out += ": ";
    JsonBucket(bucket, out);
  }
  *out += "}";
}

std::string TsvCell(std::wstring_view text) {
  std::string out;
  for (const char c : ToUtf8(text)) {
    out.push_back(c == '\t' || c == '\n' || c == '\r' ? ' ' : c);
  }
  return out;
}

void AppendDouble(std::string* out, double value) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), "%.7g", std::isfinite(value) ? value : 0.0);
  out->append(buffer);
}

std::optional<double> DoubleField(std::string_view text) {
  double value = 0.0;
  if (text.empty()) return std::nullopt;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size() || !std::isfinite(value)) {
    return std::nullopt;
  }
  return value;
}

// "" when absent; otherwise 'c' (ranked with context) or 'p' (plain), then per
// row: RS, escaped text, US-like end mark, 37 comma-separated numbers.
std::string EncodeRanking(const std::optional<RankingGroup>& group) {
  if (!group) return {};
  std::string out(1, group->with_context ? 'c' : 'p');
  const auto count = std::min(group->rows.size(), kMaximumRankingRows);
  for (std::size_t i = 0; i < count; ++i) {
    const auto& row = group->rows[i];
    out.push_back(kRowSeparator);
    AppendEscaped(ToUtf8(Clip(row.text, kMaximumCandidateLength)), &out);
    out.push_back(kTextEnd);
    for (std::size_t f = 0; f < kRankingFeatureCount; ++f) {
      AppendDouble(&out, row.features[f]);
      out.push_back(',');
    }
    AppendDouble(&out, row.base_score);
  }
  return out;
}

std::optional<std::optional<RankingGroup>> DecodeRanking(std::string_view field) {
  if (field.empty()) return std::optional<RankingGroup>{};
  if (field[0] != 'c' && field[0] != 'p') return std::nullopt;
  RankingGroup group;
  group.with_context = field[0] == 'c';
  field.remove_prefix(1);
  while (!field.empty()) {
    if (field[0] != kRowSeparator || group.rows.size() >= kMaximumRankingRows) return std::nullopt;
    field.remove_prefix(1);
    const auto end = field.find(kTextEnd);
    if (end == field.npos) return std::nullopt;
    auto text = WideField(field.substr(0, end), kMaximumCandidateLength);
    if (!text) return std::nullopt;
    field.remove_prefix(end + 1);
    const auto next = field.find(kRowSeparator);
    const auto numbers = field.substr(0, next);
    field.remove_prefix(next == field.npos ? field.size() : next);
    RankingRow row;
    row.text = std::move(*text);
    std::size_t index = 0;
    for (std::size_t start = 0;; ++index) {
      const auto comma = numbers.find(',', start);
      const auto value =
          DoubleField(numbers.substr(start, comma == numbers.npos ? numbers.npos : comma - start));
      if (!value || index > kRankingFeatureCount) return std::nullopt;
      if (index < kRankingFeatureCount) {
        row.features[index] = *value;
      } else {
        row.base_score = *value;
      }
      if (comma == numbers.npos) break;
      start = comma + 1;
    }
    if (index != kRankingFeatureCount) return std::nullopt;
    group.rows.push_back(std::move(row));
  }
  if (group.rows.empty()) return std::nullopt;
  return std::optional<RankingGroup>(std::move(group));
}

void AppendCandidates(std::span<const std::wstring> candidates, std::string* out) {
  const auto count = std::min(candidates.size(), kMaximumLoggedCandidates);
  for (std::size_t i = 0; i < count; ++i) {
    if (i != 0) out->push_back(kCandidateSeparator);
    AppendEscaped(ToUtf8(Clip(candidates[i], kMaximumCandidateLength)), out);
  }
}

std::optional<std::vector<std::wstring>> DecodeCandidates(std::string_view list) {
  std::vector<std::wstring> candidates;
  if (list.empty()) return candidates;
  for (std::size_t start = 0;;) {
    const auto separator = list.find(kCandidateSeparator, start);
    auto candidate = WideField(
        list.substr(start, separator == list.npos ? list.npos : separator - start),
        kMaximumCandidateLength);
    if (!candidate || candidates.size() >= kMaximumLoggedCandidates) return std::nullopt;
    candidates.push_back(std::move(*candidate));
    if (separator == list.npos) return candidates;
    start = separator + 1;
  }
}

// Per step: RS, kind letter, offset, ',', value, then an end mark and the page
// when it changed.
std::string EncodeSteps(std::span<const Step> steps) {
  std::string out;
  for (const auto& step : steps.first(std::min(steps.size(), kMaximumSteps))) {
    out.push_back(kRowSeparator);
    out.push_back(kStepKinds[static_cast<std::size_t>(step.kind)]);
    out += std::to_string(step.offset_ms) + "," + std::to_string(step.value);
    if (step.candidates) {
      out.push_back(kTextEnd);
      AppendCandidates(*step.candidates, &out);
    }
  }
  return out;
}

std::optional<std::vector<Step>> DecodeSteps(std::string_view field) {
  std::vector<Step> steps;
  while (!field.empty()) {
    if (field[0] != kRowSeparator || steps.size() >= kMaximumSteps) return std::nullopt;
    field.remove_prefix(1);
    const auto next = field.find(kRowSeparator);
    auto row = field.substr(0, next);
    field.remove_prefix(next == field.npos ? field.size() : next);
    Step step;
    if (const auto end = row.find(kTextEnd); end != row.npos) {
      step.candidates = DecodeCandidates(row.substr(end + 1));
      if (!step.candidates) return std::nullopt;
      row = row.substr(0, end);
    }
    const auto comma = row.find(',');
    const auto kind = row.empty() ? kStepKinds.npos : kStepKinds.find(row[0]);
    if (kind == kStepKinds.npos || comma == row.npos) return std::nullopt;
    const auto offset = IntegerField<std::uint32_t>(row.substr(1, comma - 1));
    const auto value = IntegerField<std::uint32_t>(row.substr(comma + 1));
    if (!offset || !value) return std::nullopt;
    step.kind = static_cast<StepKind>(kind);
    step.offset_ms = *offset;
    step.value = *value;
    steps.push_back(std::move(step));
  }
  return steps;
}

}  // namespace

std::string ToUtf8(std::wstring_view text) {
  std::string out;
  out.reserve(text.size() * 3);
  for (std::size_t i = 0; i < text.size(); ++i) {
    std::uint32_t code_point = static_cast<std::uint32_t>(text[i]);
    if constexpr (sizeof(wchar_t) == 2) {
      if (code_point >= 0xD800 && code_point <= 0xDBFF && i + 1 < text.size() &&
          text[i + 1] >= 0xDC00 && text[i + 1] <= 0xDFFF) {
        code_point = 0x10000 + ((code_point - 0xD800) << 10) +
                     (static_cast<std::uint32_t>(text[++i]) - 0xDC00);
      } else if (code_point >= 0xD800 && code_point <= 0xDFFF) {
        code_point = 0xFFFD;
      }
    }
    if (code_point > 0x10FFFF) code_point = 0xFFFD;
    AppendCodePoint(code_point, &out);
  }
  return out;
}

std::optional<std::wstring> FromUtf8(std::string_view text) {
  std::wstring out;
  out.reserve(text.size());
  for (std::size_t i = 0; i < text.size();) {
    const auto lead = static_cast<unsigned char>(text[i]);
    std::uint32_t code_point = 0;
    std::size_t length = 0;
    if (lead < 0x80) {
      code_point = lead;
      length = 1;
    } else if ((lead & 0xE0) == 0xC0) {
      code_point = lead & 0x1F;
      length = 2;
    } else if ((lead & 0xF0) == 0xE0) {
      code_point = lead & 0x0F;
      length = 3;
    } else if ((lead & 0xF8) == 0xF0) {
      code_point = lead & 0x07;
      length = 4;
    } else {
      return std::nullopt;
    }
    if (i + length > text.size()) return std::nullopt;
    for (std::size_t k = 1; k < length; ++k) {
      const auto next = static_cast<unsigned char>(text[i + k]);
      if ((next & 0xC0) != 0x80) return std::nullopt;
      code_point = (code_point << 6) | (next & 0x3F);
    }
    constexpr std::uint32_t kMinimum[] = {0, 0, 0x80, 0x800, 0x10000};
    if (code_point < kMinimum[length] || code_point > 0x10FFFF ||
        (code_point >= 0xD800 && code_point <= 0xDFFF)) {
      return std::nullopt;
    }
    AppendWide(code_point, &out);
    i += length;
  }
  return out;
}

std::wstring PinyinLetters(std::wstring_view keys) {
  std::wstring out;
  for (const wchar_t c : keys) {
    if (c != L'\'') out.push_back(c);
  }
  return out;
}

std::string EncodeEvent(const Event& event) {
  std::string out(kMagic);
  AppendNumber(&out, static_cast<std::uint64_t>(std::max<std::int64_t>(event.time_ms, 0)));
  std::string engine = event.engine.substr(0, kMaximumEngineName);
  std::string escaped_engine;
  AppendEscaped(engine, &escaped_engine);
  AppendField(&out, escaped_engine);
  char run[17];
  std::snprintf(run, sizeof(run), "%016llx", static_cast<unsigned long long>(event.run));
  AppendField(&out, run);
  AppendNumber(&out, event.session);
  AppendNumber(&out, event.composition);
  AppendField(&out, kEventKinds.substr(static_cast<std::size_t>(event.kind), 1));
  AppendText(&out, event.keys, kMaximumKeys);
  AppendText(&out, event.preedit, kMaximumPreedit);
  AppendNumber(&out, event.page);
  AppendNumber(&out, event.index);
  AppendNumber(&out, event.page_size);
  AppendText(&out, event.chosen, kMaximumCandidateLength);
  AppendText(&out, event.commit, kMaximumCommit);
  AppendField(&out, event.partial ? "1" : "0");
  AppendNumber(&out, event.backspaces);
  AppendNumber(&out, event.left_context_length);
  AppendNumber(&out, event.duration_ms);
  AppendField(&out, event.traditional ? "1" : "0");
  out.push_back('\t');
  AppendCandidates(event.candidates, &out);
  out.push_back('\t');
  out += EncodeRanking(event.ranking);
  AppendNumber(&out, event.commit_id);
  std::string flags(1, kOrigins[static_cast<std::size_t>(event.origin)]);
  flags.push_back(event.edits_observed ? '1' : '0');
  flags.push_back(event.verified ? '1' : '0');
  AppendField(&out, flags);
  AppendNumber(&out, event.dropped_steps);
  out.push_back('\t');
  out += EncodeSteps(event.steps);
  return out;
}

std::optional<Event> DecodeEvent(std::string_view line) {
  std::vector<std::string_view> fields;
  for (std::size_t start = 0;;) {
    const auto tab = line.find('\t', start);
    fields.push_back(line.substr(start, tab == std::string_view::npos ? line.npos : tab - start));
    if (tab == std::string_view::npos) break;
    start = tab + 1;
    if (fields.size() > kFieldCount) return std::nullopt;
  }
  const bool v1 = fields.size() == kFieldCountV1 && fields[0] == kMagicV1;
  const bool v2 = fields.size() == kFieldCountV2 && fields[0] == kMagicV2;
  if (!v1 && !v2 && (fields.size() != kFieldCount || fields[0] != kMagic)) return std::nullopt;

  Event event;
  const auto time = IntegerField<std::int64_t>(fields[1]);
  const auto engine = Unescape(fields[2]);
  const auto run = IntegerField<std::uint64_t>(fields[3], 16);
  const auto session = IntegerField<std::uint64_t>(fields[4]);
  const auto composition = IntegerField<std::uint64_t>(fields[5]);
  const auto keys = WideField(fields[7], kMaximumKeys);
  const auto preedit = WideField(fields[8], kMaximumPreedit);
  const auto page = IntegerField<std::uint32_t>(fields[9]);
  const auto index = IntegerField<std::uint32_t>(fields[10]);
  const auto page_size = IntegerField<std::uint32_t>(fields[11]);
  const auto chosen = WideField(fields[12], kMaximumCandidateLength);
  const auto commit = WideField(fields[13], kMaximumCommit);
  const auto partial = FlagField(fields[14]);
  const auto backspaces = IntegerField<std::uint32_t>(fields[15]);
  const auto context = IntegerField<std::uint32_t>(fields[16]);
  const auto duration = IntegerField<std::uint32_t>(fields[17]);
  const auto traditional = FlagField(fields[18]);
  // Older versions knew only the first two kinds.
  const auto kind = fields[6].size() == 1
                        ? kEventKinds.substr(0, v1 || v2 ? 2 : kEventKinds.size()).find(fields[6][0])
                        : kEventKinds.npos;
  if (!time || !engine || engine->size() > kMaximumEngineName || fields[3].size() != 16 ||
      !run || !session || !composition || kind == kEventKinds.npos || !keys ||
      !preedit || !page || !index || !page_size || !chosen || !commit || !partial ||
      !backspaces || !context || !duration || !traditional) {
    return std::nullopt;
  }
  event.time_ms = *time;
  event.engine = *engine;
  event.run = *run;
  event.session = *session;
  event.composition = *composition;
  event.kind = static_cast<EventKind>(kind);
  event.keys = *keys;
  event.preedit = *preedit;
  event.page = *page;
  event.index = *index;
  event.page_size = *page_size;
  event.chosen = *chosen;
  event.commit = *commit;
  event.partial = *partial;
  event.backspaces = *backspaces;
  event.left_context_length = *context;
  event.duration_ms = *duration;
  event.traditional = *traditional;
  auto candidates = DecodeCandidates(fields[19]);
  if (!candidates) return std::nullopt;
  event.candidates = std::move(*candidates);
  if (!v1) {
    auto ranking = DecodeRanking(fields[20]);
    if (!ranking) return std::nullopt;
    event.ranking = std::move(*ranking);
  }
  if (!v1 && !v2) {
    const auto commit_id = IntegerField<std::uint64_t>(fields[21]);
    const auto flags = fields[22];
    const auto origin = flags.size() == 3 ? kOrigins.find(flags[0]) : kOrigins.npos;
    const auto observed = flags.size() == 3 ? FlagField(flags.substr(1, 1)) : std::nullopt;
    const auto verified = flags.size() == 3 ? FlagField(flags.substr(2, 1)) : std::nullopt;
    const auto dropped = IntegerField<std::uint32_t>(fields[23]);
    auto steps = DecodeSteps(fields[24]);
    if (!commit_id || origin == kOrigins.npos || !observed || !verified || !dropped || !steps) {
      return std::nullopt;
    }
    event.commit_id = *commit_id;
    event.origin = static_cast<TextOrigin>(origin);
    event.edits_observed = *observed;
    event.verified = *verified;
    event.dropped_steps = *dropped;
    event.steps = std::move(*steps);
  }
  return event;
}

UsageSummary Aggregate(std::span<const Event> events, const AggregateOptions& options) {
  UsageSummary summary;
  summary.rank_histogram.assign(10, 0);
  using SessionKey = std::pair<std::uint64_t, std::uint64_t>;
  struct LastPick {
    std::uint64_t composition = 0;
    std::wstring pinyin;
    std::wstring chosen;
    std::int64_t time_ms = 0;
  };
  // An engine commit whose later deletion the client would report.
  struct Commit {
    std::wstring pinyin;
    std::wstring text;
    bool first_choice = false;  // Every selection of the composition was rank 0.
    bool trimmed = false;
    bool deleted = false;
  };
  struct SessionState {
    std::uint64_t composition = 0;
    std::uint32_t selections_in_composition = 0;
    bool only_first_choices = true;
    std::optional<LastPick> last_pick;
    std::map<std::uint64_t, Commit> commits;
    // Deletions not yet followed by a retype: fully deleted engine commits by
    // id, i.e. in document order, the order in which they are retyped.
    std::set<std::uint64_t> awaiting_retype;
    bool in_delete_run = false;
    bool trimmed_in_run = false;
    std::int64_t last_delete_ms = 0;
  };
  std::map<SessionKey, SessionState> sessions;
  std::set<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>> compositions;
  std::set<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>> with_backspace;
  std::set<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>> traced;
  std::map<std::pair<std::wstring, std::wstring>, WordPick> words;
  std::vector<std::uint32_t> durations;

  for (const Event& event : events) {
    ++summary.events;
    SessionState& state = sessions[{event.run, event.session}];
    if (event.kind == EventKind::kText) {
      ++(event.origin == TextOrigin::kPunctuation ? summary.punctuation_commits
                                                  : summary.raw_text_commits);
      state.in_delete_run = false;
      continue;
    }
    if (event.kind == EventKind::kDelete) {
      ++summary.backspaces_after_commit;
      if (event.verified) ++summary.backspaces_after_commit_verified;
      if (!state.in_delete_run) ++summary.delete_runs;
      state.in_delete_run = true;
      state.last_delete_ms = event.time_ms;
      const auto commit = state.commits.find(event.commit_id);
      if (commit == state.commits.end()) continue;  // Punctuation, raw text or unknown.
      if (event.partial) {
        commit->second.trimmed = true;
        state.trimmed_in_run = true;
      } else {
        commit->second.deleted = true;
        state.trimmed_in_run = false;
        state.awaiting_retype.insert(event.commit_id);
      }
      continue;
    }
    const auto composition_key = std::make_tuple(event.run, event.session, event.composition);
    compositions.insert(composition_key);
    if (event.backspaces > 0) with_backspace.insert(composition_key);
    if (!event.steps.empty()) traced.insert(composition_key);
    for (const auto& step : event.steps) {
      switch (step.kind) {
        case StepKind::kLetter:
        case StepKind::kSeparator: ++summary.letter_keys; break;
        case StepKind::kBackspace: ++summary.composition_backspaces; break;
        case StepKind::kPageUp:
        case StepKind::kPageDown: ++summary.page_turns; break;
        case StepKind::kSelect: break;
      }
    }
    state.in_delete_run = false;
    if (state.composition != event.composition) {
      state.composition = event.composition;
      state.selections_in_composition = 0;
      state.only_first_choices = true;
    }
    if (event.kind == EventKind::kCancel) {
      ++summary.cancels;
      continue;
    }
    if (event.kind == EventKind::kAbandon) {
      ++summary.abandoned;
      continue;
    }

    ++summary.selections;
    if (event.partial) ++summary.partial_selections;
    if (event.page > 0) ++summary.selections_after_paging;
    const auto rank = event.rank();
    const bool first = rank == 0;
    state.only_first_choices = state.only_first_choices && first;
    const std::wstring pinyin = PinyinLetters(event.keys);
    Count(&summary.overall, first);
    Count(&summary.by_engine[event.engine.empty() ? std::string("unknown") : event.engine], first);
    ++summary.rank_histogram[std::min<std::uint32_t>(rank, 9)];
    Count(&summary.by_context[ContextBucket(event.left_context_length)], first);
    Count(&summary.by_length[LengthBucket(pinyin.size())], first);
    durations.push_back(event.duration_ms);

    // A finished composition right after deletions is the retype: match it to
    // the first deleted commit with the same pinyin, else call it other input.
    bool observed_correction = false;
    if (!event.partial) {
      const bool in_window =
          event.time_ms >= state.last_delete_ms &&
          event.time_ms - state.last_delete_ms <=
              static_cast<std::int64_t>(options.correction_window_ms);
      if (!in_window) state.awaiting_retype.clear();
      if (!state.awaiting_retype.empty()) {
        auto match = std::find_if(
            state.awaiting_retype.begin(), state.awaiting_retype.end(),
            [&](const auto id) { return state.commits.at(id).pinyin == pinyin; });
        if (match == state.awaiting_retype.end()) {
          ++summary.retyped_other_input;
          match = state.awaiting_retype.begin();
        } else if (state.commits.at(*match).text == event.commit) {
          ++summary.retyped_same_text;
        } else {
          observed_correction = true;
        }
        state.awaiting_retype.erase(state.awaiting_retype.begin(), std::next(match));
      } else if (state.trimmed_in_run && in_window) {
        ++summary.retyped_after_trim;
      }
      state.trimmed_in_run = false;
      if (event.edits_observed && event.commit_id != 0) {
        state.commits[event.commit_id] =
            Commit{pinyin, event.commit, state.only_first_choices, false, false};
      }
    }

    // Only a composition's single, complete selection maps its whole pinyin to
    // the chosen text; partial selections and their continuations do not.
    const bool whole = !event.partial && state.selections_in_composition == 0;
    ++state.selections_in_composition;
    if (!whole) {
      if (observed_correction) {
        ++summary.corrections;
        ++summary.corrections_observed;
      }
      state.last_pick.reset();
      continue;
    }
    const std::wstring shown_first = event.candidates.empty() ? L"" : event.candidates.front();
    const bool looks_corrected = state.last_pick.has_value() &&
                                 state.last_pick->composition != event.composition &&
                                 state.last_pick->pinyin == pinyin &&
                                 state.last_pick->chosen != event.chosen &&
                                 event.time_ms >= state.last_pick->time_ms &&
                                 event.time_ms - state.last_pick->time_ms <=
                                     static_cast<std::int64_t>(options.correction_window_ms);
    const bool inferred = looks_corrected && !observed_correction && !event.edits_observed;
    const bool corrected = observed_correction || inferred;
    if (corrected) ++summary.corrections;
    if (observed_correction) ++summary.corrections_observed;
    if (inferred) ++summary.corrections_inferred;
    if (looks_corrected && !corrected) ++summary.corrections_unconfirmed;
    if ((rank > 0 || corrected) && IsReportableWord(pinyin, event.chosen)) {
      WordPick& row = words[{pinyin, event.chosen}];
      row.pinyin = pinyin;
      row.word = event.chosen;
      row.shown_first = shown_first;
      if (rank > 0) {
        ++row.picks;
        row.rank_sum += rank;
      }
      if (corrected) ++row.corrections;
    }
    state.last_pick = LastPick{event.composition, pinyin, event.chosen, event.time_ms};
  }

  summary.compositions = compositions.size();
  summary.compositions_with_backspace = with_backspace.size();
  summary.traced_compositions = traced.size();
  for (const auto& [key, state] : sessions) {
    for (const auto& [id, commit] : state.commits) {
      ++summary.observed_commits;
      if (commit.deleted) {
        ++summary.commits_deleted;
      } else if (commit.trimmed) {
        ++summary.commits_trimmed;
      } else if (commit.first_choice) {
        ++summary.first_choice_kept;
      }
    }
  }
  if (!durations.empty()) {
    std::sort(durations.begin(), durations.end());
    summary.median_duration_ms = durations[durations.size() / 2];
  }
  for (auto& [key, row] : words) {
    if (row.picks + row.corrections >= options.minimum_word_count) {
      summary.words.push_back(std::move(row));
    }
  }
  std::sort(summary.words.begin(), summary.words.end(), [](const auto& a, const auto& b) {
    const auto ta = a.picks + a.corrections;
    const auto tb = b.picks + b.corrections;
    if (ta != tb) return ta > tb;
    return std::tie(a.pinyin, a.word) < std::tie(b.pinyin, b.word);
  });
  if (summary.words.size() > options.maximum_word_rows) {
    summary.words.resize(options.maximum_word_rows);
  }
  return summary;
}

std::string SummaryToJson(const UsageSummary& summary, std::string_view month) {
  std::string out = "{\n  \"schema\": \"ziliu.usage-summary.v2\",\n  \"month\": ";
  JsonString(month, &out);
  out += ",\n  \"note\": \"De-identified aggregate of the local selection log: counts and "
         "rates only. Raw events stay on the input machine.\",\n";
  out += "  \"events\": " + std::to_string(summary.events) + ",\n";
  out += "  \"compositions\": " + std::to_string(summary.compositions) + ",\n";
  out += "  \"selections\": " + std::to_string(summary.selections) + ",\n";
  out += "  \"partial_selections\": " + std::to_string(summary.partial_selections) + ",\n";
  out += "  \"cancels\": " + std::to_string(summary.cancels) + ",\n";
  out += "  \"compositions_with_backspace\": " +
         std::to_string(summary.compositions_with_backspace) + ",\n";
  out += "  \"backspace_rate\": " +
         Ratio(summary.compositions_with_backspace, summary.compositions) + ",\n";
  out += "  \"corrections\": " + std::to_string(summary.corrections) + ",\n";
  out += "  \"correction_rate\": " + Ratio(summary.corrections, summary.selections) + ",\n";
  const auto count = [&out](std::string_view name, std::uint64_t value) {
    out += "    \"" + std::string(name) + "\": " + std::to_string(value) + ",\n";
  };
  out += "  \"correction_evidence\": {\"observed\": " +
         std::to_string(summary.corrections_observed) +
         ", \"inferred\": " + std::to_string(summary.corrections_inferred) +
         ", \"unconfirmed\": " + std::to_string(summary.corrections_unconfirmed) + "},\n";
  out += "  \"abandoned\": " + std::to_string(summary.abandoned) + ",\n";
  out += "  \"keys\": {\n";
  count("traced_compositions", summary.traced_compositions);
  count("letters", summary.letter_keys);
  count("composition_backspaces", summary.composition_backspaces);
  count("page_turns", summary.page_turns);
  count("selections_after_paging", summary.selections_after_paging);
  count("punctuation_commits", summary.punctuation_commits);
  out += "    \"raw_text_commits\": " + std::to_string(summary.raw_text_commits) + "\n  },\n";
  out += "  \"after_commit\": {\n";
  count("observed_commits", summary.observed_commits);
  count("backspaces", summary.backspaces_after_commit);
  count("backspaces_verified", summary.backspaces_after_commit_verified);
  count("delete_runs", summary.delete_runs);
  count("commits_deleted", summary.commits_deleted);
  count("commits_trimmed", summary.commits_trimmed);
  count("first_choice_kept", summary.first_choice_kept);
  count("retyped_corrected", summary.corrections_observed);
  count("retyped_same_text", summary.retyped_same_text);
  count("retyped_other_input", summary.retyped_other_input);
  count("retyped_after_trim", summary.retyped_after_trim);
  out += "    \"deleted_rate\": " + Ratio(summary.commits_deleted, summary.observed_commits) +
         ",\n    \"first_choice_kept_rate\": " +
         Ratio(summary.first_choice_kept, summary.observed_commits) + "\n  },\n";
  out += "  \"median_duration_ms\": " + std::to_string(summary.median_duration_ms) + ",\n";
  out += "  \"overall\": ";
  JsonBucket(summary.overall, &out);
  out += ",\n  \"rank_histogram\": [";
  for (std::size_t i = 0; i < summary.rank_histogram.size(); ++i) {
    if (i != 0) out += ", ";
    out += std::to_string(summary.rank_histogram[i]);
  }
  out += "],\n  \"by_engine\": ";
  JsonBucketMap(summary.by_engine, &out);
  out += ",\n  \"by_left_context_length\": ";
  JsonBucketMap(summary.by_context, &out);
  out += ",\n  \"by_pinyin_letters\": ";
  JsonBucketMap(summary.by_length, &out);
  out += ",\n  \"word_rows\": " + std::to_string(summary.words.size()) + "\n}\n";
  return out;
}

std::string WordPicksToTsv(const UsageSummary& summary) {
  std::string out = "pinyin\tword\tpicks_below_first\tcorrections\tmean_rank\tshown_first\n";
  for (const auto& row : summary.words) {
    char mean[32] = "";
    if (row.picks != 0) {
      std::snprintf(mean, sizeof(mean), "%.2f",
                    static_cast<double>(row.rank_sum) / static_cast<double>(row.picks));
    }
    out += TsvCell(row.pinyin) + "\t" + TsvCell(row.word) + "\t" + std::to_string(row.picks) +
           "\t" + std::to_string(row.corrections) + "\t" + mean + "\t" +
           TsvCell(Clip(row.shown_first, 8)) + "\n";
  }
  return out;
}

}  // namespace ziliu::core::usage
