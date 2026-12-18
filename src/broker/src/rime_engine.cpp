#include "ziliu/broker/rime_engine.h"

#include "ziliu/core/ipc_protocol.h"

#include <windows.h>
#include <shlobj.h>

#include <rime_api.h>

#include <algorithm>
#include <span>
#include <optional>
#include <charconv>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ziliu::broker {
namespace {

constexpr int kRimeBackspace = 0xFF08;

// Overlays are copied from the install directory into the Rime user folder.
// A bundled update replaces the user's copy only while the user has not edited
// it: the hash of the copy Ziliu last wrote is kept next to it in
// "<name>.ziliu-bundled". Copies made by older builds (which overwrote on every
// start and kept no record) are recognised by the hashes of every released
// bundled version, in LF and CRLF form, with and without a UTF-8 BOM.
// FNV-1a detects edits; it is not a security boundary.
constexpr std::uint64_t kReleasedDefaultOverlayHashes[] = {
    0x0fe3486777c22972ULL, 0x2763921bad5f4e53ULL, 0x2b0bbd796e088c65ULL, 0x6cc8079954f6d1f3ULL,
    0x760fc9c0eba3f85bULL, 0xa99e30392cd95b42ULL, 0xb76008ac9bafe6d0ULL, 0xb7e087032f05a458ULL,
    0xd456406ce4b7da6eULL, 0xf285d72ca008e821ULL, 0xf29cb424a404636cULL, 0xfd3f403a9928125dULL};
constexpr std::uint64_t kReleasedRimeIceOverlayHashes[] = {
    0x0076cb6085c9c269ULL, 0x0c2057b6bb11754eULL, 0x0c537ad7ace267b8ULL, 0x1d1e0ed34738445fULL,
    0x4625bfd63f368000ULL, 0x4f0faf3d9d04a9c8ULL, 0x58687d72f240e9b8ULL, 0x58f4922307403065ULL,
    0x86094e58c7d81b32ULL, 0x88f5f7e5aeac056dULL, 0x8cbae96d8997ceecULL, 0x9788467c90cd70ecULL,
    0x9b900111bf8803d8ULL, 0xaf8c520361977791ULL, 0xbb81c03a65df2115ULL, 0xd15f7bdc150dbb0bULL,
    0xe3a3dbfae4a3aca3ULL, 0xee0bb12ebfa3d205ULL, 0xee46f27ad6bb9489ULL, 0xee81ae8d9da5cfcaULL};

std::optional<std::uint64_t> HashFile(const std::filesystem::path& path) {
  std::ifstream stream(path, std::ios::binary);
  if (!stream) {
    return std::nullopt;
  }
  std::uint64_t hash = 0xcbf29ce484222325ULL;
  char buffer[4096];
  while (stream.read(buffer, sizeof(buffer)) || stream.gcount() > 0) {
    for (std::streamsize index = 0; index < stream.gcount(); ++index) {
      hash ^= static_cast<unsigned char>(buffer[index]);
      hash *= 0x100000001b3ULL;
    }
  }
  if (stream.bad()) {
    return std::nullopt;
  }
  return hash;
}

std::optional<std::uint64_t> ReadOverlayRecord(const std::filesystem::path& record) {
  std::ifstream stream(record, std::ios::binary);
  std::string text;
  if (!stream || !std::getline(stream, text) || text.size() != 16) {
    return std::nullopt;
  }
  std::uint64_t value = 0;
  const auto parsed = std::from_chars(text.data(), text.data() + text.size(), value, 16);
  if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size()) {
    return std::nullopt;
  }
  return value;
}

void WriteOverlayRecord(const std::filesystem::path& record, std::uint64_t hash) {
  char text[17]{};
  const auto written = std::to_chars(text, text + 16, hash, 16);
  std::string value(text, written.ptr);
  value.insert(0, 16 - value.size(), '0');
  std::ofstream stream(record, std::ios::binary | std::ios::trunc);
  stream << value << '\n';
}

