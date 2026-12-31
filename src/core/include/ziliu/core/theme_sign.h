#pragma once

#include "ziliu/core/theme_manifest.h"

#include <cstdint>
#include <span>
#include <string>

namespace ziliu::core {

// How the small 中/英 sign looks. Colors are opaque 0xFFRRGGBB.
struct ThemeSign {
  std::uint32_t background = 0;
  std::uint32_t border = 0;
  std::uint32_t chinese_text = 0;
  std::uint32_t english_text = 0;
  float border_width = 1.0F;
  // Empty for the font of the sign itself.
  std::string font_family;
  // Which shadow it casts.
  bool dark = false;

  bool operator==(const ThemeSign&) const = default;
};

// Premultiplied 0xAARRGGBB, row by row.
struct ThemePixels {
  std::span<const std::uint32_t> pixels;
  std::uint32_t width = 0;
  std::uint32_t height = 0;
};

[[nodiscard]] ThemeSign MakeThemeSign(const ThemePalette& palette, bool dark);

// A skin paints its ground and its rim in an image, and the palette knows neither.
// Takes both from where the image stretches: no artwork is there, only the plain
// surface that the candidates stand on and the edge around it.
[[nodiscard]] ThemeSign MakeThemeSign(const ThemePalette& palette, bool dark,
                                      const ThemePixels& image, const ThemeInsets& stretch);

}  // namespace ziliu::core
