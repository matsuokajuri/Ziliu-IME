#pragma once
#include "ziliu/core/session_host.h"

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace ziliu::cassotis {

// Optional inputs of the ordinary (learning) host. Both are local files the
// Broker or the updater chose; never paths from TIP messages.
struct HostOptions {
  // Loaded with --personal-ranker when the file exists at host start.
  std::filesystem::path personal_ranker;
  // Applied once with --user-patch at the next host start (then forgotten).
  std::filesystem::path user_patch;
};

// All paths are absolute and supplied by the Broker, never by TIP messages.
// One private, persistent host process is shared by ordinary sessions.
[[nodiscard]] core::SessionHost::EngineFactory CreateEngineFactory(
    const std::filesystem::path& bundled_host_exe,
    const std::filesystem::path& simplified_dictionary,
    const std::filesystem::path& traditional_dictionary,
    const std::filesystem::path& user_dictionary, HostOptions options = {});

// Factory plus a planned restart of the ordinary host for engine updates.
struct Backend {
  core::SessionHost::EngineFactory factory;
  // Stops the ordinary host (its sessions end; the TIP recreates them and
  // buffers keys), runs `swap` while no host process has the files open,
  // optionally sets a one-time user patch, then starts the host again in the
  // background. Returns false (and changes nothing) if the pipe stays busy.
  std::function<bool(const std::function<std::filesystem::path()>& swap)> restart_with;
  // Waits up to `timeout_ms` for the ordinary host to answer again.
  std::function<bool(unsigned timeout_ms)> wait_ready;
};
[[nodiscard]] Backend CreateBackend(const std::filesystem::path& bundled_host_exe,
                                    const std::filesystem::path& simplified_dictionary,
                                    const std::filesystem::path& traditional_dictionary,
                                    const std::filesystem::path& user_dictionary,
                                    HostOptions options = {});

// True when the host binary has the Ziliu extensions (personal ranker, user
// patch, ranking trace). Runs it once with --ziliu-features.
[[nodiscard]] bool HostSupportsExtensions(const std::filesystem::path& bundled_host_exe);

// Parses the private trace payload ("G\t0|1" / "R\ttext\t36 numbers\tscore").
[[nodiscard]] std::vector<core::RankingGroup> ParseRankingTrace(std::wstring_view text);
}
