#pragma once

#include <cstdint>

namespace ziliu::tsf::detail {

// The Chinese/English switch key (Shift or Ctrl) toggles the mode only when it
// is tapped on its own. Held for a chord, for a mouse click (extending a
// selection, zooming) or for a while, it keeps its ordinary meaning.
// Times are message times in milliseconds and may wrap around.
class SwitchKeyTap final {
 public:
  static constexpr std::uint32_t kMaximumTapMilliseconds = 500;

  // `repeat`: the keyboard repeats a key that is already down.
  void Press(std::uint32_t time, bool repeat) noexcept {
    if (down_ && repeat) return;
    down_ = true;
    used_ = false;
    pressed_at_ = time;
  }

  void OtherKey() noexcept { used_ = used_ || down_; }

  // Returns whether this release completes a tap.
  [[nodiscard]] bool Release(std::uint32_t time, bool mouse_used) noexcept {
    const bool tap = down_ && !used_ && !mouse_used &&
                     time - pressed_at_ <= kMaximumTapMilliseconds;
    Clear();
    return tap;
  }

  // The release may have gone to another window or field.
  void Clear() noexcept {
    down_ = false;
    used_ = false;
  }

  [[nodiscard]] bool down() const noexcept { return down_; }

 private:
  bool down_ = false;
  bool used_ = false;
  std::uint32_t pressed_at_ = 0;
};

// Whether a mouse button is held now or was pressed since the previous call.
// In its own source file so that tests do not depend on the real mouse.
bool MouseUsedSinceLastCall();

}  // namespace ziliu::tsf::detail
