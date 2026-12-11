#include "ziliu/broker/usage_store.h"

#include <windows.h>
#include <aclapi.h>
#include <bcrypt.h>
#include <dpapi.h>
#include <sddl.h>
#include <wincrypt.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <memory>
#include <utility>

namespace ziliu::broker::usage_store {
namespace {

constexpr char kEntropy[] = "Ziliu.UsageLog.v1";
constexpr wchar_t kPrefix[] = L"selection-";
constexpr wchar_t kExtension[] = L".zlog";

struct LocalFreeDeleter {
  void operator()(void* value) const noexcept { LocalFree(value); }
};

std::optional<std::wstring> CurrentUserSid() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return std::nullopt;
  DWORD size = 0;
  GetTokenInformation(token, TokenUser, nullptr, 0, &size);
  std::vector<std::byte> buffer(size);
  const bool ok = size != 0 && GetTokenInformation(token, TokenUser, buffer.data(), size, &size);
  CloseHandle(token);
  if (!ok) return std::nullopt;
  wchar_t* text = nullptr;
  if (!ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid, &text)) {
    return std::nullopt;
  }
  std::wstring sid(text);
  LocalFree(text);
  return sid;
}

bool IsMonth(std::wstring_view text) {
  return text.size() == 7 && text[4] == L'-' &&
         std::all_of(text.begin(), text.begin() + 4, [](wchar_t c) { return c >= L'0' && c <= L'9'; }) &&
         std::all_of(text.begin() + 5, text.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

int MonthIndex(std::string_view month) {
  if (month.size() != 7) return -1;
  const int year = std::atoi(std::string(month.substr(0, 4)).c_str());
  const int number = std::atoi(std::string(month.substr(5, 2)).c_str());
  return year * 12 + (number - 1);
}

std::uint64_t RandomRun() {
  std::uint64_t value = 0;
  if (BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&value), sizeof(value),
                      BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0 ||
      value == 0) {
    value = static_cast<std::uint64_t>(
                std::chrono::steady_clock::now().time_since_epoch().count()) ^
            (static_cast<std::uint64_t>(GetCurrentProcessId()) << 32);
  }
  return value;
}

}  // namespace

std::optional<std::filesystem::path> LogDirectory() {
  std::array<wchar_t, 32768> buffer{};
  DWORD length = GetEnvironmentVariableW(L"ZILIU_USAGE_LOG_DIR", buffer.data(),
                                         static_cast<DWORD>(buffer.size()));
  if (length > 0 && length < buffer.size()) return std::filesystem::path(buffer.data());
  length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer.data(),
                                   static_cast<DWORD>(buffer.size()));
  if (length == 0 || length >= buffer.size()) return std::nullopt;
  return std::filesystem::path(buffer.data()) / L"Ziliu" / L"UsageLog";
}

bool EnsurePrivateDirectory(const std::filesystem::path& directory) {
  const auto sid = CurrentUserSid();
  if (!sid) return false;
  std::error_code error;
  std::filesystem::create_directories(directory.parent_path(), error);
  if (error) return false;
  // Full control for this user and SYSTEM only; nothing inherited from above.
  const std::wstring sddl = L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;" + *sid + L")";
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
                                                            &descriptor, nullptr)) {
    return false;
  }
  std::unique_ptr<void, LocalFreeDeleter> owned(descriptor);
  SECURITY_ATTRIBUTES attributes{sizeof(attributes), descriptor, FALSE};
  if (CreateDirectoryW(directory.c_str(), &attributes)) return true;
  if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
  if (std::filesystem::is_symlink(std::filesystem::symlink_status(directory, error)) || error ||
      !std::filesystem::is_directory(directory, error)) {
    return false;
  }
  BOOL present = FALSE;
  BOOL defaulted = FALSE;
  PACL dacl = nullptr;
  if (!GetSecurityDescriptorDacl(descriptor, &present, &dacl, &defaulted) || !present) {
    return false;
  }
  std::wstring path = directory.native();
  return SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT,
                               DACL_SECURITY_INFORMATION | PROTECTED_DACL_SECURITY_INFORMATION,
                               nullptr, nullptr, dacl, nullptr) == ERROR_SUCCESS;
}

std::optional<std::string> Protect(std::string_view plain) {
  DATA_BLOB input{static_cast<DWORD>(plain.size()),
                  reinterpret_cast<BYTE*>(const_cast<char*>(plain.data()))};
  DATA_BLOB entropy{static_cast<DWORD>(sizeof(kEntropy) - 1),
                    reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy))};
  DATA_BLOB output{};
  if (!CryptProtectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                        &output)) {
    return std::nullopt;
  }
  std::unique_ptr<void, LocalFreeDeleter> owned(output.pbData);
  DWORD size = 0;
  constexpr DWORD kFlags = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
  if (!CryptBinaryToStringA(output.pbData, output.cbData, kFlags, nullptr, &size)) {
    return std::nullopt;
  }
  std::string text(size, '\0');
  if (!CryptBinaryToStringA(output.pbData, output.cbData, kFlags, text.data(), &size)) {
    return std::nullopt;
  }
  text.resize(size);
  return text;
}

std::optional<std::string> Unprotect(std::string_view line) {
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.remove_suffix(1);
  if (line.empty()) return std::nullopt;
  DWORD size = 0;
  if (!CryptStringToBinaryA(line.data(), static_cast<DWORD>(line.size()), CRYPT_STRING_BASE64,
                            nullptr, &size, nullptr, nullptr)) {
    return std::nullopt;
  }
  std::vector<BYTE> blob(size);
  if (!CryptStringToBinaryA(line.data(), static_cast<DWORD>(line.size()), CRYPT_STRING_BASE64,
                            blob.data(), &size, nullptr, nullptr)) {
    return std::nullopt;
  }
  DATA_BLOB input{size, blob.data()};
  DATA_BLOB entropy{static_cast<DWORD>(sizeof(kEntropy) - 1),
                    reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy))};
  DATA_BLOB output{};
  if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                          &output)) {
    return std::nullopt;
  }
  std::string plain(reinterpret_cast<const char*>(output.pbData), output.cbData);
  SecureZeroMemory(output.pbData, output.cbData);
  LocalFree(output.pbData);
  return plain;
}

