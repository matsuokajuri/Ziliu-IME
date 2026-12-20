#pragma once

#include <dwrite.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

namespace ziliu::ui::detail {

struct TextRun final {
  std::uint32_t start = 0;
  std::uint32_t length = 0;
  bool operator==(const TextRun&) const = default;
};

// The emoji in `text`, each whole: a keycap with its digit, joined people, a
// flag, a face with its skin tone. DirectWrite picks fonts by character, so
// text fonts that have the digit would otherwise leave the keycap behind as a
// box. Characters that ask for text style (U+FE0E) are left alone.
inline std::vector<TextRun> FindEmojiRuns(std::wstring_view text) {
  struct Point {
    std::uint32_t value;
    std::uint32_t start;
    std::uint32_t length;
  };
  std::vector<Point> points;
  for (std::uint32_t index = 0; index < text.size();) {
    const std::uint32_t unit = text[index];
    if (unit >= 0xD800 && unit <= 0xDBFF && index + 1 < text.size() &&
        text[index + 1] >= 0xDC00 && text[index + 1] <= 0xDFFF) {
      points.push_back({0x10000 + ((unit - 0xD800) << 10) + (text[index + 1] - 0xDC00U), index, 2});
      index += 2;
    } else {
      points.push_back({unit, index, 1});
      index += 1;
    }
  }
  constexpr std::uint32_t kJoiner = 0x200D;
  constexpr std::uint32_t kKeycap = 0x20E3;
  constexpr std::uint32_t kEmojiStyle = 0xFE0F;
  const auto value_at = [&points](std::size_t index) {
    return index < points.size() ? points[index].value : 0U;
  };
  const auto regional = [](std::uint32_t value) { return value >= 0x1F1E6 && value <= 0x1F1FF; };
  std::vector<TextRun> runs;
  for (std::size_t index = 0; index < points.size();) {
    const std::uint32_t value = points[index].value;
    const std::uint32_t next = value_at(index + 1);
    const bool starts = (value >= 0x1F000 && value <= 0x1FAFF && next != 0xFE0E) ||
                        (value != kJoiner && value != kEmojiStyle && value != kKeycap &&
                         value > 0x20 &&
                         (next == kEmojiStyle || next == kKeycap || next == kJoiner ||
                          (next >= 0x1F3FB && next <= 0x1F3FF)));
    if (!starts) {
      ++index;
      continue;
    }
    std::size_t end = index + 1;
    if (regional(value) && regional(next)) ++end;
    for (; end < points.size(); ++end) {
      const std::uint32_t part = points[end].value;
      const bool joined = points[end - 1].value == kJoiner;
      if (!joined && part != kJoiner && part != kKeycap && part != kEmojiStyle &&
          !(part >= 0x1F3FB && part <= 0x1F3FF) && !(part >= 0xE0020 && part <= 0xE007F)) {
        break;
      }
    }
    const std::uint32_t start = points[index].start;
    runs.push_back({start, points[end - 1].start + points[end - 1].length - start});
    index = end;
  }
  return runs;
}

inline bool IsMathCharacter(wchar_t unit) {
  switch (unit) {
    case 0x00AC: case 0x00B1: case 0x00B2: case 0x00B3: case 0x00B9: case 0x00BC: case 0x00BD:
    case 0x00BE: case 0x00D7: case 0x00F7: case 0x2016: case 0x2032: case 0x2033:
      return true;
    // Letterlike signs that are units, marks or abbreviations, not mathematics.
    case 0x2103: case 0x2109: case 0x2116: case 0x2117: case 0x2120: case 0x2121: case 0x2122:
    case 0x213B:
      return false;
    default:
      return (unit >= 0x0391 && unit <= 0x03F6) ||  // Greek
             (unit >= 0x2070 && unit <= 0x209C) ||  // superscripts and subscripts
             (unit >= 0x2100 && unit <= 0x214F) || (unit >= 0x2150 && unit <= 0x215E) ||
             (unit >= 0x2190 && unit <= 0x21FF) ||  // arrows
             (unit >= 0x2200 && unit <= 0x22FF) || (unit >= 0x2308 && unit <= 0x230B) ||
             (unit >= 0x27C0 && unit <= 0x27FF) || (unit >= 0x2900 && unit <= 0x2AFF);
  }
}

// Mathematical signs outside the emoji `emoji`. Units such as kΩ and μm stay in
// the text font with their letters.
inline std::vector<TextRun> FindMathRuns(std::wstring_view text, const std::vector<TextRun>& emoji) {
  const auto in_emoji = [&emoji](std::uint32_t index) {
    for (const auto& run : emoji) {
      if (index >= run.start && index < run.start + run.length) return true;
    }
    return false;
  };
  const auto is_letter = [&text](std::size_t index) {
    return index < text.size() && ((text[index] >= L'a' && text[index] <= L'z') ||
                                   (text[index] >= L'A' && text[index] <= L'Z'));
  };
  std::vector<TextRun> runs;
  for (std::uint32_t index = 0; index < text.size();) {
    std::uint32_t end = index;
    while (end < text.size() && IsMathCharacter(text[end]) && !in_emoji(end)) ++end;
    if (end == index) {
      ++index;
      continue;
    }
    if (!is_letter(end) && (index == 0 || !is_letter(index - 1U))) runs.push_back({index, end - index});
    index = end;
  }
  return runs;
}

// Emoji and mathematics use fonts made for them whether or not the candidate
// font has the characters; DirectWrite still falls back for what those lack.
inline void UseSymbolFonts(IDWriteFactory* factory, IDWriteTextFormat* format,
                           IDWriteTextLayout* layout, std::wstring_view text) {
  const auto emoji = FindEmojiRuns(text);
  const auto math = FindMathRuns(text, emoji);
  if (emoji.empty() && math.empty()) return;
  // Cambria Math has lines several times as high as its text, and emoji lines
  // are higher too. Keep the line and the baseline an ordinary character of the
  // candidate font has, so that neighbours stay aligned.
  Microsoft::WRL::ComPtr<IDWriteTextLayout> ordinary;
  DWRITE_LINE_METRICS line{};
  UINT32 lines = 0;
  if (SUCCEEDED(factory->CreateTextLayout(L"\u56FD", 1, format, 1000.0F, 1000.0F, &ordinary)) &&
      SUCCEEDED(ordinary->GetLineMetrics(&line, 1, &lines)) && lines == 1) {
    static_cast<void>(
        layout->SetLineSpacing(DWRITE_LINE_SPACING_METHOD_UNIFORM, line.height, line.baseline));
  }
  for (const auto& run : emoji) {
    static_cast<void>(layout->SetFontFamilyName(L"Segoe UI Emoji", {run.start, run.length}));
  }
  for (const auto& run : math) {
    static_cast<void>(layout->SetFontFamilyName(L"Cambria Math", {run.start, run.length}));
  }
}

}  // namespace ziliu::ui::detail
