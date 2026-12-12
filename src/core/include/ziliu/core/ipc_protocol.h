#pragma once

#include "ziliu/core/engine.h"
#include "ziliu/core/broker_instance.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ziliu::core::ipc {

inline constexpr std::uint16_t kProtocolVersion = 14;
inline constexpr std::uint16_t kOldestCompatibleProtocolVersion = 4;
inline constexpr std::size_t kMaximumMessageBytes = 64U * 1024U;
inline constexpr std::size_t kMaximumThemeChunkBytes = 60U * 1024U;
inline constexpr std::size_t kMaximumCandidatesPerPage = 9;
inline constexpr std::size_t kMaximumCandidateWindowPages = 5;
inline constexpr std::size_t kMaximumCandidates =
    kMaximumCandidatesPerPage * kMaximumCandidateWindowPages;
// Protocol v13: at most this many UTF-16 code units of ordinary-field text
// immediately before the caret. Matches the Cassotis engine's left-context cap.
inline constexpr std::size_t kMaximumLeftContextCharacters = 64;
// Protocol v14: bound of Request::edit_text.
inline constexpr std::size_t kMaximumEditCharacters = 64;

enum class Command : std::uint16_t {
  kPing = 1,
  kCreateSession = 2,
  kCloseSession = 3,
  kReset = 4,
  kInputLetter = 5,
  kBackspace = 6,
  kSelectCandidate = 7,
  kPageUp = 8,
  kPageDown = 9,
  kSetTraditional = 10,
  kSetCandidatePageSize = 11,
  kSetChineseCandidatesOnly = 12,
  kInputSeparator = 13,
  kSetCandidateWindowPageCount = 14,
  kGetSettings = 15,
  kGetThemeResource = 16,
  kOpenQuickMenu = 17,
  kRunMenuAction = 18,
  kGetSessionState = 19,
  kSetLeftContext = 20,
  kReportEdit = 21,
};

// Protocol v14, kReportEdit: what TIP did or saw outside the engine, for the
// local usage log only. Low byte of Request::value; for kPunctuation the next
// byte is the number of trailing characters placed after the caret.
enum class EditReport : std::uint32_t {
  kObserving = 1,          // This client reports commits and deletions.
  kPunctuation = 2,        // edit_text was committed without the engine.
  kRawText = 3,
  kDeletedVerified = 4,    // Backspace removed edit_text; the document agreed.
  kDeletedUnverified = 5,  // Same, in a program whose text cannot be read.
};

enum class Status : std::uint16_t {
  kOk = 0,
  kInvalidRequest = 1,
  kSessionNotFound = 2,
  kUnsupported = 3,
  kInternalError = 4,
};

struct Request {
  std::uint64_t request_id = 0;
  std::uint64_t session_id = 0;
  Command command = Command::kPing;
  // Protocol v7: kCreateSession uses 0 for ordinary and 1 for restricted.
  std::uint32_t value = 0;
  // Protocol v8: resource is empty for manifest.json, otherwise a validated
  // relative asset path. The broker only serves the currently active theme.
  std::string theme_id;
  std::string resource;
  std::int32_t point_x = 0;
  std::int32_t point_y = 0;
  // Protocol v13: only kSetLeftContext may carry text. TIP sends it for
  // ordinary (non-restricted) fields only; the Broker never persists it.
  std::wstring left_context;
  // Protocol v14: only kReportEdit may carry text, and only text Ziliu itself
  // committed in this session; never other document text.
  std::wstring edit_text;
};

struct Response {
  std::uint64_t request_id = 0;
  std::uint64_t session_id = 0;
  Status status = Status::kOk;
  bool consumed = false;
  std::wstring commit;
  CompositionSnapshot snapshot;
  std::string settings_text;  // Protocol v6: bounded UTF-8 serialized settings.
  std::vector<std::byte> theme_chunk;  // Protocol v8: bounded raw theme bytes.
  // Protocol v9: per-SessionHost operation generations; zero means unavailable.
  std::uint64_t input_revision = 0;
  std::uint64_t candidate_revision = 0;
  // Protocol v10: identity of the serving PipeServer lifetime; zero means unavailable.
  BrokerInstanceId broker_instance{};
  // Protocol v11: engine-provided dictionary generation; zero is unavailable.
  // An operation revision or a successful initialization is not a substitute.
  std::uint64_t dictionary_epoch = 0;
};

[[nodiscard]] bool EncodeRequest(const Request& request, std::vector<std::byte>* bytes);
[[nodiscard]] bool EncodeRequest(const Request& request, std::uint16_t protocol_version,
                                 std::vector<std::byte>* bytes);
[[nodiscard]] bool DecodeRequest(std::span<const std::byte> bytes, Request* request);
[[nodiscard]] bool DecodeRequest(std::span<const std::byte> bytes, Request* request,
                                 std::uint16_t* protocol_version);
[[nodiscard]] bool EncodeResponse(const Response& response, std::vector<std::byte>* bytes);
[[nodiscard]] bool EncodeResponse(const Response& response, std::uint16_t protocol_version,
                                  std::vector<std::byte>* bytes);
[[nodiscard]] bool DecodeResponse(std::span<const std::byte> bytes, Response* response);
[[nodiscard]] bool DecodeResponse(std::span<const std::byte> bytes, Response* response,
                                  std::uint16_t* protocol_version);

}  // namespace ziliu::core::ipc
