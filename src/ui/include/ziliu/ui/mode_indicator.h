#pragma once

#include "ziliu/core/theme_sign.h"

#include <windows.h>

#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <memory>
#include <optional>

namespace ziliu::ui {

struct CandidateCaretMailbox;
struct CandidateFrameClock;

// Shows 中 or 英 below the caret for a moment after the mode was switched. Never
// takes focus, clicks or keys, and never reads text.
class ModeIndicator final {
 public:
  ModeIndicator();
  ~ModeIndicator();
  ModeIndicator(const ModeIndicator&) = delete;
  ModeIndicator& operator=(const ModeIndicator&) = delete;

  // `host_caret` is where the host says the caret is. Like the candidate window
  // this prefers the answer of UI Automation, which it waits for only briefly.
  void Show(bool chinese_mode, HWND owner, const std::optional<RECT>& host_caret,
            const core::ThemeSign& sign);
  // Gives way at once: the user types on, or the focus moved.
  void Hide();

 private:
  friend struct ModeIndicatorTestAccess;
  static LRESULT CALLBACK WindowProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
  LRESULT HandleMessage(UINT message, WPARAM wparam, LPARAM lparam);
  bool Create(HWND owner);
  void ReceiveCaret();
  void Place(std::optional<RECT> caret);
  bool Draw();
  void Present();
  void FadeTo(float opacity, UINT duration);
  void AdvanceFade();
  void Close();
  void ReleaseBitmap();

  HWND window_ = nullptr;
  std::shared_ptr<CandidateCaretMailbox> mailbox_;
  std::shared_ptr<CandidateFrameClock> clock_;
  std::optional<RECT> host_caret_;
  bool chinese_mode_ = true;
  core::ThemeSign sign_;
  bool waiting_ = false;
  float scale_ = 1.0F;
  float opacity_ = 0.0F;
  float fade_from_ = 0.0F;
  float fade_to_ = 0.0F;
  double fade_started_ = 0.0;
  UINT fade_duration_ = 0;
  bool fading_ = false;
  Microsoft::WRL::ComPtr<ID2D1Factory> d2d_;
  Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
  HDC memory_dc_ = nullptr;
  HBITMAP bitmap_ = nullptr;
  HGDIOBJ previous_bitmap_ = nullptr;
  LONG size_ = 0;
};

}  // namespace ziliu::ui
