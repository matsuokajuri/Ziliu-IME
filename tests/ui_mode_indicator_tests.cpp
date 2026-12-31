// The 中/英 sign on a private desktop: it appears below the caret, takes nothing
// from the program, follows the mode and the skin, and goes away by itself or when told.
#include "../src/ui/src/indicator_placement.h"
#include "ziliu/ui/candidate_window.h"
#include "ziliu/ui/mode_indicator.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace ziliu::ui {
struct ModeIndicatorTestAccess {
  static float Opacity(const ModeIndicator& indicator) { return indicator.opacity_; }
  static LONG Size(const ModeIndicator& indicator) { return indicator.size_; }
  static std::vector<std::uint32_t> Pixels(const ModeIndicator& indicator) {
    DIBSECTION section{};
    if (GetObjectW(indicator.bitmap_, sizeof(section), &section) != sizeof(section)) return {};
    const auto* first = static_cast<const std::uint32_t*>(section.dsBm.bmBits);
    return {first, first + static_cast<std::size_t>(indicator.size_) * indicator.size_};
  }
};
}  // namespace ziliu::ui

namespace {

using Access = ziliu::ui::ModeIndicatorTestAccess;
using ziliu::core::ThemeMode;
using ziliu::ui::detail::PlaceModeIndicator;

int failures = 0;
void Expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

template <typename Done>
bool PumpUntil(DWORD limit, Done done) {
  const auto started = GetTickCount64();
  while (!done()) {
    if (GetTickCount64() - started > limit) return false;
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
    Sleep(1);
  }
  return true;
}

HWND Find() { return FindWindowW(L"Ziliu.ModeIndicator.v1", nullptr); }
bool Shown() { return Find() != nullptr && IsWindowVisible(Find()); }

void CheckPlacement() {
  const RECT work{0, 0, 1000, 800};
  POINT at = PlaceModeIndicator({500, 300, 502, 320}, 50, 10, 6, work);
  Expect(at.x == 476 && at.y == 316, "centred below the caret, shadow outside the gap");
  at = PlaceModeIndicator({500, 770, 502, 790}, 50, 10, 6, work);
  Expect(at.y + 50 - 10 <= 770, "above the caret at the bottom of the screen");
  at = PlaceModeIndicator({0, 300, 1, 320}, 50, 10, 6, work);
  Expect(at.x == -10, "inside the left edge");
  at = PlaceModeIndicator({999, 300, 1000, 320}, 50, 10, 6, work);
  Expect(at.x + 50 - 10 == 1000, "inside the right edge");
  const RECT second{-1920, -200, 0, 880};
  at = PlaceModeIndicator({-1900, -190, -1899, -170}, 50, 10, 6, second);
  Expect(at.x >= -1930 && at.y == -174, "on a display with negative coordinates");
}

ziliu::core::ThemeSign NativeSign(ThemeMode mode) {
  ziliu::core::Settings settings;
  settings.theme_mode = mode;
  return ziliu::ui::CandidateWindow{}.ResolveSign(settings);
}

// A skin of one image: a red frame around a white ground, as a bitmap file.
std::vector<std::byte> FramedBitmap() {
  constexpr LONG kSide = 40;
  std::vector<std::uint32_t> pixels(kSide * kSide, 0xFFC8102EU);
  for (LONG y = 4; y < kSide - 4; ++y) {
    std::fill_n(pixels.begin() + y * kSide + 4, kSide - 8, 0xFFFFFFFFU);
  }
  BITMAPFILEHEADER file{};
  BITMAPINFOHEADER info{};
  info.biSize = sizeof(info);
  info.biWidth = info.biHeight = kSide;
  info.biPlanes = 1;
  info.biBitCount = 32;
  const auto size = static_cast<DWORD>(pixels.size() * 4);
  file.bfType = 0x4D42;
  file.bfOffBits = sizeof(file) + sizeof(info);
  file.bfSize = file.bfOffBits + size;
  std::vector<std::byte> bytes(file.bfSize);
  std::memcpy(bytes.data(), &file, sizeof(file));
  std::memcpy(bytes.data() + sizeof(file), &info, sizeof(info));
  std::memcpy(bytes.data() + file.bfOffBits, pixels.data(), size);
  return bytes;
}

void CheckSkin() {
  ziliu::core::Settings settings;
  settings.theme_mode = ThemeMode::kLight;
  const auto native = NativeSign(ThemeMode::kLight);
  Expect(native.background == 0xFFF7F7F1 && native.border == 0xFFCFDBD4 &&
             native.chinese_text == 0xFF287B6C && native.english_text == 0xFF243A36 && !native.dark,
         "the default theme has the colors of the logo");
  const auto night = NativeSign(ThemeMode::kDark);
  Expect(night.background == 0xFF1B2A26 && night.border == 0xFF3A524B &&
             night.chinese_text == 0xFF6CC3B0 && night.english_text == 0xFFE6EFE9 && night.dark,
         "and its dark ones");

  auto manifest = ziliu::core::MakeDefaultThemeManifest();
  manifest.id = "test.skin-of-the-indicator";
  manifest.source_format = "sogou-ssf";
  manifest.dark.reset();
  manifest.light.palette.candidate_text = 0xFF4B4B4B;
  manifest.light.palette.highlighted_candidate_text = 0xFFBA1429;
  manifest.light.palette.background = 0xFFFAFAFA;
  manifest.light.typography.chinese_font_family = "No Such Font";
  manifest.light.horizontal.background = ziliu::core::ThemeImage{"assets/frame.png", {10, 10, 10, 10}};
  const std::string json = ziliu::core::SerializeThemeManifest(manifest);
  bool offline = true;
  int images = 0;
  ziliu::ui::CandidateWindow candidates;
  candidates.SetThemeResourceLoader(
      [&](std::string_view id, std::string_view resource) -> std::optional<std::vector<std::byte>> {
        if (offline || id != manifest.id) return std::nullopt;
        if (resource.empty()) {
          const auto* first = reinterpret_cast<const std::byte*>(json.data());
          return std::vector<std::byte>(first, first + json.size());
        }
        ++images;
        return FramedBitmap();
      });
  settings.active_theme_id = manifest.id;
  settings.candidate_layout = ziliu::core::CandidateLayout::kHorizontal;
  // Left over from the default theme: candidates of a skin ignore it, so does the sign.
  settings.custom_candidate_colors = true;
  settings.candidate_background_color = 0x00FF00;
  Expect(candidates.ResolveSign(settings) == native, "a skin that cannot be read: the native sign");
  offline = false;
  PumpUntil(1100, [] { return false; });
  const auto skin = candidates.ResolveSign(settings);
  Expect(skin.background == 0xFFFFFFFF && skin.border == 0xFFC8102E && skin.border_width == 2.0F &&
             skin.chinese_text == 0xFFBA1429 && skin.english_text == 0xFF4B4B4B,
         "later, the ground, rim and text of the skin");
  Expect(candidates.ResolveSign(settings) == skin && images == 1, "its image is read once");
  settings.candidate_layout = ziliu::core::CandidateLayout::kVertical;
  Expect(candidates.ResolveSign(settings) == native,
         "native where the skin has no image for the layout, as the candidates are");
  settings.active_theme_id = std::string(ziliu::core::kDefaultThemeId);
  const auto custom = candidates.ResolveSign(settings);
  Expect(custom.background == 0xFF00FF00, "own colors count with the default theme");

  ziliu::ui::ModeIndicator indicator;
  indicator.Show(true, nullptr, RECT{300, 200, 302, 220}, skin);
  Expect(Shown(), "the sign of a skin appears, also without its font");
  const auto pixels = Access::Pixels(indicator);
  const auto side = static_cast<std::size_t>(Access::Size(indicator));
  const auto count = [&pixels](std::uint32_t color) {
    return static_cast<std::size_t>(std::ranges::count(pixels, color));
  };
  Expect(count(0xFFC8102E) > side && count(0xFFFFFFFF) > side * 4 && count(0xFFF7F7F1) == 0,
         "drawn with the rim and the ground of the skin");
}

void CheckWindow() {
  ziliu::ui::ModeIndicator indicator;
  indicator.Hide();  // Before there is anything to hide.
  indicator.Show(true, nullptr, std::nullopt, NativeSign(ThemeMode::kLight));
  Expect(!Shown(), "no sign without knowing where the caret is");

  const RECT caret{300, 200, 302, 220};
  const HWND focus = GetFocus();
  indicator.Show(false, nullptr, caret, NativeSign(ThemeMode::kLight));
  Expect(Shown(), "the sign appears");
  const LONG_PTR style = GetWindowLongPtrW(Find(), GWL_EXSTYLE);
  constexpr LONG_PTR kPassive = WS_EX_NOACTIVATE | WS_EX_TRANSPARENT | WS_EX_LAYERED | WS_EX_TOOLWINDOW;
  Expect((style & kPassive) == kPassive && GetFocus() == focus &&
             SendMessageW(Find(), WM_NCHITTEST, 0, 0) == HTTRANSPARENT,
         "it takes neither focus nor clicks");
  RECT place{};
  GetWindowRect(Find(), &place);
  Expect(place.left < caret.left && place.right > caret.right && place.top < caret.bottom + 6 &&
             place.bottom > caret.bottom + 30,
         "it is below the caret");
  const auto started = GetTickCount64();
  Expect(PumpUntil(1000, [&] { return Access::Opacity(indicator) == 1.0F; }), "it becomes opaque");
  const auto english = Access::Pixels(indicator);
  // The middle of the middle row: at an even size, half the pixels end at the left edge.
  const auto side = static_cast<std::size_t>(Access::Size(indicator));
  Expect(!english.empty() && english.front() >> 24U < 8U &&
             english[side / 2 * side + side / 2] >> 24U == 255U,
         "a filled sign with a clear corner");

  // Switched back at once: the same window says the other thing, for its full time.
  PumpUntil(400, [] { return false; });
  indicator.Show(true, nullptr, caret, NativeSign(ThemeMode::kLight));
  Expect(Shown() && Access::Opacity(indicator) == 1.0F, "a second switch does not make it blink");
  Expect(Access::Pixels(indicator) != english, "it says 中 now, not 英");
  Expect(PumpUntil(3000, [] { return !Shown(); }), "it goes away by itself");
  const auto lasted = GetTickCount64() - started;
  Expect(lasted > 1200 && lasted < 2800, "after about a second from the last switch");

  indicator.Show(true, nullptr, caret, NativeSign(ThemeMode::kDark));
  Expect(Shown() && Access::Pixels(indicator) != english, "it can come back, and be dark");
  PumpUntil(150, [] { return false; });
  indicator.Hide();
  indicator.Hide();
  Expect(PumpUntil(300, [] { return !Shown(); }), "typing on sends it away quickly");

  indicator.Show(true, nullptr, caret, NativeSign(ThemeMode::kLight));
  DestroyWindow(Find());
  indicator.Hide();
  indicator.Show(false, nullptr, caret, NativeSign(ThemeMode::kLight));
  Expect(Shown(), "it survives losing its window with its owner");
}

}  // namespace

int main() {
  SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  CheckPlacement();
  const HDESK original = GetThreadDesktop(GetCurrentThreadId());
  const std::wstring name = L"ZiliuIndicatorTest-" + std::to_wstring(GetCurrentProcessId());
  const HDESK isolated = CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, nullptr);
  if (isolated == nullptr || !SetThreadDesktop(isolated)) {
    std::cerr << "no private desktop\n";
    return EXIT_FAILURE;
  }
  if (SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) {
    CheckWindow();
    CheckSkin();
    CoUninitialize();
  } else {
    Expect(false, "COM");
  }
  SetThreadDesktop(original);
  CloseDesktop(isolated);
  if (failures != 0) return EXIT_FAILURE;
  std::cout << "mode indicator tests passed\n";
  return EXIT_SUCCESS;
}
