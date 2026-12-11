#include "cassotis_engine.h"
#include "csim_wire.h"

#include <algorithm>
#include <array>
#include <cwchar>
#include <cmath>
#include <atomic>
#include <chrono>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace ziliu::cassotis {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using wire::Bytes;
using wire::Need;
using wire::Message;

// Upstream Cassotis keeps at most 64 characters of left context.
constexpr std::size_t kLeftContextLimit = 64;
// Startup includes loading the language model; a cold disk can be slow.
constexpr auto kWarmupBudget = 30s;
// A host that stayed up this long is considered healthy again, so a later
// failure restarts the backoff from its shortest delay.
constexpr auto kHealthyUptime = 60s;
constexpr auto kMaximumBackoff = 30s;
// The no-learning host is recycled after this much idle time so in-memory
// session history from one restricted field never lingers indefinitely.
constexpr auto kRestrictedIdleRecycle = 60s;

class Handle {
 public:
  explicit Handle(HANDLE value = nullptr) : value_(value) {}
  ~Handle() { Reset(); }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  Handle(Handle&& other) noexcept : value_(std::exchange(other.value_, nullptr)) {}
  Handle& operator=(Handle&& other) noexcept {
    if (this != &other) Reset(std::exchange(other.value_, nullptr));
    return *this;
  }
  void Reset(HANDLE value = nullptr) noexcept {
    if (*this) CloseHandle(value_);
    value_ = value;
  }
  HANDLE Get() const noexcept { return value_; }
  explicit operator bool() const noexcept { return value_ && value_ != INVALID_HANDLE_VALUE; }
 private:
  HANDLE value_;
};
class AttributeList {
 public:
  AttributeList() {
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    Need(size != 0);
    storage_ = std::make_unique<std::byte[]>(size);
    list_ = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage_.get());
    Need(InitializeProcThreadAttributeList(list_, 1, 0, &size) != FALSE);
  }
  ~AttributeList() { DeleteProcThreadAttributeList(list_); }
  LPPROC_THREAD_ATTRIBUTE_LIST Get() const { return list_; }
 private:
  std::unique_ptr<std::byte[]> storage_;
  LPPROC_THREAD_ATTRIBUTE_LIST list_ = nullptr;
};

struct HostFeatures {
  bool personal_ranker = false;
  bool user_patch = false;
  bool ranking_trace = false;
};

// Asks the host binary which Ziliu extensions it has ("--ziliu-features").
// Older hosts reject the argument and report none, so a new Broker never sends
// them a private request (which they would treat as a protocol error).
HostFeatures QueryHostFeatures(const std::filesystem::path& exe);

std::wstring Quote(const std::wstring& value) {
  std::wstring output = L"\"";
  std::size_t slashes = 0;
  for (wchar_t c : value) {
    if (c == L'\\') { ++slashes; continue; }
    output.append(slashes * (c == L'"' ? 2u : 1u) + (c == L'"' ? 1u : 0u), L'\\');
    output.push_back(c); slashes = 0;
  }
  output.append(slashes * 2, L'\\');
  output.push_back(L'"');
  return output;
}

// One private ZiliuCassotisHost.exe child, shared by the sessions of one kind
// (ordinary, or restricted without a user dictionary).
//
// Lifecycle: the child is started asynchronously by EnsureRunning(). Any
// transport failure kills it (Stop) and schedules a restart with exponential
// backoff; each successful start bumps incarnation(), which invalidates every
// engine bound to the previous child so the Broker drops those sessions and
// the TIP creates fresh ones. Operations are never replayed: a request whose
// commit/learning outcome is unknown is abandoned.
//
// Locking: `operations` serializes all pipe traffic and is held by the warmup
// thread while it starts the child. `lifecycle_` guards restart bookkeeping;
// it may be taken while holding `operations`, never the other way round.
class Transport {
 public:
  Transport(std::filesystem::path exe, std::filesystem::path sc, std::filesystem::path tc,
            std::filesystem::path user, HostOptions options = {})
      : exe_(std::move(exe)), sc_(std::move(sc)), tc_(std::move(tc)), user_(std::move(user)),
        personal_ranker_(std::move(options.personal_ranker)),
        pending_patch_(std::move(options.user_patch)) {}

  ~Transport() {
    {
      std::lock_guard lock(lifecycle_);
      shutting_down_ = true;
    }
    if (warmup_.joinable()) {
      warmup_.request_stop();
      warmup_.join();
    }
  }

