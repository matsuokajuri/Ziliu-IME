#pragma once
#include "ziliu/core/engine.h"

#include <Windows.h>

#include <bit>
#include <cstdint>
#include <utility>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace ziliu::cassotis::wire {
using Bytes = std::vector<std::uint8_t>;
inline constexpr std::size_t kHeader = 44;
inline constexpr std::uint32_t kMaxPayload = 16u * 1024u * 1024u;
inline constexpr std::uint32_t kMaxText = 1024u * 1024u;
enum Message : std::uint16_t {
  kPing = 3, kPong = 4, kCreate = 5, kDestroy = 6, kReset = 7,
  kActive = 8, kSurrounding = 9, kKey = 10, kResult = 11, kGetState = 12, kSetState = 13,
  kPoll = 17,
  // Ziliu private: captured short-word ranking groups (ZiliuCassotisHost.lpr).
  kZiliuTrace = 200, kZiliuTraceResult = 201
};
enum Key : std::uint16_t {
  kText = 0, kBackspace = 1, kEnter = 3, kSpace = 5, kLeft = 7,
  kRight = 8, kUp = 9, kDown = 10, kPageUp = 13, kPageDown = 14, kRaw = 48,
};
inline void Need(bool ok) {
  if (!ok) throw std::runtime_error("Cassotis CSIM framing or peer failure");
}
inline void Put(Bytes& out, std::uint64_t value, unsigned width) {
  for (unsigned i = 0; i < width; ++i) {
    out.push_back(static_cast<std::uint8_t>(value & 0xffu));
    value >>= 8;
  }
}
struct Reader {
  std::span<const std::uint8_t> bytes;
  std::size_t offset = 0;
  std::uint64_t Get(unsigned width) {
    Need(width <= bytes.size() - offset);
    std::uint64_t result = 0;
    for (unsigned i = 0; i < width; ++i)
      result |= static_cast<std::uint64_t>(bytes[offset++]) << (8u * i);
    return result;
  }
  std::int32_t Signed() { return std::bit_cast<std::int32_t>(static_cast<std::uint32_t>(Get(4))); }
  std::wstring String() {
    const auto size = static_cast<std::uint32_t>(Get(4));
    Need(size <= kMaxText && size <= bytes.size() - offset);
    if (!size) return {};
    const auto* data = reinterpret_cast<const char*>(bytes.data() + offset);
    offset += size;
    const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data,
                                      static_cast<int>(size), nullptr, 0);
    Need(n > 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    Need(MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data,
                             static_cast<int>(size), out.data(), n) == n);
    Need(out.find(L'\0') == std::wstring::npos);
    return out;
  }
};
inline void PutText(Bytes& out, std::wstring_view text) {
  Need(text.size() <= kMaxText && text.find(L'\0') == text.npos);
  if (text.empty()) { Put(out, 0, 4); return; }
  const int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                   static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
  Need(n > 0 && static_cast<std::uint32_t>(n) <= kMaxText);
  Put(out, static_cast<std::uint32_t>(n), 4);
  const auto begin = out.size();
  out.resize(begin + static_cast<std::size_t>(n));
  Need(WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
      static_cast<int>(text.size()), reinterpret_cast<char*>(out.data() + begin),
      n, nullptr, nullptr) == n);
}
inline Bytes Frame(Message type, std::uint64_t id, std::uint64_t context,
                   std::uint64_t generation, const Bytes& payload) {
  Need(payload.size() <= kMaxPayload);
  Bytes frame{'C','S','I','M'};
  Put(frame, 1, 2); Put(frame, 0, 2);
  Put(frame, type, 2); Put(frame, 0, 2); Put(frame, 0, 4);
  Put(frame, id, 8); Put(frame, context, 8); Put(frame, generation, 8);
  Put(frame, payload.size(), 4);
  frame.insert(frame.end(), payload.begin(), payload.end());
  return frame;
}
inline std::uint32_t ResponseSize(std::span<const std::uint8_t> header,
    Message expected, std::uint64_t id, std::uint64_t context, std::uint64_t generation) {
  Need(header.size() == kHeader);
  Reader in{header};
  Need(in.Get(4) == 0x4d495343 && in.Get(2) == 1 && in.Get(2) == 0);
  Need(in.Get(2) == expected && in.Get(2) == 0 && in.Get(4) == 1);
  Need(in.Get(8) == id && in.Get(8) == context && in.Get(8) == generation);
  const auto size = static_cast<std::uint32_t>(in.Get(4));
  Need(size <= kMaxPayload);
  return size;
}
// imt_set_surrounding: payload header, int32 cursor offset (UTF-16 units),
// then the UTF-8 text. The engine uses text[0, cursor) as left context.
inline Bytes SurroundingPayload(std::wstring_view text) {
  Need(text.size() <= 0x7fffffffu);
  Bytes result;
  Put(result, 1, 2); Put(result, 0, 2);
  Put(result, text.size(), 4);
  PutText(result, text);
  return result;
}
inline Bytes KeyPayload(Key key, std::wstring_view text, std::uint64_t tick) {
  Bytes result;
  Put(result, 1, 2); Put(result, 0, 2);
  Put(result, key, 2); Put(result, 0, 2);
  Put(result, 0, 4); Put(result, 0, 4); Put(result, 0, 4);
  Put(result, tick, 8); PutText(result, text);
  return result;
}
struct Result {
  core::CompositionSnapshot snapshot;
  std::wstring commit;
  std::wstring completion;
  std::wstring raw_input;
  bool consumed = false;
  bool pending = false;
  bool raw_selected = false;
  unsigned selection_kind = 0;
};
inline Result DecodeResult(const Bytes& payload) {
  Reader in{payload};
  const auto version = in.Get(2);
  Need((version == 1 || version == 2) && in.Get(2) == 0);
  Result out;
  const auto handled = in.Get(1);
  Need(handled <= 1 && in.Get(2) == 0);
  out.consumed = handled != 0;
  const auto flags = in.Get(1);
  Need((flags & ~0x1full) == 0 && (flags & 12u) != 12u &&
       (version == 2 || !(flags & 16u)));
  out.pending = (flags & 1u) != 0;
  out.selection_kind = static_cast<unsigned>((flags & 12u) >> 2);
  out.raw_selected = (flags & 16u) != 0;
  const auto selected = in.Signed();
  const auto page = in.Signed();
  const auto pages = in.Signed();
  Need(selected >= -1 && page >= 0 && pages >= 0 && (page == 0 || page < pages));
  Need(in.Get(4) == 0);
  out.commit = in.String();
  out.snapshot.preedit = in.String();
  static_cast<void>(in.String()); // normalized query
  out.completion = in.String();
  static_cast<void>(in.String()); // error text
  const auto count = in.Get(4);
  Need(count <= 256);
  for (std::uint64_t i = 0; i < count; ++i) {
    Need(in.Get(1) <= 2 && in.Get(1) <= 2 && in.Get(1) <= 1 && in.Get(1) <= 1);
    const auto score = in.Signed();
    static_cast<void>(in.Signed()); // dictionary score
    static_cast<void>(in.Signed()); // fuzzy cost
    Need(in.Get(4) <= 0x7ff);
    auto text = in.String();
    auto comment = in.String();
    out.snapshot.candidates.push_back({std::move(text), std::move(comment), score * 1.0});
  }
  if (version == 2) out.raw_input = in.String();
  Need(in.offset == in.bytes.size() && (page == 0 || out.raw_input.empty()) &&
       (!out.raw_selected || !out.raw_input.empty()));
  out.snapshot.highlighted_index = selected < 0 ? 0 : static_cast<std::size_t>(selected);
  out.snapshot.has_previous_page = page > 0;
  out.snapshot.has_next_page = pages > 0 && page < pages - 1;
  return out;
}
}