// Returns false only when a required first-time copy cannot be made.
bool UpdateBundledOverlay(const std::filesystem::path& source,
                          const std::filesystem::path& destination,
                          std::span<const std::uint64_t> released_hashes) {
  auto record = destination;
  record += L".ziliu-bundled";
  const auto source_hash = HashFile(source);
  if (!source_hash) {
    return false;
  }
  std::error_code status_error;
  const auto status = std::filesystem::symlink_status(destination, status_error);
  if (status.type() == std::filesystem::file_type::not_found) {
    std::error_code copy_error;
    if (!std::filesystem::copy_file(source, destination, std::filesystem::copy_options::none,
                                    copy_error) || copy_error) {
      return false;
    }
    WriteOverlayRecord(record, *source_hash);
    return true;
  }
  if (status_error || !std::filesystem::is_regular_file(status)) {
    return true;  // Something the user put there on purpose; leave it alone.
  }
  const auto current_hash = HashFile(destination);
  if (!current_hash) {
    return true;
  }
  if (*current_hash == *source_hash) {
    if (ReadOverlayRecord(record) != source_hash) WriteOverlayRecord(record, *source_hash);
    return true;
  }
  const auto last_bundled = ReadOverlayRecord(record);
  const bool unmodified =
      last_bundled ? *current_hash == *last_bundled
                   : std::find(released_hashes.begin(), released_hashes.end(), *current_hash) !=
                         released_hashes.end();
  if (!unmodified) {
    return true;  // The user edited this overlay: never overwrite it.
  }
  std::error_code copy_error;
  if (std::filesystem::copy_file(source, destination,
                                 std::filesystem::copy_options::overwrite_existing, copy_error) &&
      !copy_error) {
    WriteOverlayRecord(record, *source_hash);
  }
  return true;
}

std::string ToUtf8(std::wstring_view value) {
  if (value.empty()) {
    return {};
  }
  const int required = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                                           static_cast<int>(value.size()), nullptr, 0, nullptr,
                                           nullptr);
  if (required <= 0) {
    return {};
  }
  std::string result(static_cast<std::size_t>(required), '\0');
  if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value.data(),
                          static_cast<int>(value.size()), result.data(), required, nullptr,
                          nullptr) != required) {
    return {};
  }
  return result;
}

std::wstring FromUtf8(const char* value) {
  if (value == nullptr || *value == '\0') {
    return {};
  }
  const int length = static_cast<int>(std::strlen(value));
  const int required = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value, length, nullptr, 0);
  if (required <= 0) {
    return {};
  }
  std::wstring result(static_cast<std::size_t>(required), L'\0');
  if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value, length, result.data(), required) !=
      required) {
    return {};
  }
  return result;
}

std::wstring FormatPreedit(std::wstring_view preedit) {
  std::wstring result;
  result.reserve(preedit.size());
  bool pending_separator = false;
  for (const wchar_t character : preedit) {
    const bool whitespace =
        character == L' ' || character == L'\t' || character == L'\r' || character == L'\n';
    if (whitespace) {
      pending_separator = !result.empty();
      continue;
    }
    if (pending_separator && result.back() != L'\'' && character != L'\'') {
      result.push_back(L'\'');
    }
    pending_separator = false;
    result.push_back(character);
  }
  return result;
}

std::filesystem::path ExecutableDirectory() {
  std::wstring path(32768, L'\0');
  const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  if (length == 0 || static_cast<std::size_t>(length) >= path.size()) {
    return {};
  }
  path.resize(length);
  return std::filesystem::path(path).parent_path();
}

// Every scheme brings its own default.yaml, Lua and OpenCC files, so each has a
// data folder of its own, and a user folder so that learning does not mix.
struct SchemeInfo {
  const wchar_t* shared_folder;  // Below data.
  const wchar_t* user_folder;    // Below Ziliu in LOCALAPPDATA.
  const char* schema_id;
  const wchar_t* overlay;
  std::span<const std::uint64_t> released_overlays;
  // Rime options that turn traditional output on and off.
  const char* traditional_option;
};

const SchemeInfo& Info(core::PinyinScheme scheme) {
  static const SchemeInfo ice{L"rime", L"Rime", "rime_ice", L"rime_ice.custom.yaml",
                              kReleasedRimeIceOverlayHashes, "traditionalization"};
  static const SchemeInfo frost{L"rime-frost", L"Rime-frost", "rime_frost",
                                L"rime_frost.custom.yaml", {}, "traditionalization"};
  static const SchemeInfo wanxiang{L"rime-wanxiang", L"Rime-wanxiang", "wanxiang",
                                   L"wanxiang.custom.yaml", {}, "s2tw"};
  switch (scheme) {
    case core::PinyinScheme::kFrost: return frost;
    case core::PinyinScheme::kWanxiang: return wanxiang;
    case core::PinyinScheme::kIce: break;
  }
  return ice;
}

