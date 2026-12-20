#pragma once

#include <dwrite.h>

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

inline void UseEmojiFont(IDWriteTextLayout* layout, std::wstring_view text) {
  for (const auto& run : FindEmojiRuns(text)) {
    static_cast<void>(layout->SetFontFamilyName(L"Segoe UI Emoji", {run.start, run.length}));
  }
}

}  // namespace ziliu::ui::detail
