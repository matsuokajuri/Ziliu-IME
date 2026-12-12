#pragma once

#include "ziliu/core/engine.h"
#include "ziliu/core/settings.h"

#include <memory>

namespace ziliu::broker {

// Whether the scheme's data is installed beside the executable.
[[nodiscard]] bool SchemeAvailable(core::PinyinScheme scheme);

// Starts the Rime runtime as soon as the detached Broker process launches,
// before the first user key can become responsible for cold-start work. One
// process serves one scheme: the first call decides.
void WarmUpEngineRuntime(core::PinyinScheme scheme = core::PinyinScheme::kIce);

// Loads rime.dll beside ZiliuBroker.exe. A missing or incompatible runtime is
// a supported development state and falls back to the deterministic engine.
[[nodiscard]] std::unique_ptr<core::Engine> CreateEngine(bool restricted = false);

}  // namespace ziliu::broker