std::filesystem::path UserDataDirectory(const SchemeInfo& scheme) {
  std::wstring override_path(32768, L'\0');
  const DWORD override_length =
      GetEnvironmentVariableW(L"ZILIU_RIME_USER_DATA_DIR", override_path.data(),
                              static_cast<DWORD>(override_path.size()));
  if (override_length > 0 && static_cast<std::size_t>(override_length) < override_path.size()) {
    override_path.resize(override_length);
    return override_path;
  }

  PWSTR local_app_data = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_CREATE, nullptr,
                                  &local_app_data))) {
    return {};
  }
  const std::filesystem::path result =
      std::filesystem::path(local_app_data) / L"Ziliu" / scheme.user_folder;
  CoTaskMemFree(local_app_data);
  return result;
}

class RimeRuntime final {
 public:
  ~RimeRuntime() {
    if (api_ != nullptr) {
      api_->finalize();
    }
    if (module_ != nullptr) {
      FreeLibrary(module_);
    }
  }

  RimeRuntime(const RimeRuntime&) = delete;
  RimeRuntime& operator=(const RimeRuntime&) = delete;

  static RimeRuntime& Instance(core::PinyinScheme scheme = core::PinyinScheme::kIce) {
    static RimeRuntime runtime(scheme);
    return runtime;
  }

  [[nodiscard]] RimeApi* api() const noexcept { return api_; }
  [[nodiscard]] const SchemeInfo& scheme() const noexcept { return scheme_; }

 private:
  explicit RimeRuntime(core::PinyinScheme scheme) : scheme_(Info(scheme)) { Initialize(); }

  void Initialize() {
    const auto executable_directory = ExecutableDirectory();
    const auto shared_data_path = executable_directory / L"data" / scheme_.shared_folder;
    const auto library_path = executable_directory / L"rime.dll";
    std::error_code file_error;
    const bool has_library = std::filesystem::is_regular_file(library_path, file_error);
    file_error.clear();
    const bool has_data =
        std::filesystem::is_regular_file(shared_data_path / L"default.yaml", file_error);
    if (executable_directory.empty() || !has_library || !has_data || file_error) {
      return;
    }

    const auto user_data_path = UserDataDirectory(scheme_);
    if (user_data_path.empty()) {
      return;
    }
    std::error_code directory_error;
    std::filesystem::create_directories(user_data_path, directory_error);
    if (directory_error) {
      return;
    }
    if (!UpdateBundledOverlay(shared_data_path / L"default.custom.yaml",
                              user_data_path / L"default.custom.yaml",
                              kReleasedDefaultOverlayHashes) ||
        !UpdateBundledOverlay(shared_data_path / scheme_.overlay,
                              user_data_path / scheme_.overlay, scheme_.released_overlays)) {
      return;
    }

    module_ = LoadLibraryExW(library_path.c_str(), nullptr,
                             LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (module_ == nullptr) {
      return;
    }
    using GetApi = RimeApi*(__cdecl*)();
    const FARPROC procedure = GetProcAddress(module_, "rime_get_api");
    if (procedure == nullptr) {
      FreeLibrary(module_);
      module_ = nullptr;
      return;
    }
    const auto get_api = std::bit_cast<GetApi>(procedure);
    api_ = get_api();
    if (!HasRequiredApi()) {
      api_ = nullptr;
      FreeLibrary(module_);
      module_ = nullptr;
      return;
    }

    shared_data_directory_ = ToUtf8(shared_data_path.native());
    user_data_directory_ = ToUtf8(user_data_path.native());
    if (shared_data_directory_.empty() || user_data_directory_.empty()) {
      api_ = nullptr;
      FreeLibrary(module_);
      module_ = nullptr;
      return;
    }

    RIME_STRUCT(RimeTraits, traits);
    traits.shared_data_dir = shared_data_directory_.c_str();
    traits.user_data_dir = user_data_directory_.c_str();
    traits.distribution_name = "Ziliu";
    traits.distribution_code_name = "ziliu";
    traits.distribution_version = ZILIU_DISTRIBUTION_VERSION;
    traits.app_name = "rime.ziliu";
    traits.min_log_level = 2;
    api_->setup(&traits);
    api_->initialize(&traits);
    // Full maintenance rebuilds the Rime workspace on every Broker cold start.
    // The non-full path checks source timestamps and only schedules deployment
    // after an install, bundled-data update, or user configuration change.
    if (api_->start_maintenance(False)) {
      api_->join_maintenance_thread();
    }
  }

  [[nodiscard]] bool HasRequiredApi() const noexcept {
    return api_ != nullptr && api_->setup != nullptr && api_->initialize != nullptr &&
           api_->finalize != nullptr && api_->start_maintenance != nullptr &&
           api_->join_maintenance_thread != nullptr && api_->create_session != nullptr &&
           api_->destroy_session != nullptr && api_->process_key != nullptr &&
           api_->clear_composition != nullptr && api_->commit_composition != nullptr &&
           api_->get_commit != nullptr && api_->free_commit != nullptr &&
           api_->get_context != nullptr && api_->free_context != nullptr &&
           api_->select_schema != nullptr && api_->set_option != nullptr &&
           api_->set_property != nullptr && api_->get_input != nullptr &&
           api_->select_candidate != nullptr && api_->candidate_list_from_index != nullptr &&
           api_->candidate_list_next != nullptr && api_->candidate_list_end != nullptr;
  }

  const SchemeInfo& scheme_;
  HMODULE module_ = nullptr;
  RimeApi* api_ = nullptr;
  std::string shared_data_directory_;
  std::string user_data_directory_;
};

class RimeEngine final : public core::Engine {
 public:
  RimeEngine(RimeApi* api, RimeSessionId session_id, const SchemeInfo& scheme)
      : api_(api), session_id_(session_id), scheme_(scheme) {}
  ~RimeEngine() override {
    api_->clear_composition(session_id_);
    api_->destroy_session(session_id_);
  }

