#include "../src/tsf/src/switch_key.h"

#include <cstdint>
#include <cstdlib>
#include <iostream>

namespace {
void Expect(bool value, const char* message) {
  if (!value) {
    std::cerr << "FAILED: " << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}
}  // namespace

int main() {
  using ziliu::tsf::detail::SwitchKeyTap;
  constexpr auto kLimit = SwitchKeyTap::kMaximumTapMilliseconds;
  SwitchKeyTap key;
  Expect(!key.Release(0, false), "a release without a press is no tap");
  key.Press(1000, false);
  Expect(key.down() && key.Release(1000 + kLimit, false) && !key.down(), "a tap toggles");
  key.Press(1000, false);
  Expect(!key.Release(1001 + kLimit, false), "a long hold does not");
  key.Press(1000, false);
  Expect(!key.Release(1100, true), "a mouse click in between does not");
  key.Press(1000, false);
  key.OtherKey();
  Expect(!key.Release(1100, false), "a chord does not");

  // Auto-repeat neither restarts the clock nor forgets the other key.
  key.Press(1000, false);
  key.Press(1000 + kLimit, true);
  Expect(!key.Release(1100 + kLimit, false), "repeats keep the first press time");
  key.Press(1000, false);
  key.OtherKey();
  key.Press(1050, true);
  Expect(!key.Release(1100, false), "repeats keep the chord");

  // The release went elsewhere.
  key.Press(1000, false);
  key.Clear();
  key.OtherKey();
  Expect(!key.down() && !key.Release(1100, false), "cleared");
  key.Press(1000, false);
  key.Press(90'000, false);
  Expect(key.Release(90'100, false), "a fresh press starts over");
  key.Press(0xFFFFFFF0U, false);
  Expect(key.Release(0x20U, false), "the message time may wrap around");
  std::cout << "switch key tests passed\n";
}
