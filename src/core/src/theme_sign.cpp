#include "ziliu/core/theme_sign.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <map>
#include <optional>
#include <vector>

namespace ziliu::core {
namespace {

constexpr std::uint32_t kOpaque = 0xFF000000U;
constexpr std::uint32_t kDeepestRim = 24;

std::array<int, 3> Channels(std::uint32_t color) {
  return {static_cast<int>(color >> 16U & 0xFFU), static_cast<int>(color >> 8U & 0xFFU),
          static_cast<int>(color & 0xFFU)};
}

// The color of a pixel that is there, not a hole or the soft end of an edge.
std::optional<std::uint32_t> SolidColor(std::uint32_t premultiplied) {
  const std::uint32_t alpha = premultiplied >> 24U;
  if (alpha < 128U) return std::nullopt;
  std::uint32_t color = kOpaque;
  for (const unsigned shift : {16U, 8U, 0U}) {
    const std::uint32_t channel = premultiplied >> shift & 0xFFU;
    color |= std::min((channel * 255U + alpha / 2U) / alpha, 255U) << shift;
  }
  return color;
}

double Luminance(std::uint32_t color) {
  std::array<double, 3> linear{};
  const auto channels = Channels(color);
  for (std::size_t index = 0; index < linear.size(); ++index) {
    const double value = channels[index] / 255.0;
    linear[index] = value <= 0.04045 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
  }
  return 0.2126 * linear[0] + 0.7152 * linear[1] + 0.0722 * linear[2];
}

double Contrast(std::uint32_t first, std::uint32_t second) {
  const auto [low, high] = std::minmax({Luminance(first), Luminance(second)});
  return (high + 0.05) / (low + 0.05);
}

bool SameColor(std::uint32_t first, std::uint32_t second) {
  const auto a = Channels(first);
  const auto b = Channels(second);
  return std::abs(a[0] - b[0]) < 24 && std::abs(a[1] - b[1]) < 24 && std::abs(a[2] - b[2]) < 24;
}

// Counts colors that are nearly the same together and gives back their mean.
class ColorCount {
 public:
  void Add(std::uint32_t color) {
    const auto channels = Channels(color);
    auto& bucket = buckets_[color >> 4U & 0x0F0F0FU];
    ++bucket.count;
    for (std::size_t index = 0; index < channels.size(); ++index) {
      bucket.sum[index] += static_cast<std::uint64_t>(channels[index]);
    }
  }

  [[nodiscard]] std::vector<std::uint32_t> MostCommonFirst() const {
    std::vector<Bucket> sorted;
    for (const auto& [key, bucket] : buckets_) sorted.push_back(bucket);
    std::ranges::stable_sort(sorted, std::ranges::greater{}, &Bucket::count);
    std::vector<std::uint32_t> colors;
    for (const auto& bucket : sorted) {
      std::uint32_t color = 0xFFU;
      for (const auto sum : bucket.sum) {
        color = color << 8U | static_cast<std::uint32_t>((sum + bucket.count / 2) / bucket.count);
      }
      colors.push_back(color);
    }
    return colors;
  }

 private:
  struct Bucket {
    std::uint64_t count = 0;
    std::array<std::uint64_t, 3> sum{};
  };
  std::map<std::uint32_t, Bucket> buckets_;
};

void KeepReadable(ThemeSign* sign) {
  if (Contrast(sign->english_text, sign->background) < 3.0) {
    sign->english_text = Luminance(sign->background) > 0.18 ? 0xFF202020U : 0xFFF5F5F5U;
  }
  // The color a skin marks its first candidate with may be a light one, and is
  // recognised by that; only one that disappears is given up.
  if (Contrast(sign->chinese_text, sign->background) < 2.0) {
    sign->chinese_text = sign->english_text;
  }
}

}  // namespace

ThemeSign MakeThemeSign(const ThemePalette& palette, bool dark) {
  ThemeSign sign;
  sign.background = palette.background | kOpaque;
  sign.border = palette.separator | kOpaque;
  sign.chinese_text = palette.highlighted_candidate_text | kOpaque;
  sign.english_text = palette.candidate_text | kOpaque;
  sign.dark = dark;
  KeepReadable(&sign);
  return sign;
}

ThemeSign MakeThemeSign(const ThemePalette& palette, bool dark, const ThemePixels& image,
                        const ThemeInsets& stretch) {
  if (image.width == 0 || image.height == 0 ||
      image.pixels.size() / image.width < image.height) {
    return MakeThemeSign(palette, dark);
  }
  // At least one pixel each way, also where the insets meet or overlap.
  const auto range = [](std::uint32_t near, std::uint32_t far, std::uint32_t size) {
    const std::uint32_t first = std::min(near, size - 1);
    const std::uint32_t last = std::max(size - std::min(far, size), first + 1);
    return std::array{first, last};
  };
  const auto columns = range(stretch.left, stretch.right, image.width);
  const auto rows = range(stretch.top, stretch.bottom, image.height);
  const auto at = [&image](std::uint32_t x, std::uint32_t y) {
    return SolidColor(image.pixels[static_cast<std::size_t>(y) * image.width + x]);
  };

  ColorCount ground;
  for (std::uint32_t y = rows[0]; y < rows[1]; ++y) {
    for (std::uint32_t x = columns[0]; x < columns[1]; ++x) {
      if (const auto color = at(x, y)) ground.Add(*color);
    }
  }
  const auto grounds = ground.MostCommonFirst();
  if (grounds.empty()) return MakeThemeSign(palette, dark);

  // A skin may be of two grounds, one for the pinyin and one for the candidates:
  // the right one is that on which the candidates can be read.
  const auto readable = std::ranges::find_if(grounds, [&palette](std::uint32_t color) {
    return Contrast(color, palette.candidate_text | kOpaque) >= 3.0;
  });
  ThemePalette painted = palette;
  painted.background = readable == grounds.end() ? grounds.front() : *readable;

  ColorCount rim;
  const auto follow = [&](std::uint32_t x, bool from_top) {
    std::uint32_t depth = 0;
    bool found = false;
    for (std::uint32_t step = 0; step < image.height && depth < kDeepestRim; ++step) {
      const auto color = at(x, from_top ? step : image.height - 1 - step);
      if (!color) {
        if (depth != 0) return;
        continue;
      }
      ++depth;
      if (!SameColor(*color, painted.background)) {
        rim.Add(*color);
        found = true;
      } else if (found) {
        return;  // Through the rim. Before it, this is an outline in the color of the ground.
      }
    }
  };
  for (std::uint32_t x = columns[0]; x < columns[1]; ++x) {
    follow(x, true);
    follow(x, false);
  }
  const auto rims = rim.MostCommonFirst();
  if (!rims.empty()) painted.separator = rims.front();
  ThemeSign sign = MakeThemeSign(painted, dark);
  if (!rims.empty()) sign.border_width = 2.0F;
  return sign;
}

}  // namespace ziliu::core