  void Reset() override {
    ResetPaging();
    ClearTrackedInput();
    api_->clear_composition(session_id_);
    SetLeftContext({});
  }

  // A few characters are enough for the schemes' Lua filters. They stay in this
  // session's memory until the composition ends; SessionHost never passes any
  // for a restricted session.
  void SetLeftContext(std::wstring_view text) override {
    constexpr std::size_t kCharacters = 8;
    if (text.size() > kCharacters) text.remove_prefix(text.size() - kCharacters);
    if (!text.empty() && text.front() >= 0xDC00 && text.front() <= 0xDFFF) text.remove_prefix(1);
    if (text.empty() && !has_left_context_) return;
    has_left_context_ = !text.empty();
    api_->set_property(session_id_, "ziliu_left_context", ToUtf8(text).c_str());
  }

  bool ProcessLetter(wchar_t letter) override {
    if (letter < L'A' || (letter > L'Z' && letter < L'a') || letter > L'z') {
      return false;
    }
    const int keycode = static_cast<int>(letter >= L'A' && letter <= L'Z' ? letter - L'A' + L'a'
                                                                          : letter);
    if (pinyin_letter_count_ >= core::kMaximumPinyinLetters) {
      ResetPaging();
      return true;
    }
    const bool consumed = ProcessTrackedKey(keycode, static_cast<wchar_t>(keycode), true);
    if (consumed) {
      ResetPaging();
    }
    return consumed;
  }

  bool ProcessSeparator() override {
    if (!raw_keys_.empty() && raw_keys_.back() == L'\'') {
      return false;
    }
    const bool consumed = ProcessTrackedKey('\'', L'\'', false);
    if (consumed) {
      ResetPaging();
    }
    return consumed;
  }

  bool Backspace() override {
    if (raw_keys_.empty()) {
      return false;
    }
    if (!automatic_commit_text_prefix_.empty()) {
      raw_keys_.pop_back();
      RebuildComposition();
      ResetPaging();
      return true;
    }
    const bool consumed = api_->process_key(session_id_, kRimeBackspace, 0) != False;
    if (consumed) {
      // After a partial choice Rime takes the choice back and deletes nothing, so
      // count what it still holds instead of assuming one letter less.
      const char* input = api_->get_input(session_id_);
      raw_keys_ = FromUtf8(input);
      pinyin_letter_count_ = static_cast<std::size_t>(
          std::count_if(raw_keys_.begin(), raw_keys_.end(), [](wchar_t key) { return key != L'\''; }));
      ResetPaging();
    }
    return consumed;
  }