  [[nodiscard]] bool learning() const noexcept { return !user_.empty(); }
  [[nodiscard]] bool ranking_trace() const noexcept { return trace_supported_.load(); }

  // Planned restart for an engine update; see Backend::restart_with.
  bool RestartWith(const std::function<std::filesystem::path()>& swap) {
    std::unique_lock operation(operations, std::defer_lock);
    if (!operation.try_lock_for(2s)) return false;
    Kill();
    {
      std::lock_guard lock(lifecycle_);
      stop_recorded_ = true;  // Planned: no failure, no backoff.
      next_attempt_ = Clock::now();
    }
    auto patch = swap ? swap() : std::filesystem::path{};
    {
      std::lock_guard lock(lifecycle_);
      pending_patch_ = std::move(patch);
    }
    operation.unlock();
    EnsureRunning();
    return true;
  }

  bool WaitReady(unsigned timeout_ms) {
    const auto until = Clock::now() + std::chrono::milliseconds(timeout_ms);
    while (Clock::now() < until) {
      if (ready_.load()) return true;
      EnsureRunning();
      std::this_thread::sleep_for(50ms);
    }
    return ready_.load();
  }
  [[nodiscard]] bool ready() const noexcept { return ready_.load(); }
  [[nodiscard]] std::uint64_t incarnation() const noexcept { return incarnation_.load(); }
  [[nodiscard]] std::uint64_t revision() const noexcept { return revision_.load(); }
  // Dictionary generation shared by every session of this child: even and
  // nonzero only while no request is in flight. Each request may learn, so it
  // consumes two values; values are never reused, including across restarts.
  [[nodiscard]] std::uint64_t epoch() const noexcept {
    const auto value = epoch_.load();
    return ready_.load() && value >= 2 && (value & 1U) == 0 ? value : 0;
  }

  // Non-blocking: starts the child in the background when it is down and the
  // restart backoff has elapsed.
  void EnsureRunning() {
    std::lock_guard lock(lifecycle_);
    if (ready_.load() || warming_ || shutting_down_ || Clock::now() < next_attempt_) return;
    if (warmup_.joinable()) warmup_.join();  // The previous attempt has finished.
    warming_ = true;
    stop_recorded_ = false;
    warmup_ = std::jthread([this](std::stop_token stop) { Warm(stop); });
  }

  // Restricted host only: restart it (no failure, no backoff) when no session
  // has used it for a while, discarding all in-memory session history.
  void RecycleIfIdle(Clock::duration idle_limit) {
    {
      std::lock_guard lock(lifecycle_);
      if (live_engines_ != 0 || !ready_.load() || Clock::now() - idle_since_ < idle_limit) return;
    }
    std::unique_lock operation(operations, std::try_to_lock);
    if (!operation) return;
    Kill();
    std::lock_guard lock(lifecycle_);
    next_attempt_ = Clock::now();
  }

  void Acquire() {
    std::lock_guard lock(lifecycle_);
    ++live_engines_;
  }
  void Release() {
    std::lock_guard lock(lifecycle_);
    if (live_engines_ != 0 && --live_engines_ == 0) idle_since_ = Clock::now();
  }

  std::timed_mutex operations;

  std::uint64_t NextContext() {
    Need(next_context_ != 0);
    return next_context_++;
  }

  // Kills the child after a failure and schedules a restart. Call with
  // `operations` held (or from the warmup thread, which holds it).
  void Stop() noexcept {
    Kill();
    std::lock_guard lock(lifecycle_);
    if (stop_recorded_) return;
    stop_recorded_ = true;
    const auto now = Clock::now();
    if (now - ready_since_ >= kHealthyUptime) failures_ = 0;
    failures_ = std::min(failures_ + 1, 7);
    const auto delay = std::chrono::milliseconds(500) * (1 << (failures_ - 1));
    next_attempt_ = now + std::min<Clock::duration>(delay, kMaximumBackoff);
  }

