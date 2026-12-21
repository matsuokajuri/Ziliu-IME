#include "ziliu/ui/mode_indicator.h"

#include "indicator_placement.h"
#include "native_candidate_geometry.h"
#include "window_support.h"

#include <d2d1helper.h>

#include <cmath>
#include <iterator>

namespace ziliu::ui {
namespace {

constexpr wchar_t kModeIndicatorClass[] = L"Ziliu.ModeIndicator.v1";
constexpr UINT_PTR kFrameFallbackTimer = 1;
constexpr UINT_PTR kCaretDeadlineTimer = 2;
constexpr UINT_PTR kHoldTimer = 3;
constexpr UINT kCaretDeadline = 120;
constexpr UINT kHoldDuration = 900;
constexpr UINT kFadeInDuration = 120;
constexpr UINT kFadeOutDuration = 220;
constexpr UINT kGiveWayDuration = 70;
constexpr float kContentSize = 30.0F;
constexpr float kShadowMargin = 10.0F;
constexpr float kCornerRadius = 8.0F;
constexpr float kCaretGap = 6.0F;

bool AnimationsEnabled() {
  BOOL enabled = FALSE;
  return SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0) && enabled;
}

std::optional<RECT> SystemCaret() {
  GUITHREADINFO info{sizeof(info)};
  if (!GetGUIThreadInfo(GetCurrentThreadId(), &info) || info.hwndCaret == nullptr ||
      info.rcCaret.bottom <= info.rcCaret.top) {
    return std::nullopt;
  }
  RECT caret = info.rcCaret;
  MapWindowPoints(info.hwndCaret, nullptr, reinterpret_cast<POINT*>(&caret), 2);
  return caret;
}

}  // namespace

ModeIndicator::ModeIndicator() = default;

ModeIndicator::~ModeIndicator() {
  if (window_ != nullptr) DestroyWindow(window_);
  ReleaseBitmap();
}

bool ModeIndicator::Create(HWND owner) {
  if (window_ != nullptr) return true;
  WNDCLASSEXW window_class{sizeof(window_class)};
  window_class.lpfnWndProc = WindowProcedure;
  window_class.hInstance = GetModuleHandleW(nullptr);
  window_class.lpszClassName = kModeIndicatorClass;
  if (RegisterClassExW(&window_class) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
    return false;
  }
  if (d2d_ == nullptr &&
      FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf()))) {
    return false;
  }
  if (dwrite_ == nullptr &&
      FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf())))) {
    return false;
  }
  window_ = CreateWindowExW(
      WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST,
      kModeIndicatorClass, L"", WS_POPUP, 0, 0, 1, 1, owner, nullptr, GetModuleHandleW(nullptr),
      this);
  if (window_ == nullptr) return false;
  mailbox_ = std::make_shared<CandidateCaretMailbox>();
  mailbox_->window = window_;
  clock_ = std::make_shared<CandidateFrameClock>();
  clock_->window = window_;
  return true;
}

void ModeIndicator::Show(bool chinese_mode, HWND owner, const std::optional<RECT>& host_caret,
                         core::ThemeMode theme_mode) {
  if (!Create(owner)) return;
  chinese_mode_ = chinese_mode;
  dark_ = UseDarkTheme(theme_mode);
  host_caret_ = host_caret;
  if (host_caret_ && host_caret_->bottom <= host_caret_->top) host_caret_.reset();
  KillTimer(window_, kHoldTimer);
  if (IsWindowVisible(window_)) {
    // Switched again: change the sign where it is, whatever the caret does.
    if (Draw()) Present();
  }
  const HWND foreground = GetForegroundWindow();
  DWORD process = 0;
  const DWORD thread = GetWindowThreadProcessId(foreground, &process);
  GUITHREADINFO info{sizeof(info)};
  if (process == GetCurrentProcessId() && GetGUIThreadInfo(thread, &info) &&
      QueryCaret(mailbox_, foreground, info.hwndFocus)) {
    waiting_ = true;
    SetTimer(window_, kCaretDeadlineTimer, kCaretDeadline, nullptr);
    return;
  }
  Place(std::nullopt);
}

void ModeIndicator::ReceiveCaret() {
  if (!waiting_) return;
  std::optional<RECT> caret;
  bool stale = false;
  {
    std::lock_guard lock(mailbox_->mutex);
    stale = mailbox_->completed_revision != mailbox_->revision;
    if (!stale) caret = mailbox_->rectangle;
  }
  if (stale) {
    // The answer to a question from before the last Hide.
    const HWND foreground = GetForegroundWindow();
    GUITHREADINFO info{sizeof(info)};
    if (GetGUIThreadInfo(GetWindowThreadProcessId(foreground, nullptr), &info) &&
        QueryCaret(mailbox_, foreground, info.hwndFocus)) {
      return;  // The deadline still holds.
    }
  }
  Place(caret);
}

