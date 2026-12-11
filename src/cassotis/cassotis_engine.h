#pragma once
#include "ziliu/core/session_host.h"

#include <filesystem>

namespace ziliu::cassotis {
// All paths are absolute and supplied by the Broker, never by TIP messages.
// One private, persistent host process is shared by ordinary sessions.
[[nodiscard]] core::SessionHost::EngineFactory CreateEngineFactory(
    const std::filesystem::path& bundled_host_exe,
    const std::filesystem::path& simplified_dictionary,
    const std::filesystem::path& traditional_dictionary,
    const std::filesystem::path& user_dictionary);
}
