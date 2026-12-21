#include "window_support.h"

#include <ole2.h>
#include <dwmapi.h>
#include <UIAutomation.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>

namespace ziliu::ui {
namespace {

// Frames closer together than this are not worth the host's time.
constexpr double kMinimumFrameInterval = 6.0;

std::optional<RECT> ReadFocusedCaret(HWND foreground, HWND focus) {
  using Microsoft::WRL::ComPtr;
  DWORD process = 0;
  const DWORD thread = GetWindowThreadProcessId(foreground, &process);
  GUITHREADINFO info{sizeof(info)};
  if (GetForegroundWindow() != foreground || process != GetCurrentProcessId() ||
      !GetGUIThreadInfo(thread, &info) || info.hwndFocus != focus) {
    return std::nullopt;
  }
  ComPtr<IUIAutomation2> automation;
  // Windows rejects the earlier 30-ms setting; 100 ms is a supported bound.
  if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER,
                               IID_PPV_ARGS(automation.GetAddressOf()))) ||
      FAILED(automation->put_ConnectionTimeout(100)) ||
      FAILED(automation->put_TransactionTimeout(100))) {
    return std::nullopt;
  }
  static_cast<void>(automation->put_AutoSetFocus(FALSE));
  ComPtr<IUIAutomationElement> element;
  int element_process = 0;
  if (FAILED(automation->GetFocusedElement(element.GetAddressOf())) || !element ||
      FAILED(element->get_CurrentProcessId(&element_process)) ||
      static_cast<DWORD>(element_process) != process) {
    return std::nullopt;
  }
  ComPtr<IUIAutomationTextPattern2> pattern;
  ComPtr<IUIAutomationTextRange> range;
  BOOL active = FALSE;
  if (FAILED(element->GetCurrentPatternAs(UIA_TextPattern2Id,
          IID_PPV_ARGS(pattern.GetAddressOf()))) || !pattern ||
      FAILED(pattern->GetCaretRange(&active, range.GetAddressOf())) || !active || !range) {
    return std::nullopt;
  }
  SAFEARRAY* bounds = nullptr;
  if (FAILED(range->GetBoundingRectangles(&bounds)) || !bounds) {
    return std::nullopt;
  }
  LONG first = 0;
  LONG last = -1;
  double* values = nullptr;
  std::optional<RECT> result;
  if (SafeArrayGetDim(bounds) == 1 && SafeArrayGetElemsize(bounds) == sizeof(double) &&
      SUCCEEDED(SafeArrayGetLBound(bounds, 1, &first)) &&
      SUCCEEDED(SafeArrayGetUBound(bounds, 1, &last)) && last - first + 1 == 4 &&
      SUCCEEDED(SafeArrayAccessData(bounds, reinterpret_cast<void**>(&values)))) {
    if (std::all_of(values, values + 4, [](double v) { return std::isfinite(v) && std::abs(v) < 1000000; }) &&
        values[2] >= 0 && values[3] > 0) {
      result = RECT{static_cast<LONG>(std::floor(values[0])),
                    static_cast<LONG>(std::floor(values[1])),
                    static_cast<LONG>(std::ceil(values[0] + values[2])),
                    static_cast<LONG>(std::ceil(values[1] + values[3]))};
    }
    SafeArrayUnaccessData(bounds);
  }
  SafeArrayDestroy(bounds);
  ComPtr<IUIAutomationElement> current;
  BOOL same = FALSE;
  if (GetForegroundWindow() != foreground || !GetGUIThreadInfo(thread, &info) ||
      info.hwndFocus != focus ||
      FAILED(automation->GetFocusedElement(current.GetAddressOf())) || !current ||
      FAILED(automation->CompareElements(element.Get(), current.Get(), &same)) || !same) {
    return std::nullopt;
  }
  return result;
}

struct CaretQuery {
  std::shared_ptr<CandidateCaretMailbox> mailbox;
  std::uint64_t revision;
  HMODULE module;
  HWND foreground;
  HWND focus;
};

void CALLBACK QueryCaretOnWorker(PTP_CALLBACK_INSTANCE callback, void* parameter) {
  std::unique_ptr<CaretQuery> query(static_cast<CaretQuery*>(parameter));
  // UI Automation can call back into the app's UI thread. Never block that
  // thread waiting for it, and keep this DLL mapped until the callback returns.
  FreeLibraryWhenCallbackReturns(callback, query->module);
  std::optional<RECT> rectangle;
  const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  if (SUCCEEDED(initialized)) {
    rectangle = ReadFocusedCaret(query->foreground, query->focus);
    CoUninitialize();
  }
  auto& box = *query->mailbox;
  std::lock_guard lock(box.mutex);
  box.pending = false;
  box.completed_revision = query->revision;
  box.rectangle = rectangle;
  if (box.alive && box.window) {
    PostMessageW(box.window, kCaretPositionReady,
                 reinterpret_cast<WPARAM>(query->mailbox.get()), 0);
  }
}

