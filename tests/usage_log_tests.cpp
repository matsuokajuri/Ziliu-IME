#include "ziliu/core/session_host.h"
#include "ziliu/core/usage_log.h"

#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace {

namespace usage = ziliu::core::usage;
using ziliu::core::ipc::Command;
using ziliu::core::ipc::Request;

int failures = 0;

void Expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

// Two-letter syllables; selecting the first candidate of a longer input
// consumes one syllable and leaves the rest pending (a partial selection).
class FakeEngine final : public ziliu::core::Engine {
 public:
  void Reset() override { preedit_.clear(); }
  bool ProcessLetter(wchar_t letter) override {
    preedit_.push_back(letter);
    return true;
  }
  bool ProcessSeparator() override { return !preedit_.empty(); }
  bool Backspace() override {
    if (preedit_.empty()) return false;
    preedit_.pop_back();
    return true;
  }
  bool PageUp() override { return true; }
  bool PageDown() override { return true; }
  void SetCandidatePageSize(std::size_t) override {}
  void SetCandidateWindowPageCount(std::size_t) override {}
  void SetTraditional(bool) override {}
  void SetChineseCandidatesOnly(bool) override {}
  ziliu::core::SelectionResult Select(std::size_t index) override {
    if (preedit_.empty() || index > 2) return {};
    if (preedit_.size() > 2 && index == 0) {
      preedit_.erase(0, 2);
      return {true, L""};
    }
    const std::wstring words[] = {L"油箱", L"邮箱", L"又想"};
    preedit_.clear();
    return {true, words[index]};
  }
  std::vector<ziliu::core::RankingGroup> LastRankingGroups() override {
    ziliu::core::RankingGroup plain{false, {}};
    plain.rows.push_back({L"油箱", {}, 1.5});
    plain.rows.push_back({L"邮箱", {}, 0.5});
    ziliu::core::RankingGroup context{true, {}};
    context.rows.push_back({L"邮箱", {}, 2.0});
    context.rows.push_back({L"油箱", {}, 1.0});
    context.rows[0].features[6] = 0;
    context.rows[1].features[6] = 1;
    return {plain, context};
  }
  [[nodiscard]] ziliu::core::CompositionSnapshot Snapshot() const override {
    if (preedit_.empty()) return {};
    return {preedit_, {{L"油箱", L"", 0}, {L"邮箱", L"", 0}, {L"又想", L"", 0}}, 0};
  }

 private:
  std::wstring preedit_;
};

std::uint64_t Create(ziliu::core::SessionHost& host, bool restricted) {
  Request request{1, 0, Command::kCreateSession, restricted ? 1U : 0U};
  return host.Handle(request).session_id;
}

void Send(ziliu::core::SessionHost& host, std::uint64_t session, Command command,
          std::uint32_t value = 0) {
  static_cast<void>(host.Handle(Request{2, session, command, value}));
}

void Type(ziliu::core::SessionHost& host, std::uint64_t session, std::wstring_view letters) {
  for (const wchar_t letter : letters) Send(host, session, Command::kInputLetter, letter);
}

void SetContext(ziliu::core::SessionHost& host, std::uint64_t session, std::wstring text) {
  Request request{3, session, Command::kSetLeftContext, 0};
  request.left_context = std::move(text);
  static_cast<void>(host.Handle(request));
}

void TestEncoding() {
  usage::Event event;
  event.time_ms = 1'765'000'000'123;
  event.engine = "cassotis";
  event.run = 0x0123456789abcdefULL;
  event.session = 7;
  event.composition = 3;
  event.keys = L"you'xiang";
  event.preedit = L"you xiang";
  event.page = 1;
  event.index = 2;
  event.page_size = 5;
  event.chosen = L"邮箱\t\\";
  event.commit = L"邮箱\n";
  event.partial = true;
  event.backspaces = 4;
  event.left_context_length = 12;
  event.duration_ms = 900;
  event.traditional = true;
  event.candidates = {L"油箱", L"邮\x1f箱", L"𠮷"};
  ziliu::core::RankingGroup group{true, {}};
  ziliu::core::RankingRow row{L"邮\x1d箱\x1e", {}, -1.25};
  for (std::size_t i = 0; i < row.features.size(); ++i) row.features[i] = 0.5 * double(i) - 3;
  group.rows = {row, row};
  group.rows[1].text = L"油箱";
  event.ranking = group;
  const auto line = usage::EncodeEvent(event);
  Expect(line.find('\n') == std::string::npos, "encoded event is a single line");
  const auto decoded = usage::DecodeEvent(line);
  Expect(decoded.has_value() && *decoded == event, "event round-trips with escapes and surrogates");
  Expect(event.rank() == 7, "rank counts earlier pages");

  Expect(!usage::DecodeEvent("").has_value(), "empty line rejected");

  usage::Event plain_event = event;
  plain_event.ranking.reset();
  std::string v1 = usage::EncodeEvent(plain_event);
  Expect(v1.ends_with("\t"), "absent ranking is an empty last field");
  v1.pop_back();
  v1.replace(0, 2, "z1");
  const auto old = usage::DecodeEvent(v1);
  Expect(old.has_value() && *old == plain_event, "z1 lines from the previous version decode");
  std::string broken = line;
  broken.replace(broken.rfind(','), 1, ";");
  Expect(!usage::DecodeEvent(broken).has_value(), "malformed ranking rejected");
  Expect(!usage::DecodeEvent(line.substr(0, line.size() / 2)).has_value(), "truncated line rejected");
  std::string bad = line;
  bad.replace(0, 2, "z9");
  Expect(!usage::DecodeEvent(bad).has_value(), "unknown version rejected");
  Expect(!usage::DecodeEvent(line + "\textra").has_value(), "extra field rejected");

  usage::Event big;
  big.keys = std::wstring(500, L'a');
  big.candidates.assign(20, std::wstring(100, L'字'));
  const auto clipped = usage::DecodeEvent(usage::EncodeEvent(big));
  Expect(clipped && clipped->keys.size() == usage::kMaximumKeys &&
             clipped->candidates.size() == usage::kMaximumLoggedCandidates &&
             clipped->candidates[0].size() == usage::kMaximumCandidateLength,
         "oversized fields are clipped on encode");
}