  Bytes Ask(Message type, Message expected, std::uint64_t context,
            std::uint64_t generation, Clock::time_point deadline, const Bytes& payload = {},
            std::stop_token stop = {}) {
    try {
      Need(static_cast<bool>(process_) && Clock::now() < deadline && next_request_ != 0);
      const auto id = next_request_++;
      const auto frame = wire::Frame(type, id, context, generation, payload);
      // Anonymous pipe has a 4 KiB buffer. Serialized round trips guarantee
      // no queued write remains at this point; every request fits the buffer.
      Need(frame.size() <= 4096 && WaitForSingleObject(process_.Get(), 0) == WAIT_TIMEOUT);
      BeginMutation();
      DWORD n = 0;
      Need(WriteFile(write_.Get(), frame.data(), static_cast<DWORD>(frame.size()), &n, nullptr) &&
           n == frame.size());
      std::array<std::uint8_t, wire::kHeader> header{};
      Read(header, deadline, stop);
      Bytes response(wire::ResponseSize(header, expected, id, context, generation));
      Read(response, deadline, stop);
      EndMutation();
      return response;
    } catch (...) {
      Stop();  // Never replay an operation with unknown commit/learning outcome.
      throw;
    }
  }
  void Empty(Message type, std::uint64_t context, std::uint64_t generation,
             Clock::time_point deadline, const Bytes& payload = {}) {
    if (!Ask(type, type, context, generation, deadline, payload).empty()) {
      Stop();
      Need(false);
    }
  }
  void Configure(bool traditional, Clock::time_point deadline) {
    if (!state_.empty() && state_[5] == static_cast<std::uint8_t>(traditional)) return;
    if (state_.empty()) state_ = Ask(wire::kGetState, wire::kGetState, 0, 0, deadline);
    Need(state_.size() >= 35 && state_.size() <= 128 && state_[0] == 10 &&
         state_[1] == 0 && state_[2] == 0 && state_[3] == 0 && state_[5] <= 1);
    const auto desired = static_cast<std::uint8_t>(traditional);
    if (state_[5] == desired) return;
    state_[5] = desired;
    Empty(wire::kSetState, 0, 0, deadline, state_);
    const auto previous = revision_.load();
    Need(previous != UINT64_MAX);
    revision_.store(previous + 1);
  }

 private:
  void Warm(std::stop_token stop) {
    std::unique_lock lock(operations);
    bool started = false;
    try {
      const auto deadline = Clock::now() + kWarmupBudget;
      if (!features_checked_) {
        features_ = QueryHostFeatures(exe_);
        features_checked_ = true;
        trace_supported_.store(features_.ranking_trace && learning());
      }
      Start();
      const Bytes ping{67, 83, 73, 77};
      Need(Ask(wire::kPing, wire::kPong, 0, 0, deadline, ping, stop) == ping);
      Configure(false, deadline);
      started = true;
    } catch (...) {
      Stop();
    }
    std::lock_guard guard(lifecycle_);
    if (started) pending_patch_.clear();  // Applied exactly once.
    if (started && !shutting_down_) {
      incarnation_.fetch_add(1);
      ready_since_ = Clock::now();
      idle_since_ = ready_since_;
      EndMutation();  // A restarted child starts from a fresh, unused generation.
      ready_.store(true);
    }
    warming_ = false;  // Must stay the last use of lifecycle_ in this thread.
  }

  void Kill() noexcept {
    ready_.store(false);
    BeginMutation();
    write_.Reset(); read_.Reset();
    job_.Reset();  // KILL_ON_JOB_CLOSE terminates the child.
    process_.Reset();
    state_.clear();
  }

  void BeginMutation() noexcept {
    const auto value = epoch_.load();
    if ((value & 1U) == 0 && value < std::numeric_limits<std::uint64_t>::max() - 2) {
      epoch_.store(value + 1);
    } else if ((value & 1U) == 0) {
      epoch_.store(std::numeric_limits<std::uint64_t>::max());  // Exhausted: fail closed.
    }
  }
  void EndMutation() noexcept {
    const auto value = epoch_.load();
    if ((value & 1U) != 0 && value != std::numeric_limits<std::uint64_t>::max()) {
      epoch_.store(value + 1);
    }
  }

