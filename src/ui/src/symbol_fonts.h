#pragma once

#include <dwrite_2.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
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

// Chinese characters outside the block every Chinese font covers.
inline bool HasRareHan(std::wstring_view text) {
  for (std::size_t index = 0; index < text.size(); ++index) {
    const wchar_t unit = text[index];
    if ((unit >= 0x3400 && unit <= 0x4DBF) || (unit >= 0xF900 && unit <= 0xFAFF)) return true;
    // Planes 2 and 3 hold nothing but Chinese characters.
    if (unit >= 0xD840 && unit <= 0xD8BF && index + 1 < text.size()) return true;
  }
  return false;
}

// Chinese characters the candidate font lacks, in ordinary sans-serif fonts with
// many characters, where installed. Windows itself would go to SimSun-ExtB and
// other serif fonts. What none of these has is still left to Windows.
inline constexpr const wchar_t* kHanFallbackFamilies[] = {
    L"Source Han Sans SC", L"Noto Sans SC",  L"Microsoft YaHei UI", L"MiSans L3",
    L"Plangothic P1",      L"Plangothic P2", L"致一黑體_傳承形",    L"ZevHeiTC-N Dev",
    L"Chiron Hei HK",      L"WenYuan Sans SC", L"WenQuanYi Zen Hei"};

inline Microsoft::WRL::ComPtr<IDWriteFontFallback> CreateHanFallback(
    IDWriteFactory* factory, const wchar_t* const* families = kHanFallbackFamilies,
    std::size_t family_count = std::size(kHanFallbackFamilies)) {
  Microsoft::WRL::ComPtr<IDWriteFactory2> factory2;
  Microsoft::WRL::ComPtr<IDWriteFontFallbackBuilder> builder;
  Microsoft::WRL::ComPtr<IDWriteFontFallback> system;
  Microsoft::WRL::ComPtr<IDWriteFontFallback> fallback;
  if (factory == nullptr || FAILED(factory->QueryInterface(IID_PPV_ARGS(&factory2))) ||
      FAILED(factory2->CreateFontFallbackBuilder(&builder)) ||
      FAILED(factory2->GetSystemFontFallback(&system))) {
    return nullptr;
  }
  constexpr DWRITE_UNICODE_RANGE kHan[] = {
      {0x3400, 0x4DBF}, {0x4E00, 0x9FFF}, {0xF900, 0xFAFF}, {0x20000, 0x3FFFD}};
  // One mapping each: a font without the character passes it on to the next.
  for (std::size_t index = 0; index < family_count; ++index) {
    const wchar_t* family = families[index];
    if (FAILED(builder->AddMapping(kHan, static_cast<UINT32>(std::size(kHan)), &family, 1))) {
      return nullptr;
    }
  }
  if (FAILED(builder->AddMappings(system.Get())) || FAILED(builder->CreateFontFallback(&fallback))) {
    return nullptr;
  }
  return fallback;
}

inline void UseHanFallback(IDWriteFontFallback* fallback, IDWriteTextFormat* format) {
  Microsoft::WRL::ComPtr<IDWriteTextFormat1> format1;
  if (fallback != nullptr && format != nullptr &&
      SUCCEEDED(format->QueryInterface(IID_PPV_ARGS(&format1)))) {
    static_cast<void>(format1->SetFontFallback(fallback));
  }
}

// Whether GDI would have to find another font for a Chinese character in `text`:
// it knows nothing of the fallback above.
inline bool LacksHan(HDC dc, std::wstring_view text) {
  if (text.empty()) return false;
  std::vector<WORD> glyphs(text.size());
  if (GetGlyphIndicesW(dc, text.data(), static_cast<int>(text.size()), glyphs.data(),
                       GGI_MARK_NONEXISTING_GLYPHS) == GDI_ERROR) {
    return false;
  }
  for (std::size_t index = 0; index < text.size(); ++index) {
    const wchar_t unit = text[index];
    // Glyph indices are per UTF-16 unit, so they say nothing about the planes.
    if (unit >= 0xD840 && unit <= 0xD8BF) return true;
    if (((unit >= 0x3400 && unit <= 0x9FFF) || (unit >= 0xF900 && unit <= 0xFAFF)) &&
        glyphs[index] == 0xFFFF) {
      return true;
    }
  }
  return false;
}

// `text` with an ordinary Chinese character for each emoji, mathematical sign and
// rare character: what a neighbour of it looks like.
inline std::wstring OrdinaryText(std::wstring_view text, const std::vector<TextRun>& emoji,
                                 const std::vector<TextRun>& math) {
  std::wstring ordinary(text);
  for (const auto* runs : {&emoji, &math}) {
    for (const auto& run : *runs) ordinary.replace(run.start, run.length, run.length, L'\u56FD');
  }
  for (std::size_t index = 0; index < ordinary.size(); ++index) {
    if (!HasRareHan(std::wstring_view(ordinary).substr(index, 2))) continue;
    const bool pair = ordinary[index] >= 0xD840 && ordinary[index] <= 0xD8BF;
    if (pair || HasRareHan(std::wstring_view(ordinary).substr(index, 1))) {
      ordinary.replace(index, pair ? 2 : 1, 1, L'\u56FD');
    }
  }
  return ordinary;
}

// Emoji and mathematics use fonts made for them whether or not the candidate
// font has the characters; DirectWrite still falls back for what those lack.
inline void UseSymbolFonts(IDWriteFactory* factory, IDWriteTextFormat* format,
                           IDWriteTextLayout* layout, std::wstring_view text) {
  const auto emoji = FindEmojiRuns(text);
  const auto math = FindMathRuns(text, emoji);
  if (emoji.empty() && math.empty() && !HasRareHan(text)) return;
  // Cambria Math has lines several times as high as its text, and emoji lines
  // and fallback lines are higher too. Keep the line and the baseline the same text has with
  // ordinary characters, so that neighbours stay aligned. Its label counts: a candidate font
  // without Chinese has another baseline than the font its characters come from.
  Microsoft::WRL::ComPtr<IDWriteTextLayout> ordinary;
  DWRITE_LINE_METRICS line{};
  UINT32 lines = 0;
  const std::wstring plain = OrdinaryText(text, emoji, math);
  if (SUCCEEDED(factory->CreateTextLayout(plain.c_str(), static_cast<UINT32>(plain.size()), format,
                                          1.0e6F, 1000.0F, &ordinary)) &&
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
