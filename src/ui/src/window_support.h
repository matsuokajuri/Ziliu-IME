#pragma once

// Shared by the small windows this library shows inside other programs: where
// the caret is, when to draw the next frame, and whether to be dark.
#include "ziliu/core/settings.h"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>

namespace ziliu::ui {

// Posted to the window of a mailbox or clock.
constexpr UINT kCaretPositionReady = WM_APP + 0x271;
constexpr UINT kAnimationFrame = WM_APP + 0x272;

struct CandidateCaretMailbox {
  std::mutex mutex;
  HWND window = nullptr;
  bool alive = true;
  bool pending = false;
  std::uint64_t revision = 0;
  std::uint64_t completed_revision = 0;
  std::optional<RECT> rectangle;
};

// Asks UI Automation for the caret of `focus` on a thread-pool thread. The reply
// is kCaretPositionReady with the mailbox as WPARAM. Does nothing while an
// earlier question is open. Returns false if it cannot be asked.
bool QueryCaret(const std::shared_ptr<CandidateCaretMailbox>& mailbox, HWND foreground, HWND focus);

// Shared with a thread-pool callback that paces frames to the display while
// something moves. At most one frame message is waiting at any time.
struct CandidateFrameClock {
  std::mutex mutex;
  HWND window = nullptr;
  bool running = false;
  bool worker = false;
  bool pending = false;
};

// Returns false without a thread-pool callback; the caller then uses a timer.
bool RunFrameClock(const std::shared_ptr<CandidateFrameClock>& clock);
void AcknowledgeFrame(CandidateFrameClock& clock);
void StopFrameClock(CandidateFrameClock& clock);

double NativeAnimationMilliseconds();
bool UseDarkTheme(core::ThemeMode mode);

}  // namespace ziliu::ui