void TestSessionTracking() {
  std::vector<usage::Event> events;
  std::uint64_t now = 1000;
  ziliu::core::SessionHost host([](bool) { return std::make_unique<FakeEngine>(); });
  host.SetUsageObserver([&](usage::Event&& event) { events.push_back(std::move(event)); },
                        [&] { return now += 10; });

  const auto ordinary = Create(host, false);
  Send(host, ordinary, Command::kSetCandidatePageSize, 5);
  SetContext(host, ordinary, L"请把合同扫描后发到我的电子");
  Type(host, ordinary, L"yoy");
  Send(host, ordinary, Command::kBackspace);
  Type(host, ordinary, L"u");
  Send(host, ordinary, Command::kInputSeparator);
  Type(host, ordinary, L"xi");
  Send(host, ordinary, Command::kPageDown);
  Send(host, ordinary, Command::kSelectCandidate, 1);
  Expect(events.size() == 1, "one selection event");
  if (events.size() == 1) {
    const auto& e = events[0];
    Expect(e.kind == usage::EventKind::kSelect && e.session == ordinary && e.composition == 1,
           "selection identifies its session and composition");
    Expect(e.keys == L"you'xi", "keys follow letters, separators and backspace");
    Expect(e.backspaces == 1, "backspaces counted");
    Expect(e.left_context_length == 13, "left context length recorded");
    Expect(e.page == 1 && e.index == 1 && e.page_size == 5 && e.rank() == 6, "page and index recorded");
    Expect(e.chosen == L"邮箱" && e.commit == L"邮箱" && !e.partial, "chosen and commit recorded");
    Expect(e.candidates.size() == 3 && e.candidates[0] == L"油箱", "candidate page recorded");
    Expect(e.duration_ms > 0, "duration measured");
    Expect(e.ranking.has_value() && e.ranking->with_context && e.ranking->rows.size() == 2 &&
               e.ranking->rows[0].text == L"邮箱",
           "the last ranking group with the chosen word is kept");
    const auto line = usage::EncodeEvent(e);
    Expect(line.find(usage::ToUtf8(L"扫描")) == std::string::npos,
           "left-context text never enters the log");
  }

  // Next composition: context is consumed once, partial selection, then cancel.
  Type(host, ordinary, L"youxiang");
  Send(host, ordinary, Command::kSelectCandidate, 0);
  Send(host, ordinary, Command::kReset);
  Expect(events.size() == 3, "partial selection and cancel reported");
  if (events.size() == 3) {
    Expect(events[1].partial && events[1].commit.empty() && events[1].chosen == L"油箱" &&
               events[1].composition == 2 && events[1].left_context_length == 0 &&
               events[1].page == 0,
           "partial selection flagged; context length not reused");
    Expect(events[2].kind == usage::EventKind::kCancel && events[2].composition == 2 &&
               events[2].keys == L"youxiang",
           "cancel reports the composition");
  }
  Send(host, ordinary, Command::kReset);
  Expect(events.size() == 3, "reset without pending input is not an event");

  // Restricted sessions never produce events, whatever they do.
  const auto restricted = Create(host, true);
  SetContext(host, restricted, L"secret");
  Type(host, restricted, L"mima");
  Send(host, restricted, Command::kSelectCandidate, 0);
  Type(host, restricted, L"mi");
  Send(host, restricted, Command::kReset);
  Expect(events.size() == 3, "restricted session is never logged");

  // Without an observer nothing is tracked or emitted.
  ziliu::core::SessionHost quiet([](bool) { return std::make_unique<FakeEngine>(); });
  const auto session = Create(quiet, false);
  Type(quiet, session, L"ni");
  Send(quiet, session, Command::kSelectCandidate, 0);
}