  void Start() {
    Need(exe_.is_absolute() && sc_.is_absolute() && tc_.is_absolute() &&
         (user_.empty() || user_.is_absolute()));
    Need(std::filesystem::is_regular_file(exe_) && std::filesystem::is_regular_file(sc_) &&
         std::filesystem::is_regular_file(tc_));
    if (!user_.empty()) {
      std::error_code error;
      std::filesystem::create_directories(user_.parent_path(), error);
      Need(!error);
    }
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE in_read = nullptr, in_write = nullptr, out_read = nullptr, out_write = nullptr;
    Need(CreatePipe(&in_read, &in_write, &inherit, 4096) != FALSE);
    Handle child_in(in_read), parent_write(in_write);
    Need(CreatePipe(&out_read, &out_write, &inherit, 4096) != FALSE);
    Handle parent_read(out_read), child_out(out_write);
    Need(SetHandleInformation(parent_write.Get(), HANDLE_FLAG_INHERIT, 0) != FALSE &&
         SetHandleInformation(parent_read.Get(), HANDLE_FLAG_INHERIT, 0) != FALSE);
    Handle child_error(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   &inherit, OPEN_EXISTING, 0, nullptr));
    Need(static_cast<bool>(child_error));
    Handle group(CreateJobObjectW(nullptr, nullptr));
    Need(static_cast<bool>(group));
    // No free-memory admission gate and no CPU affinity cap: the host picks its
    // own model thread count. A hard per-process commit limit still bounds it.
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE |
        JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    limits.ProcessMemoryLimit = 4ull * 1024ull * 1024ull * 1024ull;
    Need(SetInformationJobObject(group.Get(), JobObjectExtendedLimitInformation,
                                 &limits, sizeof(limits)) != FALSE);
    std::array<HANDLE, 3> inherited{child_in.Get(), child_out.Get(), child_error.Get()};
    AttributeList attributes;
    Need(UpdateProcThreadAttribute(attributes.Get(), 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
              inherited.data(), sizeof(inherited), nullptr, nullptr) != FALSE);
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = child_in.Get();
    start.StartupInfo.hStdOutput = child_out.Get();
    start.StartupInfo.hStdError = child_error.Get();
    start.lpAttributeList = attributes.Get();
    PROCESS_INFORMATION pi{};
    // An empty user dictionary runs the engine without any persistent learning.
    std::wstring args = Quote(exe_.native()) + L" --stdio --dictionary " + Quote(sc_.native()) +
                         L" --dictionary-traditional " + Quote(tc_.native()) +
                         L" --user-dictionary " + Quote(user_.native());
    if (learning()) {
      std::error_code error;
      if (features_.personal_ranker && personal_ranker_.is_absolute() &&
          std::filesystem::is_regular_file(personal_ranker_, error)) {
        args += L" --personal-ranker " + Quote(personal_ranker_.native());
      }
      std::filesystem::path patch;
      {
        std::lock_guard lock(lifecycle_);
        patch = pending_patch_;
      }
      if (features_.user_patch && patch.is_absolute() &&
          std::filesystem::is_regular_file(patch, error)) {
        args += L" --user-patch " + Quote(patch.native());
      }
    }
    Need(CreateProcessW(exe_.c_str(), args.data(), nullptr, nullptr, TRUE,
         CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
         exe_.parent_path().c_str(), &start.StartupInfo, &pi) != FALSE);
    Handle process(pi.hProcess), thread(pi.hThread);
    if (!AssignProcessToJobObject(group.Get(), process.Get())) {
      TerminateProcess(process.Get(), 1);  // This suspended process is ours.
      Need(false);
    }
    Need(ResumeThread(thread.Get()) != static_cast<DWORD>(-1));
    process_ = std::move(process); write_ = std::move(parent_write);
    read_ = std::move(parent_read); job_ = std::move(group);
  }
  void Read(std::span<std::uint8_t> data, Clock::time_point deadline, std::stop_token stop) {
    while (!data.empty()) {
      Need(!stop.stop_requested() && Clock::now() < deadline);
      DWORD available = 0;
      Need(PeekNamedPipe(read_.Get(), nullptr, 0, nullptr, &available, nullptr) != FALSE);
      if (available == 0) {
        Need(WaitForSingleObject(process_.Get(), 0) == WAIT_TIMEOUT);
        Sleep(1);
        continue;
      }
      const auto chunk = static_cast<DWORD>(std::min<std::size_t>(data.size(), available));
      DWORD n = 0;
      Need(ReadFile(read_.Get(), data.data(), chunk, &n, nullptr) && n > 0 && n <= chunk);
      data = data.subspan(n);
    }
  }

  const std::filesystem::path exe_, sc_, tc_, user_, personal_ranker_;
  // Guarded by `operations` (set once by the warmup thread).
  bool features_checked_ = false;
  HostFeatures features_;
  std::atomic<bool> trace_supported_{false};
  // Guarded by `lifecycle_`.
  std::filesystem::path pending_patch_;
  // Guarded by `operations`.
  Handle process_, write_, read_, job_;
  std::uint64_t next_request_ = 1, next_context_ = 1;
  Bytes state_;
  // Lock-free readers.
  std::atomic<bool> ready_{false};
  std::atomic<std::uint64_t> revision_{1};
  std::atomic<std::uint64_t> incarnation_{0};
  std::atomic<std::uint64_t> epoch_{1};  // Odd: unavailable until the first start.
  // Guarded by `lifecycle_`.
  std::mutex lifecycle_;
  bool warming_ = false;
  bool shutting_down_ = false;
  bool stop_recorded_ = false;
  int failures_ = 0;
  std::size_t live_engines_ = 0;
  Clock::time_point next_attempt_{};
  Clock::time_point ready_since_{};
  Clock::time_point idle_since_{};
  std::jthread warmup_;
};