std::string LocalMonth(std::int64_t time_ms) {
  const std::time_t seconds = static_cast<std::time_t>(time_ms / 1000);
  std::tm local{};
  if (localtime_s(&local, &seconds) != 0) return "0000-00";
  char buffer[8];
  std::snprintf(buffer, sizeof(buffer), "%04d-%02d", local.tm_year + 1900, local.tm_mon + 1);
  return buffer;
}

std::filesystem::path MonthFile(const std::filesystem::path& directory, std::string_view month) {
  std::wstring name(kPrefix);
  for (const char c : month) name.push_back(static_cast<wchar_t>(c));
  name += kExtension;
  return directory / name;
}

std::vector<std::string> ListMonths(const std::filesystem::path& directory) {
  std::vector<std::string> months;
  std::error_code error;
  for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end;
       it.increment(error)) {
    const auto name = it->path().filename().wstring();
    const std::wstring_view view(name);
    constexpr std::size_t kPrefixLength = std::size(kPrefix) - 1;
    constexpr std::size_t kExtensionLength = std::size(kExtension) - 1;
    if (view.size() != kPrefixLength + 7 + kExtensionLength || !view.starts_with(kPrefix) ||
        !view.ends_with(kExtension) || !IsMonth(view.substr(kPrefixLength, 7))) {
      continue;
    }
    std::string month;
    for (const wchar_t c : view.substr(kPrefixLength, 7)) month.push_back(static_cast<char>(c));
    months.push_back(std::move(month));
  }
  std::sort(months.begin(), months.end());
  return months;
}

ReadResult ReadMonth(const std::filesystem::path& directory, std::string_view month) {
  ReadResult result;
  std::ifstream stream(MonthFile(directory, month), std::ios::binary);
  std::string line;
  while (std::getline(stream, line)) {
    if (line.empty() || line == "\r") continue;
    const auto plain = Unprotect(line);
    auto event = plain ? core::usage::DecodeEvent(*plain) : std::nullopt;
    if (event) {
      result.events.push_back(std::move(*event));
    } else {
      ++result.rejected_lines;
    }
  }
  return result;
}

void Prune(const std::filesystem::path& directory, std::string_view current_month,
           int keep_months) {
  const int current = MonthIndex(current_month);
  if (current < 0) return;
  for (const auto& month : ListMonths(directory)) {
    if (current - MonthIndex(month) >= keep_months) {
      std::error_code error;
      std::filesystem::remove(MonthFile(directory, month), error);
    }
  }
}

Writer::Writer(std::string engine_name, std::function<bool()> enabled,
               std::optional<std::filesystem::path> directory)
    : engine_name_(std::move(engine_name)),
      enabled_(std::move(enabled)),
      directory_override_(std::move(directory)),
      run_(RandomRun()),
      worker_([this](std::stop_token stop) { Run(stop); }) {}

Writer::~Writer() {
  worker_.request_stop();
  changed_.notify_all();
}

void Writer::Submit(core::usage::Event&& event) {
  event.time_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::system_clock::now().time_since_epoch())
                      .count();
  event.engine = engine_name_;
  event.run = run_;
  {
    std::lock_guard lock(mutex_);
    ++submitted_;
    if (queue_.size() >= kMaximumQueued) {
      ++handled_;  // Dropped: logging must never hold back input.
      return;
    }
    queue_.push_back(std::move(event));
  }
  changed_.notify_all();
}

void Writer::Flush() {
  std::unique_lock lock(mutex_);
  const auto target = submitted_;
  changed_.wait(lock, [&] { return handled_ >= target; });
}

void Writer::Run(std::stop_token stop) {
  for (;;) {
    std::vector<core::usage::Event> batch;
    {
      std::unique_lock lock(mutex_);
      if (!changed_.wait(lock, stop, [&] { return !queue_.empty(); })) return;
      batch.swap(queue_);
    }
    const auto count = batch.size();
    WriteBatch(batch);
    {
      std::lock_guard lock(mutex_);
      handled_ += count;
    }
    changed_.notify_all();
  }
}

void Writer::WriteBatch(std::vector<core::usage::Event>& batch) {
  // The setting is read off the request thread, once per batch.
  if (enabled_ && !enabled_()) return;
  const auto directory = directory_override_ ? directory_override_ : LogDirectory();
  if (!directory || !EnsurePrivateDirectory(*directory)) return;
  std::string current_file_month;
  HANDLE file = INVALID_HANDLE_VALUE;
  for (const auto& event : batch) {
    const auto month = LocalMonth(event.time_ms);
    if (month != current_file_month) {
      if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
      current_file_month = month;
      if (pruned_month_ != month) {
        Prune(*directory, month);
        pruned_month_ = month;
      }
      file = CreateFileW(MonthFile(*directory, month).c_str(), FILE_APPEND_DATA,
                         FILE_SHARE_READ, nullptr, OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED, nullptr);
    }
    if (file == INVALID_HANDLE_VALUE) continue;
    auto line = Protect(core::usage::EncodeEvent(event));
    if (!line) continue;
    line->push_back('\n');
    DWORD written = 0;
    static_cast<void>(WriteFile(file, line->data(), static_cast<DWORD>(line->size()), &written,
                                nullptr));
  }
  if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
}

}  // namespace ziliu::broker::usage_store