  bool PageUp() override {
    if (pinyin_letter_count_ >= core::kMaximumPinyinLetters) {
      return false;
    }
    if (previous_page_offsets_.empty()) {
      return false;
    }
    candidate_offset_ = previous_page_offsets_.back();
    previous_page_offsets_.pop_back();
    return true;
  }

  bool PageDown() override {
    if (pinyin_letter_count_ >= core::kMaximumPinyinLetters) {
      return false;
    }
    const int next_offset = NextVisiblePageOffset();
    if (next_offset < 0) {
      return false;
    }
    previous_page_offsets_.push_back(candidate_offset_);
    candidate_offset_ = next_offset;
    return true;
  }

  void SetCandidatePageSize(std::size_t page_size) override {
    ResetPaging();
    candidate_page_size_ =
        std::clamp<std::size_t>(page_size, 1, core::ipc::kMaximumCandidatesPerPage);
  }

  void SetCandidateWindowPageCount(std::size_t page_count) override {
    ResetPaging();
    candidate_window_page_count_ =
        std::clamp<std::size_t>(page_count, 1, core::ipc::kMaximumCandidateWindowPages);
  }

  void SetTraditional(bool enabled) override {
    ResetPaging();
    api_->set_option(session_id_, scheme_.traditional_option, enabled ? True : False);
  }

  void SetChineseCandidatesOnly(bool enabled) override {
    if (chinese_candidates_only_ == enabled) {
      return;
    }
    chinese_candidates_only_ = enabled;
    ResetPaging();
  }

  core::SelectionResult Select(std::size_t candidate_index) override {
    if (pinyin_letter_count_ >= core::kMaximumPinyinLetters) {
      return {};
    }
    const int source_candidate_index = CandidateIndexForVisible(candidate_index);
    if (candidate_index >= candidate_page_size_ || source_candidate_index < 0 ||
        !api_->select_candidate(session_id_,
                                static_cast<std::size_t>(source_candidate_index))) {
      return {};
    }
    ResetPaging();

    RIME_STRUCT(RimeCommit, commit);
    if (api_->get_commit(session_id_, &commit)) {
      std::wstring result = automatic_commit_text_prefix_ + FromUtf8(commit.text);
      api_->free_commit(&commit);
      ClearTrackedInput();
      SetLeftContext({});
      return core::SelectionResult{true, std::move(result)};
    }

    RIME_STRUCT(RimeContext, context);
    const bool has_context = api_->get_context(session_id_, &context);
    const bool selection_is_complete =
        has_context && context.composition.length > 0 && context.menu.num_candidates == 0;
    if (has_context) {
      api_->free_context(&context);
    }
    if (!selection_is_complete || !api_->commit_composition(session_id_)) {
      return core::SelectionResult{true, {}};
    }
    if (!api_->get_commit(session_id_, &commit)) {
      return core::SelectionResult{true, {}};
    }
    std::wstring result = automatic_commit_text_prefix_ + FromUtf8(commit.text);
    api_->free_commit(&commit);
    ClearTrackedInput();
    SetLeftContext({});
    return core::SelectionResult{true, std::move(result)};
  }

  [[nodiscard]] core::CompositionSnapshot Snapshot() const override {
    core::CompositionSnapshot snapshot = ReadSnapshot();
    if (!automatic_commit_preedit_prefix_.empty()) {
      if (!snapshot.preedit.empty() && automatic_commit_preedit_prefix_.back() != L'\'' &&
          snapshot.preedit.front() != L'\'') {
        snapshot.preedit.insert(snapshot.preedit.begin(), L'\'');
      }
      snapshot.preedit.insert(0, automatic_commit_preedit_prefix_);
    }
    if (!automatic_commit_text_prefix_.empty()) {
      for (auto& candidate : snapshot.candidates) {
        candidate.text.insert(0, automatic_commit_text_prefix_);
      }
    }
    if (snapshot.preedit.empty() && !raw_keys_.empty()) {
      snapshot.preedit = raw_keys_;
    }
    if (pinyin_letter_count_ >= core::kMaximumPinyinLetters) {
      snapshot.candidates.clear();
      snapshot.has_previous_page = false;
      snapshot.has_next_page = false;
    }
    return snapshot;
  }