class CassotisEngine final : public core::Engine {
 public:
  CassotisEngine(std::shared_ptr<Transport> peer, bool restricted)
      : peer_(std::move(peer)), restricted_(restricted), incarnation_(peer_->incarnation()) {
    Need(peer_->ready() && incarnation_ != 0);
    snapshot_revision_ = peer_->revision();
    peer_->Acquire();
  }
  ~CassotisEngine() override {
    if (context_ != 0 && Healthy()) {
      const auto deadline = Clock::now() + 25ms;
      std::unique_lock lock(peer_->operations, std::defer_lock);
      if (lock.try_lock_until(deadline) && Healthy()) {
        try { peer_->Empty(wire::kDestroy, context_, generation_, deadline); } catch (...) {}
      }
    }
    SecureZeroMemory(left_context_.data(), left_context_.size() * sizeof(wchar_t));
    peer_->Release();
  }
  [[nodiscard]] bool Healthy() const noexcept override {
    return peer_->ready() && peer_->incarnation() == incarnation_;
  }
  [[nodiscard]] std::uint64_t DictionaryEpoch() const noexcept override {
    return Healthy() ? peer_->epoch() : 0;
  }
  [[nodiscard]] core::VersionedCompositionSnapshot SnapshotWithDictionaryEpoch() const override {
    // The generation under which this session's result was produced, captured
    // inside the serialized operation; later traffic from other sessions does
    // not retroactively relabel it.
    auto snapshot = Snapshot();
    const bool current = Healthy() && snapshot_revision_ == peer_->revision();
    return {std::move(snapshot), current ? result_epoch_ : 0};
  }
  void Reset() override {
    Run([&](auto deadline) {
      peer_->Empty(wire::kReset, context_, Advance(), deadline);
      result_ = {}; offset_ = 0;
    });
  }
  bool ProcessLetter(wchar_t letter) override {
    return Input(wire::kText, std::wstring_view(&letter, 1));
  }
  bool ProcessSeparator() override { return Input(wire::kText, L"'"); }
  bool Backspace() override { return Input(wire::kBackspace); }
  bool PageUp() override { return Page(false); }
  bool PageDown() override { return Page(true); }
  void SetCandidatePageSize(std::size_t size) override {
    page_size_ = std::clamp<std::size_t>(size, 1, 9); offset_ = 0;
  }
  void SetCandidateWindowPageCount(std::size_t) override {
    // Native results contain only one Cassotis page. Do not speculate by
    // pressing extra page keys just to fill the frontend's preferred window.
  }
  void SetTraditional(bool enabled) override {
    if (traditional_ == enabled) return;
    traditional_ = enabled;
    Reset();
  }
  void SetChineseCandidatesOnly(bool enabled) override {
    chinese_only_ = enabled; offset_ = 0;
  }
  void SetLeftContext(std::wstring_view text) override {
    if (restricted_) return;  // Defense in depth: SessionHost already drops it.
    if (text.size() > kLeftContextLimit) text.remove_prefix(text.size() - kLeftContextLimit);
    SecureZeroMemory(left_context_.data(), left_context_.size() * sizeof(wchar_t));
    left_context_.assign(text);
    left_context_pending_ = true;
  }
  std::vector<core::RankingGroup> LastRankingGroups() override {
    std::vector<core::RankingGroup> groups;
    if (restricted_ || !peer_->ranking_trace()) return groups;
    Run([&](auto deadline) {
      const auto payload = peer_->Ask(wire::kZiliuTrace, wire::kZiliuTraceResult, context_,
                                      generation_, deadline);
      wire::Reader in{payload};
      const auto text = in.String();
      Need(in.offset == payload.size());
      groups = ParseRankingTrace(text);
    });
    return groups;
  }
  core::SelectionResult Select(std::size_t index) override {
    core::SelectionResult commit;
    Run([&](auto deadline) {
      if (snapshot_revision_ != peer_->revision()) return;
      const auto visible = Visible();
      if (offset_ >= visible.size() || index >= visible.size() - offset_ || index >= page_size_) return;
      const auto selected = visible[offset_ + index];
      if (selected == result_.snapshot.candidates.size()) {
        Send(wire::kRaw, {}, deadline);
      } else if (result_.selection_kind == 1 && selected < 4) {
        const auto key = static_cast<wchar_t>(L'a' + selected);
        Send(wire::kText, std::wstring_view(&key, 1), deadline);
      } else if (result_.selection_kind == 0 && selected < 9) {
        const auto key = static_cast<wchar_t>(L'1' + selected);
        Send(wire::kText, std::wstring_view(&key, 1), deadline);
      } else {
        // Unlabelled list: use native selection movement, never synthesize
        // a commit from displayed text (that would skip learning/conversion).
        for (unsigned i = 0; i < 10 && result_.snapshot.highlighted_index != selected; ++i) {
          const auto before = result_.snapshot.highlighted_index;
          Send(before > selected ? wire::kLeft : wire::kRight, {}, deadline);
          if (before == result_.snapshot.highlighted_index) return;
        }
        if (result_.snapshot.highlighted_index != selected) return;
        Send(wire::kSpace, {}, deadline);
      }
      commit = {result_.consumed, std::move(result_.commit)};
      offset_ = 0;
    });
    return commit;
  }
  core::CompositionSnapshot Snapshot() const override {
    if (!Healthy() || snapshot_revision_ != peer_->revision()) return {};
    core::CompositionSnapshot out;
    const auto& current = result_.snapshot;
    out.preedit = current.preedit;
    const auto visible = Visible();
    const auto end = std::min(visible.size(), offset_ + page_size_);
    for (auto i = offset_; i < end; ++i) {
      const auto native = visible[i];
      if (native == current.candidates.size()) {
        if (result_.raw_selected) out.highlighted_index = out.candidates.size();
        out.candidates.push_back({result_.raw_input, {}, 0.0});
      } else {
        if (!result_.raw_selected && current.highlighted_index == native)
          out.highlighted_index = out.candidates.size();
        out.candidates.push_back(current.candidates[native]);
      }
    }
    out.has_previous_page = offset_ != 0 || current.has_previous_page;
    out.has_next_page = end < visible.size() || current.has_next_page;
    return out;
  }

