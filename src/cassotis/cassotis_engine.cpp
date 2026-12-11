#include "cassotis_engine.h"
#include "csim_wire.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <thread>
#include <chrono>
#include <mutex>
#include <utility>

namespace ziliu::cassotis {
namespace {
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using wire::Bytes;
using wire::Need;
using wire::Message;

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

class Transport {
 public:
  Transport(std::filesystem::path exe, std::filesystem::path sc, std::filesystem::path tc,
            std::filesystem::path user)
      : exe_(std::move(exe)), sc_(std::move(sc)), tc_(std::move(tc)), user_(std::move(user)) {}

  ~Transport() { warmup_.request_stop(); if (warmup_.joinable()) warmup_.join(); }
  void Warmup() {
    warmup_ = std::jthread([this](std::stop_token stop) {
      std::unique_lock lock(operations);
      try {
        const auto deadline = Clock::now() + 12s;
        const Bytes ping{67, 83, 73, 77};
        Need(Ask(wire::kPing, wire::kPong, 0, 0, deadline, ping, stop) == ping);
        Configure(false, deadline);
        ready_.store(true);
      } catch (...) { Stop(); }
    });
  }
  [[nodiscard]] bool ready() const noexcept { return ready_.load(); }
  [[nodiscard]] std::uint64_t revision() const noexcept { return revision_.load(); }
  std::timed_mutex operations;
  std::uint64_t NextContext() {
    Need(next_context_ != 0);
    return next_context_++;
  }
  void Stop() noexcept {
    ready_.store(false);
    failed_ = true;
    write_.Reset(); read_.Reset(); job_.Reset(); process_.Reset();
  }
  Bytes Ask(Message type, Message expected, std::uint64_t context,
            std::uint64_t generation, Clock::time_point deadline, const Bytes& payload = {},
            std::stop_token stop = {}) {
    try {
      Need(!failed_ && Clock::now() < deadline && next_request_ != 0);
      if (!process_) Start();
      const auto id = next_request_++;
      const auto frame = wire::Frame(type, id, context, generation, payload);
      // Anonymous pipe has a 4 KiB buffer. Serialized round trips guarantee
      // no queued write remains at this point; every request fits the buffer.
      Need(frame.size() <= 4096 && Clock::now() < deadline &&
           WaitForSingleObject(process_.Get(), 0) == WAIT_TIMEOUT);
      DWORD n = 0;
      Need(WriteFile(write_.Get(), frame.data(), static_cast<DWORD>(frame.size()), &n, nullptr) &&
           n == frame.size());
      std::array<std::uint8_t, wire::kHeader> header{};
      Read(header, deadline, stop);
      Bytes response(wire::ResponseSize(header, expected, id, context, generation));
      Read(response, deadline, stop);
      return response;
    } catch (...) {
      Stop(); // Never replay an operation with unknown commit/learning outcome.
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
  void Start() {
    Need(exe_.is_absolute() && sc_.is_absolute() && tc_.is_absolute() && user_.is_absolute());
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    Need(GlobalMemoryStatusEx(&memory) && memory.ullAvailPhys >= 8ull * 1024ull * 1024ull * 1024ull);
    Need(std::filesystem::is_regular_file(exe_) && std::filesystem::is_regular_file(sc_) &&
         std::filesystem::is_regular_file(tc_));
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
    std::wstring args = Quote(exe_.native()) + L" --stdio --dictionary " + Quote(sc_.native()) +
                         L" --dictionary-traditional " + Quote(tc_.native()) +
                         L" --user-dictionary " + Quote(user_.native());
    Need(CreateProcessW(exe_.c_str(), args.data(), nullptr, nullptr, TRUE,
         CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr,
         exe_.parent_path().c_str(), &start.StartupInfo, &pi) != FALSE);
    Handle process(pi.hProcess), thread(pi.hThread);
    if (!AssignProcessToJobObject(group.Get(), process.Get())) {
      TerminateProcess(process.Get(), 1); // This suspended process is ours.
      Need(false);
    }
    DWORD_PTR allowed = 0, system = 0;
    Need(GetProcessAffinityMask(process.Get(), &allowed, &system) != FALSE && allowed != 0);
    const DWORD_PTR first = allowed & (~allowed + 1);
    const DWORD_PTR remaining = allowed & ~first;
    const DWORD_PTR second = remaining & (~remaining + 1);
    Need(SetProcessAffinityMask(process.Get(), first | second) != FALSE);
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
  const std::filesystem::path exe_, sc_, tc_, user_;
  Handle process_, write_, read_, job_;
  std::uint64_t next_request_ = 1, next_context_ = 1;
  bool failed_ = false;
  Bytes state_;
  std::atomic<bool> ready_{false};
  std::atomic<std::uint64_t> revision_{1};
  std::jthread warmup_;
};

class CassotisEngine final : public core::Engine {
 public:
  explicit CassotisEngine(std::shared_ptr<Transport> peer) : peer_(std::move(peer)) {
    const auto deadline = Clock::now() + 32ms;
    std::unique_lock lock(peer_->operations, std::defer_lock);
    Need(lock.try_lock_until(deadline));
    try {
      Need(peer_->ready());
      snapshot_revision_ = peer_->revision();
      context_ = peer_->NextContext();
      peer_->Empty(wire::kCreate, context_, generation_, deadline);
      peer_->Empty(wire::kActive, context_, generation_, deadline, {1, 0, 0, 0, 1});
    } catch (...) {
      peer_->Stop();
      throw;
    }
  }
  ~CassotisEngine() override {
    if (!peer_->ready()) return;
    const auto deadline = Clock::now() + 25ms;
    std::unique_lock lock(peer_->operations, std::defer_lock);
    if (!lock.try_lock_until(deadline)) return;
    try { peer_->Empty(wire::kDestroy, context_, generation_, deadline); } catch (...) {}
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
    if (failed_ || !peer_->ready() || snapshot_revision_ != peer_->revision()) return {};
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
  template <class Operation> void Run(Operation op) {
    if (failed_ || !peer_->ready()) return;
    // A port smoke sample took 70 ms even before the TSF hop. Do not use
    // the performance target as a transport-failure timer. The full latency
    // gate is measured separately, and a timed-out request is never replayed.
    const auto deadline = Clock::now() + 200ms;
    std::unique_lock lock(peer_->operations, std::defer_lock);
    if (!lock.try_lock_until(deadline)) { failed_ = true; result_ = {}; return; }
    try { op(deadline); }
    catch (...) { peer_->Stop(); failed_ = true; result_ = {}; offset_ = 0; }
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
    if (failed_ || !peer_->ready() || snapshot_revision_ != peer_->revision()) return false;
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
  std::uint64_t context_ = 0, generation_ = 1, snapshot_revision_ = 0;
  std::size_t page_size_ = 9, offset_ = 0;
  bool traditional_ = false, chinese_only_ = true, failed_ = false;
  wire::Result result_;
};
}

core::SessionHost::EngineFactory CreateEngineFactory(
    const std::filesystem::path& bundled_host_exe,
    const std::filesystem::path& simplified_dictionary,
    const std::filesystem::path& traditional_dictionary,
    const std::filesystem::path& user_dictionary) {
  auto peer = std::make_shared<Transport>(bundled_host_exe, simplified_dictionary,
                                          traditional_dictionary, user_dictionary);
  peer->Warmup();
  return [peer = std::move(peer)](bool restricted) -> std::unique_ptr<core::Engine> {
    if (restricted) return core::CreateStubEngineForSession(true);
    if (!peer->ready()) return nullptr;
    try { return std::make_unique<CassotisEngine>(peer); }
    catch (...) { return nullptr; }
  };
}
}

