#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ziliu::core {

enum class CandidateLayout {
  kVertical,
  kHorizontal,
};

enum class InputModeSwitchKey {
  kShift,
  kControl,
};

enum class PunctuationStyle {
  kFullWidth,
  kHalfWidth,
};

enum class PageKeySet {
  kCommaPeriod,
  kSemicolonApostrophe,
  kBrackets,
};

enum class CharacterSet {
  kSimplified,
  kTraditional,
};

enum class DefaultInputMode {
  kChinese,
  kEnglish,
};

enum class ThemeMode {
  kSystem,
  kLight,
  kDark,
};

enum class CandidatePageMode {
  kSingleLine,
  kMultiLine,
};

// The Rime pinyin scheme (docs/RIME-SCHEMES.md). Each has its own data folder,
// user dictionary and engine name in the usage log.
enum class PinyinScheme {
  kIce,
  kFrost,
  kWanxiang,
};
// "ice", "frost", "wanxiang": the settings value and the suffix in the log.
[[nodiscard]] const char* PinyinSchemeName(PinyinScheme scheme) noexcept;

struct Settings {
  CandidateLayout candidate_layout = CandidateLayout::kVertical;
  std::size_t candidate_count = 5;
  InputModeSwitchKey input_mode_switch_key = InputModeSwitchKey::kShift;
  PunctuationStyle punctuation_style = PunctuationStyle::kFullWidth;
  bool auto_pair_punctuation = true;
  PageKeySet page_key_set = PageKeySet::kCommaPeriod;
  CharacterSet character_set = CharacterSet::kSimplified;
  DefaultInputMode default_input_mode = DefaultInputMode::kChinese;
  bool chinese_candidates_only = true;
  bool initialism_spelling = true;
  bool spelling_correction = true;
  bool correction_gn_ng = true;
  bool correction_mg_ng = true;
  bool correction_iou_iu = true;
  bool correction_uei_ui = true;
  bool correction_uen_un = true;
  bool fuzzy_z_zh = false;
  bool fuzzy_c_ch = false;
  bool fuzzy_s_sh = false;
  bool fuzzy_l_n = false;
  bool fuzzy_f_h = false;
  bool fuzzy_r_l = false;
  bool fuzzy_an_ang = false;
  bool fuzzy_en_eng = false;
  bool fuzzy_in_ing = false;
  bool fuzzy_ian_iang = false;
  bool fuzzy_uan_uang = false;
  bool smart_numeric_punctuation = true;
  ThemeMode theme_mode = ThemeMode::kSystem;
  std::string active_theme_id = "org.ziliu.default";
  CandidatePageMode candidate_page_mode = CandidatePageMode::kSingleLine;
  bool custom_candidate_colors = false;
  std::uint32_t preedit_color = 0x202124;
  std::uint32_t highlighted_candidate_color = 0x0067C0;
  std::uint32_t candidate_text_color = 0x202124;
  std::uint32_t candidate_background_color = 0xFAFAFA;
  bool custom_candidate_fonts = false;
  std::string candidate_chinese_font_family = "Source Han Sans SC";
  std::string candidate_english_font_family = "Segoe UI Variable Text";
  bool custom_candidate_font_size = false;
  std::size_t candidate_font_size = 17;
  bool candidate_scale_with_text = true;
  bool custom_theme_scale_with_windows = true;
  // Program file names (e.g. "KeePassXC.exe") whose fields are always treated
  // as restricted: no left context, no learning. Matched case-insensitively.
  std::vector<std::string> private_processes;
  // Local typing-trace log (keys, candidates, commits, deletions after a
  // commit) for ranking improvements. Raw events stay
  // encrypted on this machine; restricted fields and private programs are
  // never logged. See docs/USAGE-LOG.md.
  bool usage_log = true;
  PinyinScheme pinyin_scheme = PinyinScheme::kIce;

  bool operator==(const Settings&) const = default;
};

struct CandidatePalette {
  std::uint32_t preedit_color = 0;
  std::uint32_t highlighted_candidate_color = 0;
  std::uint32_t candidate_text_color = 0;
  std::uint32_t candidate_background_color = 0;
  std::uint32_t muted_color = 0;
  std::uint32_t highlight_background_color = 0;

  bool operator==(const CandidatePalette&) const = default;
};

struct CandidatePageSlice {
  std::size_t offset = 0;
  std::size_t count = 0;

  bool operator==(const CandidatePageSlice&) const = default;
};

struct CandidatePageWindow {
  CandidatePageSlice active;
  CandidatePageSlice visible;
  std::size_t row_count = 0;

  bool operator==(const CandidatePageWindow&) const = default;
};

inline constexpr std::size_t kMinimumCandidateCount = 3;
inline constexpr std::size_t kMaximumCandidateCount = 9;
inline constexpr std::size_t kCandidateWindowPageCount = 5;
inline constexpr std::size_t kMinimumCandidateFontSize = 14;
inline constexpr std::size_t kMaximumCandidateFontSize = 24;

inline constexpr std::size_t kMaximumPrivateProcesses = 64;
inline constexpr std::size_t kMaximumPrivateProcessNameBytes = 128;

// A bare program file name ending in .exe: no path, no wildcard, no control
// characters, at most kMaximumPrivateProcessNameBytes UTF-8 bytes.
[[nodiscard]] bool IsValidPrivateProcessName(std::string_view name);
// Splits on CR, LF, '|' and ';', trims, drops invalid entries and
// case-insensitive (ASCII) duplicates, and keeps at most kMaximumPrivateProcesses.
[[nodiscard]] std::vector<std::string> ParsePrivateProcessList(std::string_view text);

[[nodiscard]] Settings ParseSettings(std::string_view text);
[[nodiscard]] std::string SerializeSettings(const Settings& settings);
[[nodiscard]] Settings ResolveEffectiveCandidateAppearanceSettings(
    const Settings& settings);
[[nodiscard]] CandidatePalette ResolveCandidatePalette(const Settings& settings,
                                                        bool dark_theme);
[[nodiscard]] CandidatePageSlice MakeCandidatePageSlice(std::size_t candidate_total,
                                                        std::size_t page_size,
                                                        std::size_t requested_offset);
[[nodiscard]] CandidatePageWindow MakeCandidatePageWindow(std::size_t candidate_total,
                                                          std::size_t page_size,
                                                          std::size_t highlighted_index,
                                                          bool expanded);

}  // namespace ziliu::core