 private:
  template <class Operation> bool Run(Operation op) {
    if (!Healthy()) {
      // The child died or was replaced. Ask for a restart; the Broker drops
      // this session on its next request and the TIP buffers keys meanwhile.
      peer_->EnsureRunning();
      result_ = {}; offset_ = 0;
      return false;
    }
    // A port smoke sample took 70 ms even before the TSF hop. Do not use
    // the performance target as a transport-failure timer. The full latency
    // gate is measured separately, and a timed-out request is never replayed.
    const auto deadline = Clock::now() + 200ms;
    std::unique_lock lock(peer_->operations, std::defer_lock);
    // Busy (another session or a warmup holds the pipe): this key is simply
    // not handled. It is not a transport failure and must not kill the child.
    if (!lock.try_lock_until(deadline) || !Healthy()) return false;
    try {
      EnsureContext(deadline);
      op(deadline);
      result_epoch_ = peer_->epoch();
      return true;
    } catch (...) {
      peer_->Stop();
      result_ = {}; offset_ = 0;
      peer_->EnsureRunning();
      return false;
    }
  }
  void EnsureContext(Clock::time_point deadline) {
    if (context_ != 0) return;
    context_ = peer_->NextContext();
    peer_->Empty(wire::kCreate, context_, generation_, deadline);
    peer_->Empty(wire::kActive, context_, generation_, deadline, {1, 0, 0, 0, 1});
  }
  std::uint64_t Advance() {
    Need(generation_ != UINT64_MAX);
    return ++generation_;
  }
  void Send(wire::Key key, std::wstring_view text, Clock::time_point deadline) {
    auto data = wire::KeyPayload(key, text, GetTickCount64());
    result_ = wire::DecodeResult(peer_->Ask(wire::kKey, wire::kResult, context_, Advance(),
                                           deadline, data));
  }
  bool Input(wire::Key key, std::wstring_view text = {}) {
    bool handled = false;
    Run([&](auto deadline) {
      peer_->Configure(traditional_, deadline);
      snapshot_revision_ = peer_->revision();
      if (left_context_pending_ && result_.snapshot.preedit.empty()) {
        // Left context applies to the composition this key starts.
        auto payload = wire::SurroundingPayload(left_context_);
        left_context_pending_ = false;
        SecureZeroMemory(left_context_.data(), left_context_.size() * sizeof(wchar_t));
        left_context_.clear();
        peer_->Empty(wire::kSurrounding, context_, Advance(), deadline, payload);
        SecureZeroMemory(payload.data(), payload.size());
      }
      Send(key, text, deadline);
      handled = result_.consumed;
      offset_ = 0;
    });
    return handled;
  }
  std::vector<std::size_t> Visible() const {
    const auto& candidates = result_.snapshot.candidates;
    std::vector<std::size_t> visible;
    for (std::size_t i = 0; i < candidates.size(); ++i)
      if (!chinese_only_ || core::IsChineseCandidate(candidates[i].text)) visible.push_back(i);
    if (!chinese_only_ && !result_.raw_input.empty()) visible.push_back(candidates.size());
    return visible;
  }
  bool Page(bool down) {
    if (!Healthy() || snapshot_revision_ != peer_->revision()) return false;
    const auto visible = Visible();
    if (down && offset_ + page_size_ < visible.size()) { offset_ += page_size_; return true; }
    if (!down && offset_ != 0) { offset_ -= page_size_; return true; }
    if (down ? !result_.snapshot.has_next_page : !result_.snapshot.has_previous_page) return false;
    if (!Input(down ? wire::kPageDown : wire::kPageUp)) return false;
    if (!down) {
      const auto count = Visible().size();
      if (count) offset_ = ((count - 1) / page_size_) * page_size_;
    }
    return true;
  }
  std::shared_ptr<Transport> peer_;
  const bool restricted_;
  const std::uint64_t incarnation_;
  std::uint64_t context_ = 0, generation_ = 1, snapshot_revision_ = 0, result_epoch_ = 0;
  std::size_t page_size_ = 9, offset_ = 0;
  bool traditional_ = false, chinese_only_ = true, left_context_pending_ = false;
  std::wstring left_context_;
  wire::Result result_;
};