usage::Event Pick(std::uint64_t composition, std::int64_t time, std::wstring keys,
                  std::wstring chosen, std::uint32_t index, std::vector<std::wstring> page) {
  usage::Event e;
  e.engine = "cassotis";
  e.run = 9;
  e.session = 1;
  e.composition = composition;
  e.time_ms = time;
  e.keys = std::move(keys);
  e.chosen = std::move(chosen);
  e.commit = e.chosen;
  e.index = index;
  e.page_size = 5;
  e.candidates = std::move(page);
  return e;
}

void TestAggregate() {
  const std::vector<std::wstring> page = {L"又想", L"邮箱", L"油箱"};
  std::vector<usage::Event> events = {
      Pick(1, 1000, L"youxiang", L"又想", 0, page),
      // Deleted and retyped within the window: a correction to 邮箱.
      Pick(2, 5000, L"youxiang", L"邮箱", 1, page),
      Pick(3, 9000, L"you'xiang", L"邮箱", 1, page),
      Pick(4, 10000, L"nihao", L"你好", 0, {L"你好"}),
      // A long sentence below first place: counted, never listed.
      Pick(5, 20000, L"jintiantianqihenhao", L"今天天气很好", 1, {L"今天天气很", L"今天天气很好"}),
      Pick(6, 30000, L"mima", L"密码", 2, {L"米麻", L"秘密", L"密码"}),
  };
  usage::Event cancel = Pick(7, 31000, L"zzz", L"", 0, {});
  cancel.kind = usage::EventKind::kCancel;
  cancel.chosen.clear();
  cancel.backspaces = 2;
  events.push_back(cancel);

  const auto summary = usage::Aggregate(events);
  Expect(summary.events == 7 && summary.selections == 6 && summary.cancels == 1, "event counts");
  Expect(summary.compositions == 7 && summary.compositions_with_backspace == 1, "composition counts");
  Expect(summary.overall.first_choice == 2 && summary.overall.selections == 6, "first-choice rate");
  Expect(summary.corrections == 1, "one correction detected");
  Expect(summary.rank_histogram[0] == 2 && summary.rank_histogram[1] == 3 &&
             summary.rank_histogram[2] == 1,
         "rank histogram");
  Expect(summary.by_length.at("13+").selections == 1 && summary.by_length.at("7-12").selections == 3,
         "pinyin length buckets");
  Expect(summary.words.size() == 1 && summary.words[0].word == L"邮箱" &&
             summary.words[0].pinyin == L"youxiang" && summary.words[0].picks == 2 &&
             summary.words[0].corrections == 1 && summary.words[0].shown_first == L"又想",
         "word rows need two observations; separators ignored");

  usage::AggregateOptions single;
  single.minimum_word_count = 1;
  const auto all = usage::Aggregate(events, single);
  bool long_listed = false;
  for (const auto& row : all.words) long_listed |= row.word.size() > 4;
  Expect(all.words.size() == 2 && !long_listed, "long selections never become word rows");

  const auto json = usage::SummaryToJson(summary, "2026-12");
  const auto tsv = usage::WordPicksToTsv(all);
  for (const auto* forbidden : {L"今天天气", L"jintian"}) {
    Expect(json.find(usage::ToUtf8(forbidden)) == std::string::npos &&
               tsv.find(usage::ToUtf8(forbidden)) == std::string::npos,
           "sentences and their pinyin never leave the aggregate");
  }
  Expect(json.find("\"first_choice_rate\": 0.3333") != std::string::npos, "rate serialized");
  Expect(tsv.find("youxiang\t" + usage::ToUtf8(L"邮箱") + "\t2\t1\t1.00") != std::string::npos,
         "word row serialized");

  // Partial selections and their continuation never map pinyin to a word.
  usage::Event partial = Pick(10, 40000, L"youxiang", L"有", 1, page);
  partial.partial = true;
  usage::Event rest = Pick(10, 40500, L"youxiang", L"想", 1, page);
  const std::vector<usage::Event> split = {partial, rest};
  Expect(usage::Aggregate(split, single).words.empty(), "partial selections are not word rows");
}

}  // namespace

int main() {
  TestEncoding();
  TestSessionTracking();
  TestAggregate();
  if (failures != 0) {
    std::cerr << failures << " usage log test(s) failed\n";
    return EXIT_FAILURE;
  }
  std::cout << "usage log tests passed\n";
  return EXIT_SUCCESS;
}