 private:
  bool ProcessTrackedKey(int keycode, wchar_t raw_key, bool is_letter) {
    const core::CompositionSnapshot before = ReadSnapshot();
    bool accepted = api_->process_key(session_id_, keycode, 0) != False;
    bool has_commit = false;
    RIME_STRUCT(RimeCommit, commit);
    if (api_->get_commit(session_id_, &commit)) {
      AppendAutomaticSegment(FromUtf8(commit.text), before.preedit);
      api_->free_commit(&commit);
      has_commit = true;
    }

    const core::CompositionSnapshot after = ReadSnapshot();
    if (!has_commit && (!accepted || after.preedit.empty()) && !before.preedit.empty() &&
        !before.candidates.empty()) {
      // Rime Ice can auto-clear a long but otherwise valid spelling sequence
      // (notably repeated initials such as "s") without producing a commit.
      // Preserve its first choice as a completed internal segment, then retry
      // the current key in a fresh Rime composition.
      AppendAutomaticSegment(before.candidates.front().text, before.preedit);
      api_->clear_composition(session_id_);
      accepted = api_->process_key(session_id_, keycode, 0) != False;
      if (api_->get_commit(session_id_, &commit)) {
        AppendAutomaticSegment(FromUtf8(commit.text), std::wstring_view{});
        api_->free_commit(&commit);
      }
    }

    if (!accepted && !is_letter) {
      return false;
    }
    raw_keys_.push_back(raw_key);
    if (is_letter) {
      ++pinyin_letter_count_;
    }
    return true;
  }

  void AppendAutomaticSegment(std::wstring_view text, std::wstring_view preedit) {
    automatic_commit_text_prefix_.append(text);
    if (preedit.empty()) {
      return;
    }
    if (!automatic_commit_preedit_prefix_.empty() &&
        automatic_commit_preedit_prefix_.back() != L'\'' && preedit.front() != L'\'') {
      automatic_commit_preedit_prefix_.push_back(L'\'');
    }
    automatic_commit_preedit_prefix_.append(preedit);
  }

  void RebuildComposition() {
    const std::wstring keys = raw_keys_;
    api_->clear_composition(session_id_);
    ClearTrackedInput();
    for (const wchar_t key : keys) {
      const bool is_letter = key != L'\'';
      if (!ProcessTrackedKey(static_cast<int>(key), key, is_letter)) {
        break;
      }
    }
  }

  void ClearTrackedInput() {
    raw_keys_.clear();
    automatic_commit_text_prefix_.clear();
    automatic_commit_preedit_prefix_.clear();
    pinyin_letter_count_ = 0;
  }

  [[nodiscard]] core::CompositionSnapshot ReadSnapshot() const {
    core::CompositionSnapshot snapshot;
    RIME_STRUCT(RimeContext, context);
    if (!api_->get_context(session_id_, &context)) {
      return snapshot;
    }
    snapshot.preedit = FormatPreedit(FromUtf8(context.composition.preedit));
    const bool has_menu = context.menu.num_candidates > 0;
    api_->free_context(&context);

    if (has_menu) {
      const std::size_t current_page = previous_page_offsets_.size();
      const std::size_t first_page =
          (current_page / candidate_window_page_count_) * candidate_window_page_count_;
      int first_candidate_offset = candidate_offset_;
      if (first_page < current_page && first_page < previous_page_offsets_.size()) {
        first_candidate_offset = previous_page_offsets_[first_page];
      }
      const std::size_t active_page = current_page - first_page;
      const std::size_t maximum_candidates =
          candidate_page_size_ * candidate_window_page_count_;
      RimeCandidateListIterator iterator{};
      if (api_->candidate_list_from_index(session_id_, &iterator, first_candidate_offset)) {
        snapshot.candidates.reserve(maximum_candidates);
        while (snapshot.candidates.size() < maximum_candidates &&
               api_->candidate_list_next(&iterator)) {
          const auto& candidate = iterator.candidate;
          const std::wstring candidate_text = FromUtf8(candidate.text);
          if (!ShouldShowCandidate(candidate_text)) {
            continue;
          }
          const std::size_t visible_index = snapshot.candidates.size();
          snapshot.candidates.push_back(core::Candidate{
              candidate_text, FromUtf8(candidate.comment),
              1.0 - static_cast<double>(visible_index) /
                        static_cast<double>(maximum_candidates + 1)});
        }
        api_->candidate_list_end(&iterator);
      }
      if (!snapshot.candidates.empty()) {
        snapshot.highlighted_index =
            std::min(active_page * candidate_page_size_, snapshot.candidates.size() - 1);
      }
      snapshot.has_previous_page = !previous_page_offsets_.empty();
      snapshot.has_next_page = NextVisiblePageOffset() >= 0;
    }
    return snapshot;
  }

