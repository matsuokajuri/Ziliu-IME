#include "csim_wire.h"

#include <array>
#include <cstdlib>
#include <utility>

namespace {
using namespace ziliu::cassotis::wire;
void Check(bool pass) {
  if (!pass) std::abort();
}
template <class F> void Reject(F action) {
  try { action(); }
  catch (const std::runtime_error&) { return; }
  std::abort();
}
Bytes ResultFixture() {
  Bytes msg;
  Put(msg, 2, 2); Put(msg, 0, 2);  // Schema, reserved.
  Put(msg, 1, 1); Put(msg, 0, 2); Put(msg, 1, 1);  // Handled, reserved, pending.
  Put(msg, 1, 4); Put(msg, 1, 4); Put(msg, 3, 4); Put(msg, 0, 4);
  PutText(msg, L""); PutText(msg, L"nihao"); PutText(msg, L"ni'hao");
  PutText(msg, L"世界"); PutText(msg, L"");
  Put(msg, 2, 4);
  for (const auto* word : {L"你好", L"拟好"}) {
    Put(msg, 0, 1); Put(msg, 0, 1); Put(msg, 1, 1); Put(msg, 0, 1);
    Put(msg, 123, 4); Put(msg, 99, 4); Put(msg, 0, 4); Put(msg, 0, 4);
    PutText(msg, word); PutText(msg, L"注");
  }
  PutText(msg, L"");
  return msg;
}
}

int main() {
  using namespace ziliu::cassotis::wire;
  auto payload = KeyPayload(kText, L"你", 0x0102030405060708ull);
  Check(payload.size() == 35 && payload[24] == 4 && payload[28] == 3 &&
        payload[32] == 0xe4 && payload[33] == 0xbd && payload[34] == 0xa0);
  const auto surrounding = SurroundingPayload(L"汽车");
  Check(surrounding.size() == 18 && surrounding[0] == 1 && surrounding[4] == 2 &&
        surrounding[8] == 6 && surrounding[12] == 0xe6);
  Check(SurroundingPayload(L"").size() == 12);
  auto frame = Frame(kPong, 7, 8, 9, payload);
  Check(frame.size() == 44 + payload.size() && frame[0] == 'C' && frame[3] == 'M');
  const auto header = std::span<const std::uint8_t>(frame).first(kHeader);
  Reject([&] { static_cast<void>(ResponseSize(header, kPong, 7, 8, 9)); });
  frame[12] = 1;
  Check(ResponseSize(header, kPong, 7, 8, 9) == payload.size());
  Reject([&] { static_cast<void>(ResponseSize(header, kPong, 7, 9, 9)); });

  auto result = ResultFixture();
  const auto parsed = DecodeResult(result);
  Check(parsed.consumed && parsed.pending && parsed.snapshot.has_next_page &&
        parsed.snapshot.has_previous_page && parsed.snapshot.highlighted_index == 1 &&
        parsed.snapshot.preedit == L"nihao" && parsed.completion == L"世界" &&
        parsed.snapshot.candidates.size() == 2 && parsed.snapshot.candidates[0].text == L"你好" &&
        parsed.snapshot.candidates[1].text == L"拟好" && parsed.snapshot.candidates[0].score == 123);
  auto bad = result;
  bad.pop_back();
  Reject([&] { static_cast<void>(DecodeResult(bad)); });
  bad = result; bad.push_back(0);
  Reject([&] { static_cast<void>(DecodeResult(bad)); });
  bad = result; bad[7] = 0x80;
  Reject([&] { static_cast<void>(DecodeResult(bad)); });
  bad = result; bad[7] = 0x0c;
  Reject([&] { static_cast<void>(DecodeResult(bad)); });
  const std::array<std::uint8_t, 6> malformed{2, 0, 0, 0, 0xc0, 0x80};
  Reject([&] { Reader in{malformed}; static_cast<void>(in.String()); });
}
