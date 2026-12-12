#pragma once

// Recognizes Backspace presses that remove text Ziliu has just committed, so
// the Broker's local usage log can record "committed, deleted, retyped".
//
// Privacy boundary (docs/USAGE-LOG.md):
// - CommitTrail holds only text this service committed in the current ordinary
//   session, at most kLimit UTF-16 units, in memory. It is wiped with the session.
// - ProbeCaret classifies the field first and reads text only in an ordinary
//   field; that text is compared locally and never sent or stored.
// - The key itself is never eaten or delayed beyond one bounded Broker exchange.
#include "input_privacy.h"
#include "left_context.h"

#include <windows.h>
#include <msctf.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <new>
#include <optional>
#include <string>
#include <string_view>

namespace ziliu::tsf::detail {

class CommitTrail final {
 public:
  static constexpr std::size_t kLimit = 64;

  struct Deletion {
    std::wstring text;
    bool verified = false;
  };

  CommitTrail() = default;
  ~CommitTrail() { Clear(); }
  CommitTrail(const CommitTrail&) = delete;
  CommitTrail& operator=(const CommitTrail&) = delete;

  [[nodiscard]] bool empty() const noexcept { return text_.empty(); }

  void Clear() noexcept {
    if (!text_.empty()) SecureZeroMemory(text_.data(), text_.size() * sizeof(wchar_t));
    text_.clear();
    caret_uncertain_ = false;
  }

  // `text` now stands immediately before the caret.
  void Append(std::wstring_view text) {
    if (caret_uncertain_) Clear();  // Not necessarily adjacent to the older text.
    text_ = TrimLeftContext(text_ + std::wstring(text), kLimit);
  }

  // Any key the application handles itself may move the caret or add text.
  void OnOtherKey() noexcept { caret_uncertain_ = !text_.empty(); }

  // Backspace is about to reach the application. `before_caret` is the text in
  // front of the caret, or nullopt when the program does not expose it. Returns
  // the character being removed if it is (or must be assumed to be) ours.
  [[nodiscard]] std::optional<Deletion> OnBackspace(
      const std::optional<std::wstring>& before_caret) {
    if (text_.empty()) return std::nullopt;
    const std::size_t unit =
        text_.size() >= 2 && text_.back() >= 0xDC00 && text_.back() <= 0xDFFF ? 2 : 1;
    if (before_caret.has_value()) {
      const std::size_t common = std::min(before_caret->size(), text_.size());
      if (common < unit || std::wstring_view(*before_caret).substr(before_caret->size() - common) !=
                               std::wstring_view(text_).substr(text_.size() - common)) {
        return std::nullopt;  // The caret is elsewhere; it may come back.
      }
      caret_uncertain_ = false;
    } else if (caret_uncertain_) {
      Clear();
      return std::nullopt;
    }
    Deletion deletion{text_.substr(text_.size() - unit), before_caret.has_value()};
    text_.resize(text_.size() - unit);
    return deletion;
  }

 private:
  std::wstring text_;
  bool caret_uncertain_ = false;
};

struct CaretProbe {
  InputPrivacy privacy = InputPrivacy::kBlocked;
  bool insertion_point = false;  // False for a selection: Backspace removes that.
  std::optional<std::wstring> before;
};

// Under a lock the caller already holds.
inline CaretProbe ProbeCaretLocked(ITfContext* context, TfEditCookie cookie) {
  CaretProbe probe;
  probe.privacy = ClassifyScope(context, cookie);
  if (probe.privacy != InputPrivacy::kOrdinary) return probe;
  TF_SELECTION selection{};
  ULONG fetched = 0;
  const HRESULT selected =
      context->GetSelection(cookie, TF_DEFAULT_SELECTION, 1, &selection, &fetched);
  Microsoft::WRL::ComPtr<ITfRange> range;
  range.Attach(selection.range);
  BOOL empty = FALSE;
  if (selected != S_OK || fetched != 1 || !range || range->IsEmpty(cookie, &empty) != S_OK) {
    return probe;
  }
  probe.insertion_point = empty != FALSE;
  if (!probe.insertion_point) return probe;
  auto text = ReadLeftContext(context, cookie, CommitTrail::kLimit);
  TF_STATUS status{};
  const bool transitory =
      FAILED(context->GetStatus(&status)) || (status.dwStaticFlags & TF_SS_TRANSITORY) != 0;
  // Nothing in front of the caret is evidence only from a real document;
  // transitory stores (IMM32 programs) simply do not expose theirs.
  if (!text.empty() || !transitory) probe.before = std::move(text);
  return probe;
}

class CaretProbeSession final : public ITfEditSession {
 public:
  explicit CaretProbeSession(ITfContext* context) : context_(context) {}

  STDMETHODIMP QueryInterface(REFIID interface_id, void** object) override {
    if (object == nullptr) return E_INVALIDARG;
    *object = nullptr;
    if (interface_id == IID_IUnknown || interface_id == IID_ITfEditSession) {
      *object = static_cast<ITfEditSession*>(this);
      AddRef();
      return S_OK;
    }
    return E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG remaining = --references_;
    if (remaining == 0) delete this;
    return remaining;
  }

  STDMETHODIMP DoEditSession(TfEditCookie cookie) override {
    probe_ = ProbeCaretLocked(context_.Get(), cookie);
    return S_OK;
  }

  [[nodiscard]] CaretProbe Take() { return std::move(probe_); }

 private:
  ~CaretProbeSession() = default;
  std::atomic<ULONG> references_{1};
  Microsoft::WRL::ComPtr<ITfContext> context_;
  CaretProbe probe_;
};

// Fails closed (kBlocked) when the host refuses a synchronous read lock.
inline CaretProbe ProbeCaret(ITfContext* context, TfClientId client_id, DWORD activation_flags) {
  if (ContextBlocksInput(context, activation_flags)) return {};
  auto* session = new (std::nothrow) CaretProbeSession(context);
  if (session == nullptr) return {};
  HRESULT session_result = E_FAIL;
  const HRESULT requested = context->RequestEditSession(client_id, session,
                                                        TF_ES_SYNC | TF_ES_READ, &session_result);
  CaretProbe probe;
  if (requested == S_OK && session_result == S_OK) probe = session->Take();
  session->Release();
  return probe;
}

}  // namespace ziliu::tsf::detail