void ModeIndicator::Place(std::optional<RECT> caret) {
  waiting_ = false;
  KillTimer(window_, kCaretDeadlineTimer);
  if (!caret) caret = host_caret_;
  if (!caret) caret = SystemCaret();
  if (!caret) {
    Close();  // Better no sign than one in the wrong place.
    return;
  }
  MONITORINFO monitor{sizeof(monitor)};
  if (!GetMonitorInfoW(MonitorFromPoint({caret->left, caret->bottom}, MONITOR_DEFAULTTONEAREST),
                       &monitor)) {
    return;
  }
  const bool visible = IsWindowVisible(window_) != FALSE;
  if (!visible) {
    // Take the scale of the display with the caret.
    SetWindowPos(window_, nullptr, caret->left, caret->bottom, 0, 0,
                 SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOZORDER);
    opacity_ = 0.0F;
  }
  const UINT dpi = GetDpiForWindow(window_);
  scale_ = dpi == 0 ? 1.0F : static_cast<float>(dpi) / USER_DEFAULT_SCREEN_DPI;
  if (!Draw()) {
    Close();
    return;
  }
  const POINT position = detail::PlaceModeIndicator(*caret, size_, std::lround(kShadowMargin * scale_),
                                                    std::lround(kCaretGap * scale_), monitor.rcWork);
  Present();
  SetWindowPos(window_, HWND_TOPMOST, position.x, position.y, size_, size_,
               SWP_NOACTIVATE | SWP_SHOWWINDOW);
  FadeTo(1.0F, kFadeInDuration);
  SetTimer(window_, kHoldTimer, kHoldDuration, nullptr);
}

void ModeIndicator::Hide() {
  if (window_ == nullptr) return;
  if (waiting_) {
    waiting_ = false;
    KillTimer(window_, kCaretDeadlineTimer);
  }
  {
    std::lock_guard lock(mailbox_->mutex);
    ++mailbox_->revision;
  }
  if (!IsWindowVisible(window_)) return;
  KillTimer(window_, kHoldTimer);
  if (!fading_ || fade_to_ != 0.0F || fade_duration_ != kGiveWayDuration) {
    FadeTo(0.0F, kGiveWayDuration);
  }
}

void ModeIndicator::Close() {
  fading_ = false;
  opacity_ = 0.0F;
  KillTimer(window_, kHoldTimer);
  KillTimer(window_, kFrameFallbackTimer);
  StopFrameClock(*clock_);
  ShowWindow(window_, SW_HIDE);
}

void ModeIndicator::FadeTo(float opacity, UINT duration) {
  fade_from_ = opacity_;
  fade_to_ = opacity;
  fade_started_ = NativeAnimationMilliseconds();
  fade_duration_ = duration;
  fading_ = AnimationsEnabled() &&
            (RunFrameClock(clock_) ||
             SetTimer(window_, kFrameFallbackTimer, USER_TIMER_MINIMUM, nullptr) != 0);
  if (!fading_) {
    opacity_ = opacity;
    if (opacity <= 0.0F) {
      Close();
    } else {
      Present();
    }
  }
}

void ModeIndicator::AdvanceFade() {
  AcknowledgeFrame(*clock_);
  if (fading_) {
    const float elapsed = static_cast<float>(NativeAnimationMilliseconds() - fade_started_);
    const float duration = static_cast<float>(fade_duration_);
    opacity_ = detail::NativeFadeOpacity(fade_from_, fade_to_, elapsed, duration);
    if (elapsed >= duration) {
      fading_ = false;
      opacity_ = fade_to_;
      if (fade_to_ <= 0.0F) {
        Close();
        return;
      }
    }
    Present();
  }
  if (!fading_) {
    KillTimer(window_, kFrameFallbackTimer);
    StopFrameClock(*clock_);
  }
}