HostFeatures QueryHostFeatures(const std::filesystem::path& exe) {
  HostFeatures features;
  try {
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE out_read = nullptr, out_write = nullptr;
    Need(CreatePipe(&out_read, &out_write, &inherit, 4096) != FALSE);
    Handle parent_read(out_read), child_out(out_write);
    Need(SetHandleInformation(parent_read.Get(), HANDLE_FLAG_INHERIT, 0) != FALSE);
    Handle child_in(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                &inherit, OPEN_EXISTING, 0, nullptr));
    Need(static_cast<bool>(child_in));
    std::array<HANDLE, 2> inherited{child_in.Get(), child_out.Get()};
    AttributeList attributes;
    Need(UpdateProcThreadAttribute(attributes.Get(), 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
              inherited.data(), sizeof(inherited), nullptr, nullptr) != FALSE);
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdInput = child_in.Get();
    start.StartupInfo.hStdOutput = child_out.Get();
    start.StartupInfo.hStdError = child_out.Get();
    start.lpAttributeList = attributes.Get();
    std::wstring args = Quote(exe.native()) + L" --ziliu-features";
    PROCESS_INFORMATION pi{};
    Need(CreateProcessW(exe.c_str(), args.data(), nullptr, nullptr, TRUE,
                        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr,
                        exe.parent_path().c_str(), &start.StartupInfo, &pi) != FALSE);
    Handle process(pi.hProcess), thread(pi.hThread);
    child_out.Reset();
    if (WaitForSingleObject(process.Get(), 5000) != WAIT_OBJECT_0) {
      TerminateProcess(process.Get(), 1);  // Our own short-lived child.
      return features;
    }
    DWORD code = 1;
    std::string output(512, '\0');
    DWORD n = 0;
    if (!GetExitCodeProcess(process.Get(), &code) || code != 0 ||
        !ReadFile(parent_read.Get(), output.data(), static_cast<DWORD>(output.size()), &n,
                  nullptr)) {
      return features;
    }
    output.resize(n);
    if (!output.starts_with("ziliu-host-features 1")) return features;
    features.personal_ranker = output.find(" personal-ranker") != output.npos;
    features.user_patch = output.find(" user-patch") != output.npos;
    features.ranking_trace = output.find(" ranking-trace") != output.npos;
  } catch (...) {
  }
  return features;
}

}  // namespace

bool HostSupportsExtensions(const std::filesystem::path& bundled_host_exe) {
  const auto features = QueryHostFeatures(bundled_host_exe);
  return features.personal_ranker && features.user_patch && features.ranking_trace;
}

