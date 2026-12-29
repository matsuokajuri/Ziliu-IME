// One Rime scheme end to end in a disposable user folder: real candidates,
// mixed and swapped input, editing, paging, traditional output, and a
// restricted session that uses the scheme's static dictionary and learns nothing.
#include "ziliu/broker/rime_engine.h"

#include <windows.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <string>
#include <tuple>
#include <utility>

namespace {

int failures = 0;
void Expect(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

std::wstring First(ziliu::core::Engine& engine, std::wstring_view keys) {
  engine.Reset();
  for (const wchar_t key : keys) {
    if (!engine.ProcessLetter(key)) return L"<declined>";
  }
  const auto snapshot = engine.Snapshot();
  return snapshot.candidates.empty() ? L"" : snapshot.candidates.front().text;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  auto scheme = ziliu::core::PinyinScheme::kIce;
  for (const auto other : {ziliu::core::PinyinScheme::kFrost, ziliu::core::PinyinScheme::kWanxiang}) {
    if (std::string(argv[1]) == ziliu::core::PinyinSchemeName(other)) scheme = other;
  }
  if (!ziliu::broker::SchemeAvailable(scheme)) {
    std::cout << "scheme data not staged, skipped\n";
    return 77;
  }
  const auto folder = std::filesystem::absolute(argv[2]) /
                      (std::string(argv[1]) + "-" + std::to_string(GetCurrentProcessId()));
  SetEnvironmentVariableW(L"ZILIU_RIME_USER_DATA_DIR", folder.c_str());
  ziliu::broker::WarmUpEngineRuntime(scheme);
  {
    const auto engine = ziliu::broker::CreateEngine(false);
    Expect(engine != nullptr && First(*engine, L"nihao") == L"你好", "full pinyin");
    Expect(First(*engine, L"jiayouzh") == L"加油站", "last syllable as an initial");
    Expect(First(*engine, L"shunbain") == L"顺便", "swapped letters");
    Expect(First(*engine, L"womne") == L"我们", "swapped letters, upstream commented out");

    if (scheme == ziliu::core::PinyinScheme::kFrost) {
      // Neighbouring-key correction, limited by ziliu_correction.lua.
      Expect(First(*engine, L"wiganjin") == L"我赶紧", "a neighbouring key is corrected");
      for (const auto* keys : {L"women", L"nihao", L"zuotian", L"meiyou", L"shunbain"}) {
        static_cast<void>(First(*engine, keys));
        for (const auto& candidate : engine->Snapshot().candidates) {
          const auto& text = candidate.text;
          Expect(text != L"气门" && text != L"不好" && text != L"嘴甜" && text != L"美腿",
                 "readable pinyin offers no corrections");
        }
      }
    }
    if (scheme == ziliu::core::PinyinScheme::kFrost) {
      // A single "l" offers the same two characters first, ordered by the text
      // before the caret; what was learned meanwhile stays behind them.
      const auto two = [&](std::wstring_view context) {
        engine->Reset();
        engine->SetLeftContext(context);
        static_cast<void>(engine->ProcessLetter(L'l'));
        const auto shown = engine->Snapshot().candidates;
        return shown.size() < 2 ? std::wstring() : shown[0].text + shown[1].text;
      };
      for (int round = 0; round < 2; ++round) {
        Expect(two(L"") == L"了来" && two(L"通过") == L"了来" && two(L"压力太小") == L"了来",
               "l without a reason to change the order");
        Expect(two(L"你过") == L"来了" && two(L"直接打出") == L"来了" && two(L"好。") == L"来了",
               "l after text that asks for the other character");
        engine->Reset();
        static_cast<void>(engine->ProcessLetter(L'l'));
        Expect(engine->Snapshot().candidates.front().text == L"了",
               "context does not outlive its composition");
        for (int count = 0; count < 4; ++count) {
          static_cast<void>(First(*engine, L"lei"));
          const auto shown = engine->Snapshot().candidates;
          for (std::size_t index = 0; index < shown.size(); ++index) {
            if (shown[index].text == L"累") {
              static_cast<void>(engine->Select(index));
              break;
            }
          }
        }
      }
      Expect(First(*engine, L"d") == L"的", "single letters keep their first candidate");
      Expect(First(*engine, L"b") == L"吧" && engine->Snapshot().candidates[1].text == L"把",
             "b offers the particle first");
      // A rare character read "bun" must not swallow the start of the next word.
      Expect(First(*engine, L"nengbun") == L"能不能" && First(*engine, L"yebun") == L"也不能" &&
                 First(*engine, L"bun") == L"不能",
             "bu + n is read as two syllables");

      // Common characters stay first however often another one was chosen.
      const auto after = [&](std::wstring_view context, std::wstring_view keys) {
        engine->Reset();
        engine->SetLeftContext(context);
        for (const wchar_t key : keys) static_cast<void>(engine->ProcessLetter(key));
        const auto shown = engine->Snapshot().candidates;
        return shown.empty() ? std::wstring() : shown.front().text;
      };
      const auto learn = [&](std::wstring_view keys, std::wstring_view text) {
        for (int count = 0; count < 3; ++count) {
          static_cast<void>(First(*engine, keys));
          const auto shown = engine->Snapshot().candidates;
          for (std::size_t index = 0; index < shown.size(); ++index) {
            if (shown[index].text == text) {
              static_cast<void>(engine->Select(index));
              break;
            }
          }
        }
      };
      for (const auto& [keys, common, other] :
           {std::tuple{L"zai", L"在", L"再"}, std::tuple{L"ba", L"把", L"吧"},
            std::tuple{L"you", L"有", L"又"}, std::tuple{L"li", L"里", L"离"},
            std::tuple{L"ge", L"个", L"歌"}, std::tuple{L"shi", L"是", L"时"}}) {
        learn(keys, other);
        Expect(First(*engine, keys) == common, "a learned homophone does not displace the usual one");
      }
      Expect(after(L"到", L"shi") == L"时" && after(L"唱", L"ge") == L"歌" &&
                 after(L"这", L"ge") == L"个" && after(L"我", L"shi") == L"是" &&
                 after(L"好。", L"shi") == L"是",
             "ge and shi follow the text before the caret");
      Expect(First(*engine, L"shi") == L"是" && First(*engine, L"shijian") == L"时间",
             "no context, and longer input, are unaffected");
    }
    engine->SetChineseCandidatesOnly(false);
    // Symbols and emoji by pinyin: fifth or later, with the words before them kept.
    const struct {
      const wchar_t* keys;
      const wchar_t* symbol;
    } symbols[] = {{L"pai", L"π"},      {L"genhao", L"√"},  {L"zhengfu", L"±"},
                   {L"jifen", L"∫"},    {L"oumu", L"Ω"},    {L"jiantou", L"→"},
                   {L"xiaoku", L"😂"},  {L"ganga", L"😅"},  {L"jiantouh", nullptr},
                   {L"liuh", L"😅"},    {L"women", nullptr},  {L"quansan", L"③"},
                   {L"luomasi", L"Ⅳ"}, {L"shizuo", nullptr}, {L"shishuji", L"ℝ"},
                   {L"shizhi", L"☝️"}, {L"baiyangzuo", L"♈"}, {L"zeta", L"ζ"}};
    const auto is_symbol = [](const std::wstring& text) {
      return std::ranges::none_of(text, [](wchar_t c) {
        return (c >= 0x3400 && c <= 0x9FFF) || (c < 0x80 && c != L' ');
      });
    };
    for (const bool traditional : {false, true}) {
      engine->SetTraditional(traditional);
      for (const auto& entry : symbols) {
        static_cast<void>(First(*engine, entry.keys));
        const auto shown = engine->Snapshot().candidates;
        for (std::size_t index = 0; index < shown.size() && index < 4; ++index) {
          Expect(!is_symbol(shown[index].text), "the first four places hold no symbol");
        }
        if (entry.symbol != nullptr) {
          Expect(shown.size() > 4 && shown[4].text == entry.symbol,
                 "the symbol is the fifth candidate");
        }
      }
    }
    engine->SetTraditional(false);
    static_cast<void>(First(*engine, L"pai"));
    Expect(engine->Select(4).commit == L"π" && engine->Snapshot().preedit.empty(),
           "a symbol is committed like any candidate");
    engine->SetChineseCandidatesOnly(true);
    Expect(First(*engine, L"nihaoo") != L"<declined>" && engine->Backspace() &&
               engine->Snapshot().candidates.front().text == L"你好",
           "Backspace removes one letter");
    // Backspace after choosing a character for part of the input takes the choice
    // back first; every letter stays deletable and none is left behind.
    static_cast<void>(First(*engine, L"xiagaojinghu"));
    std::size_t single = 0;
    const auto offered = engine->Snapshot().candidates;
    while (single < offered.size() && offered[single].text.size() != 1) ++single;
    Expect(single < offered.size() && engine->Select(single).commit.empty() &&
               !engine->Snapshot().preedit.empty(),
           "a partial choice keeps composing");
    for (int presses = 0; presses < 20 && !engine->Snapshot().preedit.empty(); ++presses) {
      Expect(engine->Backspace(), "Backspace is consumed while anything is composed");
    }
    Expect(engine->Snapshot().preedit.empty() && !engine->Backspace(),
           "then the next Backspace belongs to the application");
    Expect(First(*engine, L"nihao") == L"你好", "and typing goes on as usual");
    const auto before = engine->Snapshot().candidates.front().text;
    Expect(engine->PageDown() && engine->Snapshot().candidates.front().text != before &&
               engine->PageUp() && engine->Snapshot().candidates.front().text == before,
           "paging");
    engine->SetTraditional(true);
    Expect(First(*engine, L"women") == L"我們", "traditional output on");
    // Taiwan standard forms, not OpenCC's older ones, and still chosen by word.
    const struct {
      const wchar_t* keys;
      const wchar_t* text;
    } forms[] = {{L"yinwei", L"因為"},   {L"jiali", L"家裡"},   {L"mianbao", L"麵包"},
                 {L"weisheng", L"衛生"}, {L"xianlu", L"線路"},  {L"qunzhong", L"群眾"},
                 {L"toufa", L"頭髮"},    {L"faxian", L"發現"}, {L"chifan", L"吃飯"}};
    for (const auto& form : forms) {
      static_cast<void>(First(*engine, form.keys));
      const auto shown = engine->Snapshot().candidates;
      Expect(std::ranges::any_of(shown, [&](const auto& c) { return c.text == form.text; }),
             "Taiwan standard forms are offered");
      for (const auto& candidate : shown) {
        Expect(candidate.text.find_first_of(L"爲裏衞麪羣衆喫") == std::wstring::npos,
               "the older forms are not");
      }
    }
    if (scheme == ziliu::core::PinyinScheme::kFrost) {
      for (const auto& [context, first] :
           {std::pair{L"你過", L"來"}, std::pair{L"通過", L"了"}, std::pair{L"說出", L"來"}}) {
        engine->Reset();
        engine->SetLeftContext(context);
        static_cast<void>(engine->ProcessLetter(L'l'));
        Expect(engine->Snapshot().candidates.front().text == first,
               "traditional text before the caret orders l as well");
      }
      engine->Reset();
    }
    engine->SetTraditional(false);
    Expect(First(*engine, L"women") == L"我们", "traditional output off");
    Expect(First(*engine, L"yinwei") == L"因为", "simplified output is unchanged");
    Expect(First(*engine, L"nihao") == L"你好" && engine->Select(0).commit == L"你好", "commit");
  }
  {
    const auto restricted = ziliu::broker::CreateEngine(true);
    Expect(restricted != nullptr, "restricted session");
    if (restricted != nullptr) {
      restricted->SetTraditional(true);
      static_cast<void>(First(*restricted, L"yinwei"));
      const auto converted = restricted->Snapshot().candidates;
      Expect(std::ranges::any_of(converted, [](const auto& c) { return c.text == L"因為"; }),
             "a restricted session uses the same forms");
      restricted->SetTraditional(false);
      const auto usual = First(*restricted, L"shishi");
      Expect(restricted->Snapshot().candidates.size() > 1, "restricted candidates");
      Expect(restricted->Snapshot().candidates.front().annotation.empty() ||
                 scheme == ziliu::core::PinyinScheme::kIce,
             "readings are not shown beside restricted candidates");
      const auto picked = restricted->Select(1);
      Expect(!picked.commit.empty() && First(*restricted, L"shishi") == usual,
             "a restricted choice is not learned");
    }
  }
  if (failures != 0) {
    std::cerr << failures << " Rime scheme test(s) failed for " << argv[1] << '\n';
    return EXIT_FAILURE;
  }
  std::cout << "Rime scheme tests passed for " << argv[1] << '\n';
  return EXIT_SUCCESS;
}