  void ResetPaging() {
    candidate_offset_ = 0;
    previous_page_offsets_.clear();
  }

  [[nodiscard]] bool ShouldShowCandidate(std::wstring_view text) const noexcept {
    return !chinese_candidates_only_ || core::IsChineseCandidate(text);
  }

  [[nodiscard]] int CandidateIndexForVisible(std::size_t visible_index) const {
    if (visible_index >= candidate_page_size_) {
      return -1;
    }
    RimeCandidateListIterator iterator{};
    if (!api_->candidate_list_from_index(session_id_, &iterator, candidate_offset_)) {
      return -1;
    }
    int source_index = candidate_offset_;
    std::size_t current_visible_index = 0;
    int result = -1;
    while (api_->candidate_list_next(&iterator)) {
      const int current_source_index = source_index++;
      if (!ShouldShowCandidate(FromUtf8(iterator.candidate.text))) {
        continue;
      }
      if (current_visible_index == visible_index) {
        result = current_source_index;
        break;
      }
      ++current_visible_index;
    }
    api_->candidate_list_end(&iterator);
    return result;
  }

  [[nodiscard]] int NextVisiblePageOffset() const {
    RimeCandidateListIterator iterator{};
    if (!api_->candidate_list_from_index(session_id_, &iterator, candidate_offset_)) {
      return -1;
    }
    int source_index = candidate_offset_;
    std::size_t visible_count = 0;
    int next_offset = -1;
    while (api_->candidate_list_next(&iterator)) {
      const int current_source_index = source_index++;
      if (!ShouldShowCandidate(FromUtf8(iterator.candidate.text))) {
        continue;
      }
      if (visible_count == candidate_page_size_) {
        next_offset = current_source_index;
        break;
      }
      ++visible_count;
    }
    api_->candidate_list_end(&iterator);
    return next_offset;
  }

  RimeApi* api_;
  RimeSessionId session_id_;
  const SchemeInfo& scheme_;
  int candidate_offset_ = 0;
  std::size_t candidate_page_size_ = core::ipc::kMaximumCandidatesPerPage;
  std::size_t candidate_window_page_count_ = 1;
  bool chinese_candidates_only_ = true;
  bool has_left_context_ = false;
  std::wstring raw_keys_;
  std::wstring automatic_commit_text_prefix_;
  std::wstring automatic_commit_preedit_prefix_;
  std::size_t pinyin_letter_count_ = 0;
  std::vector<int> previous_page_offsets_;
};

std::unique_ptr<core::Engine> TryCreateRimeEngine(bool restricted) {
  const RimeRuntime& runtime = RimeRuntime::Instance();
  RimeApi* api = runtime.api();
  if (api == nullptr) {
    return nullptr;
  }
  const RimeSessionId session_id = api->create_session();
  if (session_id == 0) {
    return nullptr;
  }
  if (!api->select_schema(session_id, restricted ? "ziliu_private" : runtime.scheme().schema_id)) {
    api->destroy_session(session_id);
    return nullptr;
  }
  return std::make_unique<RimeEngine>(api, session_id, runtime.scheme());
}

}  // namespace

bool SchemeAvailable(core::PinyinScheme scheme) {
  std::error_code error;
  return std::filesystem::is_regular_file(ExecutableDirectory() / L"data" /
                                              Info(scheme).shared_folder / L"default.yaml",
                                          error);
}

void WarmUpEngineRuntime(core::PinyinScheme scheme) {
  static_cast<void>(RimeRuntime::Instance(scheme));
}

std::unique_ptr<core::Engine> CreateEngine(bool restricted) {
  auto engine = TryCreateRimeEngine(restricted);
  // Missing restricted data fails closed rather than silently changing the
  // private-field engine contract. Ordinary mode retains the development stub.
  if (engine == nullptr && !restricted) {
    engine = core::CreateStubEngine();
  }
  return engine;
}

}  // namespace ziliu::broker
