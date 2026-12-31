// What the 中/英 sign takes from a skin, on small painted images.
#include "ziliu/core/theme_sign.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string_view>
#include <vector>

namespace {

using ziliu::core::MakeThemeSign;
using ziliu::core::ThemeInsets;
using ziliu::core::ThemePalette;

int failures = 0;
void Expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

constexpr std::uint32_t kWhite = 0xFFFFFFFFU;
constexpr std::uint32_t kInk = 0xFF231815U;
constexpr std::uint32_t kRed = 0xFFC8102EU;

struct Image {
  std::uint32_t width;
  std::uint32_t height;
  std::vector<std::uint32_t> pixels;

  Image(std::uint32_t w, std::uint32_t h) : width(w), height(h), pixels(w * h, 0) {}
  void Fill(std::uint32_t left, std::uint32_t top, std::uint32_t right, std::uint32_t bottom,
            std::uint32_t color) {
    for (auto y = top; y < bottom; ++y) {
      for (auto x = left; x < right; ++x) pixels[y * width + x] = color;
    }
  }
  [[nodiscard]] ziliu::core::ThemePixels View() const { return {pixels, width, height}; }
};

ThemePalette SkinPalette() {
  ThemePalette palette;
  palette.candidate_text = 0xFF4B4B4B;
  palette.highlighted_candidate_text = 0xFFBA1429;
  palette.background = 0xFFFAFAFA;
  palette.separator = 0xFFD1D5DB;
  return palette;
}

}  // namespace

int main() {
  const ThemePalette palette = SkinPalette();
  const auto plain = MakeThemeSign(palette, true);
  Expect(plain.background == 0xFFFAFAFA && plain.border == 0xFFD1D5DB &&
             plain.chinese_text == 0xFFBA1429 && plain.english_text == 0xFF4B4B4B && plain.dark &&
             plain.border_width == 1.0F && plain.font_family.empty(),
         "without an image, the palette");

  // Free space above, a dark line, a red band and white, with a figure at the right.
  Image framed(100, 60);
  framed.Fill(4, 20, 96, 60, kInk);
  framed.Fill(5, 21, 95, 59, kRed);
  framed.Fill(8, 24, 92, 56, kWhite);
  framed.Fill(60, 0, 100, 60, 0xFF20A040);
  const ThemeInsets middle{20, 30, 45, 20};
  const auto sign = MakeThemeSign(palette, false, framed.View(), middle);
  Expect(sign.background == kWhite, "the ground is the one in the image");
  Expect(sign.border == kRed && sign.border_width == 2.0F, "the rim is its band, not the figure");
  Expect(sign.chinese_text == 0xFFBA1429 && sign.english_text == 0xFF4B4B4B && !sign.dark,
         "the characters keep the colors of the candidates");

  // Two grounds: pinyin on white, white candidates on black.
  Image two(80, 60);
  two.Fill(0, 0, 80, 60, kInk);
  two.Fill(2, 2, 78, 40, kWhite);
  two.Fill(2, 40, 78, 58, kInk);
  ThemePalette light_text = palette;
  light_text.candidate_text = kWhite;
  light_text.highlighted_candidate_text = 0xFFFF2424;
  const auto dark = MakeThemeSign(light_text, false, two.View(), {10, 10, 10, 2});
  Expect(dark.background == kInk && dark.english_text == kWhite && dark.chinese_text == 0xFFFF2424,
         "the ground on which the candidates can be read, not the larger one");

  Image outlined(60, 60);
  outlined.Fill(0, 0, 60, 60, kInk);
  outlined.Fill(2, 2, 58, 58, kWhite);
  outlined.Fill(5, 5, 55, 55, kInk);
  const auto inner = MakeThemeSign(light_text, false, outlined.View(), {15, 15, 15, 15});
  Expect(inner.background == kInk && inner.border == kWhite,
         "a rim inside an outline that has the color of the ground");

  // Half transparent, as premultiplied pixels are.
  Image glass(20, 20);
  glass.Fill(0, 0, 20, 20, 0xC0602010U);
  const auto tinted = MakeThemeSign(light_text, false, glass.View(), {5, 5, 5, 5});
  Expect(tinted.background == 0xFF802B15U, "a see-through ground becomes a full one of its color");
  Expect(tinted.border == 0xFFD1D5DB && tinted.border_width == 1.0F,
         "an image without a rim leaves the separator");

  // Text that would vanish.
  ThemePalette faint = palette;
  faint.candidate_text = 0xFFF0F0F0;
  faint.highlighted_candidate_text = 0xFFFFFFFF;
  const auto readable = MakeThemeSign(faint, false, framed.View(), middle);
  Expect(readable.background == kWhite && readable.english_text == 0xFF202020 &&
             readable.chinese_text == 0xFF202020,
         "characters are never the color of the ground");
  ThemePalette orange = palette;
  orange.highlighted_candidate_text = 0xFFE48821;
  Expect(MakeThemeSign(orange, false, framed.View(), middle).chinese_text == 0xFFE48821,
         "a light mark of the skin stays");

  // Nothing to take, or insets that leave nothing.
  const Image empty(30, 30);
  Expect(MakeThemeSign(palette, true, empty.View(), middle) == plain, "a clear image");
  Expect(MakeThemeSign(palette, true, {}, middle) == plain, "no image");
  Expect(MakeThemeSign(palette, true, {framed.pixels, 100, 61}, middle) == plain, "too few pixels");
  Expect(MakeThemeSign(palette, false, framed.View(), {30, 30, 90, 90}).background == kWhite,
         "insets that overlap");
  Expect(MakeThemeSign(palette, true, empty.View(), {4000000000U, 4000000000U, 4000000000U, 9U}) ==
             plain,
         "insets outside the image");

  if (failures != 0) return EXIT_FAILURE;
  std::cout << "theme sign tests passed\n";
  return EXIT_SUCCESS;
}
