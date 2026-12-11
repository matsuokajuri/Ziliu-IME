#pragma once

// Bounded read of the text immediately before the caret in an ORDINARY field,
// used only to give the engine left context for the next composition.
//
// Privacy boundary (see docs/CASSOTIS.md):
// - The caller must already hold a TSF edit cookie and must have classified the
//   field as InputPrivacy::kOrdinary for this key; restricted/blocked fields are
//   never read.
// - At most `limit` UTF-16 code units are read; nothing is logged or persisted
//   by the TIP. The text crosses only the per-user Broker pipe.
// - Any failure yields an empty string (no context), never an error.
#include <windows.h>
#include <msctf.h>
#include <wrl/client.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace ziliu::tsf::detail {

// Keeps the last `limit` code units of `text`, never splitting a surrogate
// pair, and drops everything up to and including the last NUL. Pure function
// so it can be tested without TSF.
inline std::wstring TrimLeftContext(std::wstring_view text, std::size_t limit) {
  const auto nul = text.find_last_of(L'\0');
  if (nul != std::wstring_view::npos) {
    text.remove_prefix(nul + 1);
  }
  if (text.size() > limit) {
    text.remove_prefix(text.size() - limit);
  }
  // A leading low surrogate lost its high half; a trailing high surrogate
  // (caret inside a pair) has no low half. Drop either rather than send
  // ill-formed UTF-16 the protocol would reject.
  if (!text.empty() && text.front() >= 0xDC00 && text.front() <= 0xDFFF) {
    text.remove_prefix(1);
  }
  if (!text.empty() && text.back() >= 0xD800 && text.back() <= 0xDBFF) {
    text.remove_suffix(1);
  }
  std::wstring result;
  result.reserve(text.size());
  for (std::size_t index = 0; index < text.size(); ++index) {
    const wchar_t unit = text[index];
    if (unit >= 0xD800 && unit <= 0xDBFF) {
      if (index + 1 < text.size() && text[index + 1] >= 0xDC00 && text[index + 1] <= 0xDFFF) {
        result.push_back(unit);
        result.push_back(text[++index]);
      }
      continue;
    }
    if (unit >= 0xDC00 && unit <= 0xDFFF) {
      continue;
    }
    result.push_back(unit);
  }
  return result;
}

inline std::wstring ReadLeftContext(ITfContext* context, TfEditCookie cookie,
                                    std::size_t limit) {
  if (context == nullptr || limit == 0 || limit > 256) {
    return {};
  }
  TF_SELECTION selection{};
  ULONG fetched = 0;
  if (context->GetSelection(cookie, TF_DEFAULT_SELECTION, 1, &selection, &fetched) != S_OK ||
      fetched != 1 || selection.range == nullptr) {
    if (selection.range != nullptr) selection.range->Release();
    return {};
  }
  Microsoft::WRL::ComPtr<ITfRange> range;
  range.Attach(selection.range);
  if (selection.style.fInterimChar != FALSE ||
      FAILED(range->Collapse(cookie, TF_ANCHOR_START))) {
    return {};
  }
  LONG shifted = 0;
  if (FAILED(range->ShiftStart(cookie, -static_cast<LONG>(limit), &shifted, nullptr)) ||
      shifted >= 0 || shifted < -static_cast<LONG>(limit)) {
    return {};
  }
  wchar_t buffer[256]{};
  ULONG count = 0;
  if (range->GetText(cookie, 0, buffer, static_cast<ULONG>(limit), &count) != S_OK ||
      count > limit) {
    SecureZeroMemory(buffer, sizeof(buffer));
    return {};
  }
  auto result = TrimLeftContext(std::wstring_view(buffer, count), limit);
  SecureZeroMemory(buffer, sizeof(buffer));
  return result;
}

}  // namespace ziliu::tsf::detail
