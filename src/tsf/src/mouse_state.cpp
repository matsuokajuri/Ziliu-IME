#include "switch_key.h"

#include <windows.h>

#include <initializer_list>

namespace ziliu::tsf::detail {

bool MouseUsedSinceLastCall() {
  // The "pressed since" half is best effort, since other programs may ask too;
  // SwitchKeyTap's time limit backs it up.
  bool used = false;
  for (const int button : {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON}) {
    used = GetAsyncKeyState(button) != 0 || used;
  }
  return used;
}

}  // namespace ziliu::tsf::detail