struct FrameWorker {
  std::shared_ptr<CandidateFrameClock> clock;
  HMODULE module;
};

void CALLBACK PaceFramesOnWorker(PTP_CALLBACK_INSTANCE callback, void* parameter) {
  std::unique_ptr<FrameWorker> worker(static_cast<FrameWorker*>(parameter));
  FreeLibraryWhenCallbackReturns(callback, worker->module);
  CallbackMayRunLong(callback);
  auto& clock = *worker->clock;
  double last = NativeAnimationMilliseconds() - kMinimumFrameInterval;
  for (;;) {
    const double waiting = NativeAnimationMilliseconds();
    const HRESULT flushed = DwmFlush();
    double now = NativeAnimationMilliseconds();
    if (FAILED(flushed) || now - waiting < 0.5) {
      Sleep(1);  // Without a compositor to wait for.
      now = NativeAnimationMilliseconds();
    }
    std::lock_guard lock(clock.mutex);
    if (!clock.running || clock.window == nullptr) {
      clock.worker = false;
      return;
    }
    if (clock.pending || now - last < kMinimumFrameInterval) continue;
    if (!PostMessageW(clock.window, kAnimationFrame, 0, 0)) {
      clock.running = clock.worker = false;
      return;
    }
    clock.pending = true;
    last = now;
  }
}

// Keeps this DLL mapped for a callback, which gives the reference back.
HMODULE ReferenceThisModule() {
  HMODULE module = nullptr;
  return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<const wchar_t*>(&QueryCaretOnWorker), &module)
             ? module
             : nullptr;
}

}  // namespace

double NativeAnimationMilliseconds() {
  static const double ticks_per_ms = [] {
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    return static_cast<double>(frequency.QuadPart) / 1000.0;
  }();
  LARGE_INTEGER counter{};
  QueryPerformanceCounter(&counter);
  return static_cast<double>(counter.QuadPart) / ticks_per_ms;
}

bool QueryCaret(const std::shared_ptr<CandidateCaretMailbox>& mailbox, HWND foreground,
                HWND focus) {
  std::lock_guard lock(mailbox->mutex);
  if (mailbox->pending) return true;
  ++mailbox->revision;
  if (!mailbox->alive) return true;
  const HMODULE module = ReferenceThisModule();
  if (module == nullptr) return false;
  auto query = std::make_unique<CaretQuery>(
      CaretQuery{mailbox, mailbox->revision, module, foreground, focus});
  if (!TrySubmitThreadpoolCallback(QueryCaretOnWorker, query.get(), nullptr)) {
    FreeLibrary(module);
    return false;
  }
  static_cast<void>(query.release());
  mailbox->pending = true;
  return true;
}

bool RunFrameClock(const std::shared_ptr<CandidateFrameClock>& clock) {
  std::lock_guard lock(clock->mutex);
  clock->running = true;
  if (clock->worker) return true;
  const HMODULE module = ReferenceThisModule();
  if (module == nullptr) return false;
  auto worker = std::make_unique<FrameWorker>(FrameWorker{clock, module});
  if (!TrySubmitThreadpoolCallback(PaceFramesOnWorker, worker.get(), nullptr)) {
    FreeLibrary(module);
    return false;
  }
  static_cast<void>(worker.release());
  clock->worker = true;
  return true;
}

void AcknowledgeFrame(CandidateFrameClock& clock) {
  std::lock_guard lock(clock.mutex);
  clock.pending = false;
}

void StopFrameClock(CandidateFrameClock& clock) {
  std::lock_guard lock(clock.mutex);
  clock.running = false;
}

bool UseDarkTheme(core::ThemeMode mode) {
  if (mode == core::ThemeMode::kDark) {
    return true;
  }
  if (mode == core::ThemeMode::kLight) {
    return false;
  }
  DWORD use_light_theme = 1;
  DWORD size = sizeof(use_light_theme);
  const LSTATUS result = RegGetValueW(
      HKEY_CURRENT_USER,
      L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
      L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &use_light_theme, &size);
  return result == ERROR_SUCCESS && use_light_theme == 0;
}

}  // namespace ziliu::ui