bool ModeIndicator::Draw() {
  const LONG size = std::lround((kContentSize + 2.0F * kShadowMargin) * scale_);
  if (bitmap_ == nullptr || size != size_) {
    ReleaseBitmap();
    memory_dc_ = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = size;
    info.bmiHeader.biHeight = -size;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    bitmap_ = CreateDIBSection(memory_dc_, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (memory_dc_ == nullptr || bitmap_ == nullptr) {
      ReleaseBitmap();
      return false;
    }
    previous_bitmap_ = SelectObject(memory_dc_, bitmap_);
    size_ = size;
  }
  using Microsoft::WRL::ComPtr;
  ComPtr<ID2D1DCRenderTarget> target;
  ComPtr<ID2D1SolidColorBrush> brush;
  ComPtr<IDWriteTextFormat> format;
  const float dpi = scale_ * USER_DEFAULT_SCREEN_DPI;
  const auto properties = D2D1::RenderTargetProperties(
      D2D1_RENDER_TARGET_TYPE_SOFTWARE,
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
  const RECT bounds{0, 0, size, size};
  if (FAILED(d2d_->CreateDCRenderTarget(&properties, target.GetAddressOf())) ||
      FAILED(target->BindDC(memory_dc_, &bounds)) ||
      FAILED(target->CreateSolidColorBrush(D2D1::ColorF(0), brush.GetAddressOf())) ||
      FAILED(dwrite_->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 16.0F,
                                       L"zh-CN", format.GetAddressOf()))) {
    return false;
  }
  static_cast<void>(format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER));
  static_cast<void>(format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER));
  static_cast<void>(format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP));
  const D2D1_RECT_F content = D2D1::RectF(kShadowMargin, kShadowMargin, kShadowMargin + kContentSize,
                                          kShadowMargin + kContentSize);
  target->BeginDraw();
  target->Clear(D2D1::ColorF(0.0F, 0.0F, 0.0F, 0.0F));
  detail::DrawNativeCandidateShadow(d2d_.Get(), target.Get(), content, kCornerRadius, 1.0F, dark_);
  brush->SetColor(D2D1::ColorF(dark_ ? 0x2B2D30 : 0xFAFAFA));
  target->FillRoundedRectangle({content, kCornerRadius, kCornerRadius}, brush.Get());
  brush->SetColor(D2D1::ColorF(dark_ ? 0x45484D : 0xD9DCE1));
  const D2D1_RECT_F border = D2D1::RectF(content.left + 0.5F, content.top + 0.5F,
                                         content.right - 0.5F, content.bottom - 0.5F);
  target->DrawRoundedRectangle({border, kCornerRadius - 0.5F, kCornerRadius - 0.5F}, brush.Get());
  brush->SetColor(chinese_mode_ ? D2D1::ColorF(dark_ ? 0x75B6E7 : 0x0067C0)
                                : D2D1::ColorF(dark_ ? 0xF5F6F7 : 0x202124));
  target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
  target->DrawText(chinese_mode_ ? L"中" : L"英", 1, format.Get(), content, brush.Get());
  return SUCCEEDED(target->EndDraw());
}

void ModeIndicator::Present() {
  if (window_ == nullptr || memory_dc_ == nullptr) return;
  POINT source{};
  SIZE extent{size_, size_};
  BLENDFUNCTION blend{AC_SRC_OVER, 0, static_cast<BYTE>(std::lround(opacity_ * 255.0F)),
                      AC_SRC_ALPHA};
  static_cast<void>(UpdateLayeredWindow(window_, nullptr, nullptr, &extent, memory_dc_, &source, 0,
                                        &blend, ULW_ALPHA));
}

void ModeIndicator::ReleaseBitmap() {
  if (memory_dc_ != nullptr && previous_bitmap_ != nullptr) SelectObject(memory_dc_, previous_bitmap_);
  if (bitmap_ != nullptr) DeleteObject(bitmap_);
  if (memory_dc_ != nullptr) DeleteDC(memory_dc_);
  memory_dc_ = nullptr;
  bitmap_ = nullptr;
  previous_bitmap_ = nullptr;
  size_ = 0;
}

LRESULT CALLBACK ModeIndicator::WindowProcedure(HWND window, UINT message, WPARAM wparam,
                                                LPARAM lparam) {
  if (message == WM_NCCREATE) {
    const auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
  }
  auto* self = reinterpret_cast<ModeIndicator*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  return self != nullptr && self->window_ == window
             ? self->HandleMessage(message, wparam, lparam)
             : DefWindowProcW(window, message, wparam, lparam);
}

LRESULT ModeIndicator::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) {
  switch (message) {
    case kCaretPositionReady:
      if (wparam == reinterpret_cast<WPARAM>(mailbox_.get())) ReceiveCaret();
      return 0;
    case kAnimationFrame:
      AdvanceFade();
      return 0;
    case WM_TIMER:
      if (wparam == kFrameFallbackTimer) {
        AdvanceFade();
      } else if (wparam == kCaretDeadlineTimer) {
        KillTimer(window_, kCaretDeadlineTimer);
        if (waiting_) Place(std::nullopt);
      } else if (wparam == kHoldTimer) {
        KillTimer(window_, kHoldTimer);
        FadeTo(0.0F, kFadeOutDuration);
      }
      return 0;
    case WM_NCHITTEST:
      return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
      return MA_NOACTIVATE;
    case WM_NCDESTROY: {
      // Also when the owner goes away: a later Show makes a new window.
      {
        std::lock_guard lock(mailbox_->mutex);
        mailbox_->alive = false;
        mailbox_->window = nullptr;
      }
      StopFrameClock(*clock_);
      {
        std::lock_guard lock(clock_->mutex);
        clock_->window = nullptr;
      }
      const HWND window = window_;
      window_ = nullptr;
      waiting_ = fading_ = false;
      SetWindowLongPtrW(window, GWLP_USERDATA, 0);
      return DefWindowProcW(window, message, wparam, lparam);
    }
    default:
      return DefWindowProcW(window_, message, wparam, lparam);
  }
}

}  // namespace ziliu::ui
