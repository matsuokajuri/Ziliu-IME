#pragma once

#include <windows.h>

#include <algorithm>

namespace ziliu::ui::detail {

// Top left corner of a square of `size` pixels centred below `caret`, or above it
// where the work area ends. The outer `margin` pixels of the square are shadow.
inline POINT PlaceModeIndicator(const RECT& caret, LONG size, LONG margin, LONG gap,
                                const RECT& work) {
  LONG x = (caret.left + caret.right) / 2 - size / 2;
  LONG y = caret.bottom + gap - margin;
  if (y + size - margin > work.bottom) {
    y = caret.top - gap - size + margin;
  }
  x = std::clamp(x, work.left - margin, std::max(work.left - margin, work.right - size + margin));
  y = std::clamp(y, work.top - margin, std::max(work.top - margin, work.bottom - size + margin));
  return {x, y};
}

}  // namespace ziliu::ui::detail