std::vector<core::RankingGroup> ParseRankingTrace(std::wstring_view text) {
  constexpr std::size_t kMaximumGroups = 32;
  constexpr std::size_t kMaximumRows = 16;
  std::vector<core::RankingGroup> groups;
  for (std::size_t start = 0; start < text.size();) {
    const auto newline = text.find(L'\n', start);
    const auto line = text.substr(start, newline == text.npos ? text.npos : newline - start);
    start = newline == text.npos ? text.size() : newline + 1;
    std::vector<std::wstring_view> fields;
    for (std::size_t at = 0;;) {
      const auto tab = line.find(L'\t', at);
      fields.push_back(line.substr(at, tab == line.npos ? line.npos : tab - at));
      if (tab == line.npos) break;
      at = tab + 1;
    }
    if (fields.size() == 2 && fields[0] == L"G" && (fields[1] == L"0" || fields[1] == L"1")) {
      if (groups.size() >= kMaximumGroups) return {};
      groups.push_back({fields[1] == L"1", {}});
      continue;
    }
    if (fields.size() != core::kRankingFeatureCount + 3 || fields[0] != L"R" || groups.empty() ||
        groups.back().rows.size() >= kMaximumRows || fields[1].empty()) {
      return {};  // Malformed: log nothing rather than something wrong.
    }
    core::RankingRow row;
    row.text = std::wstring(fields[1]);
    for (std::size_t i = 0; i <= core::kRankingFeatureCount; ++i) {
      const std::wstring number(fields[2 + i]);
      wchar_t* end = nullptr;
      const double value = std::wcstod(number.c_str(), &end);
      if (number.empty() || end != number.c_str() + number.size() || !std::isfinite(value)) {
        return {};
      }
      if (i < core::kRankingFeatureCount) {
        row.features[i] = value;
      } else {
        row.base_score = value;
      }
    }
    groups.back().rows.push_back(std::move(row));
  }
  return groups;
}

namespace {

std::pair<std::shared_ptr<Transport>, core::SessionHost::EngineFactory> MakeFactory(
    const std::filesystem::path& bundled_host_exe,
    const std::filesystem::path& simplified_dictionary,
    const std::filesystem::path& traditional_dictionary,
    const std::filesystem::path& user_dictionary, HostOptions options) {
  auto ordinary = std::make_shared<Transport>(bundled_host_exe, simplified_dictionary,
                                              traditional_dictionary, user_dictionary,
                                              std::move(options));
  // Restricted fields get the real engine in a separate child that has no
  // user dictionary: nothing typed there is learned or persisted, and nothing
  // from ordinary input is visible to it. Started on first use.
  auto restricted = std::make_shared<Transport>(bundled_host_exe, simplified_dictionary,
                                                traditional_dictionary, std::filesystem::path{});
  ordinary->EnsureRunning();
  auto factory = [ordinary, restricted](bool is_restricted) -> std::unique_ptr<core::Engine> {
    const auto& peer = is_restricted ? restricted : ordinary;
    if (is_restricted) peer->RecycleIfIdle(kRestrictedIdleRecycle);
    peer->EnsureRunning();
    if (!peer->ready()) return nullptr;  // The TIP buffers keys and retries.
    try { return std::make_unique<CassotisEngine>(peer, is_restricted); }
    catch (...) { return nullptr; }
  };
  return {ordinary, std::move(factory)};
}

}  // namespace

core::SessionHost::EngineFactory CreateEngineFactory(
    const std::filesystem::path& bundled_host_exe,
    const std::filesystem::path& simplified_dictionary,
    const std::filesystem::path& traditional_dictionary,
    const std::filesystem::path& user_dictionary, HostOptions options) {
  return MakeFactory(bundled_host_exe, simplified_dictionary, traditional_dictionary,
                     user_dictionary, std::move(options))
      .second;
}

Backend CreateBackend(const std::filesystem::path& bundled_host_exe,
                      const std::filesystem::path& simplified_dictionary,
                      const std::filesystem::path& traditional_dictionary,
                      const std::filesystem::path& user_dictionary, HostOptions options) {
  auto [ordinary, factory] = MakeFactory(bundled_host_exe, simplified_dictionary,
                                         traditional_dictionary, user_dictionary,
                                         std::move(options));
  Backend backend;
  backend.factory = std::move(factory);
  backend.restart_with = [ordinary](const std::function<std::filesystem::path()>& swap) {
    return ordinary->RestartWith(swap);
  };
  backend.wait_ready = [ordinary](unsigned timeout_ms) { return ordinary->WaitReady(timeout_ms); };
  return backend;
}
}  // namespace ziliu::cassotis
