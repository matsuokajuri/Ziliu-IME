// Emoji and mathematics are found whole and drawn in their own fonts, without a
// missing glyph and without moving the text beside them. Rare Chinese characters
// come from sans-serif fonts where one is installed.
#include "../src/ui/src/symbol_fonts.h"

#include <dwrite_3.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;
using ziliu::ui::detail::FindEmojiRuns;
using ziliu::ui::detail::FindMathRuns;
using Runs = std::vector<ziliu::ui::detail::TextRun>;

int failures = 0;
void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

// Counts glyph runs and notices glyph 0, which fonts draw as a box.
class Inspector final : public IDWriteTextRenderer {
 public:
  bool missing = false;
  int glyphs = 0;
  float baseline = 0;
  std::wstring family;  // Of the last run.
  STDMETHODIMP QueryInterface(REFIID id, void** object) override {
    const bool known = id == __uuidof(IUnknown) || id == __uuidof(IDWritePixelSnapping) ||
                       id == __uuidof(IDWriteTextRenderer);
    *object = known ? this : nullptr;
    return known ? S_OK : E_NOINTERFACE;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return 1; }
  STDMETHODIMP_(ULONG) Release() override { return 1; }
  STDMETHODIMP IsPixelSnappingDisabled(void*, BOOL* disabled) override {
    *disabled = FALSE;
    return S_OK;
  }
  STDMETHODIMP GetCurrentTransform(void*, DWRITE_MATRIX* transform) override {
    *transform = {1, 0, 0, 1, 0, 0};
    return S_OK;
  }
  STDMETHODIMP GetPixelsPerDip(void*, FLOAT* pixels) override {
    *pixels = 1;
    return S_OK;
  }
  STDMETHODIMP DrawGlyphRun(void*, FLOAT, FLOAT baseline_y, DWRITE_MEASURING_MODE,
                            const DWRITE_GLYPH_RUN* run, const DWRITE_GLYPH_RUN_DESCRIPTION*,
                            IUnknown*) override {
    baseline = baseline_y;
    ComPtr<IDWriteFontFace3> face;
    ComPtr<IDWriteLocalizedStrings> names;
    wchar_t name[128]{};
    if (SUCCEEDED(run->fontFace->QueryInterface(IID_PPV_ARGS(&face))) &&
        SUCCEEDED(face->GetFamilyNames(&names)) && SUCCEEDED(names->GetString(0, name, 128))) {
      family = name;
    }
    for (UINT32 index = 0; index < run->glyphCount; ++index) {
      missing = missing || run->glyphIndices[index] == 0;
      ++glyphs;
    }
    return S_OK;
  }
  STDMETHODIMP DrawUnderline(void*, FLOAT, FLOAT, const DWRITE_UNDERLINE*, IUnknown*) override {
    return S_OK;
  }
  STDMETHODIMP DrawStrikethrough(void*, FLOAT, FLOAT, const DWRITE_STRIKETHROUGH*,
                                 IUnknown*) override {
    return S_OK;
  }
  STDMETHODIMP DrawInlineObject(void*, FLOAT, FLOAT, IDWriteInlineObject*, BOOL, BOOL,
                                IUnknown*) override {
    return S_OK;
  }
};

Inspector Inspect(IDWriteFactory* factory, IDWriteTextFormat* format, const std::wstring& text) {
  ComPtr<IDWriteTextLayout> layout;
  Inspector inspector;
  if (FAILED(factory->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), format, 1000,
                                       100, &layout))) {
    inspector.missing = true;
    return inspector;
  }
  ziliu::ui::detail::UseSymbolFonts(factory, format, layout.Get(), text);
  layout->Draw(nullptr, &inspector, 0, 0);
  return inspector;
}

// The first fallback family that has `character`, or nothing.
std::wstring SansFamilyWith(IDWriteFactory* factory, UINT32 character) {
  ComPtr<IDWriteFontCollection> collection;
  if (FAILED(factory->GetSystemFontCollection(&collection))) return {};
  for (const wchar_t* name : ziliu::ui::detail::kHanFallbackFamilies) {
    UINT32 index = 0;
    BOOL found = FALSE;
    BOOL has = FALSE;
    ComPtr<IDWriteFontFamily> family;
    ComPtr<IDWriteFont> font;
    if (SUCCEEDED(collection->FindFamilyName(name, &index, &found)) && found &&
        SUCCEEDED(collection->GetFontFamily(index, &family)) &&
        SUCCEEDED(family->GetFirstMatchingFont(DWRITE_FONT_WEIGHT_NORMAL,
                                               DWRITE_FONT_STRETCH_NORMAL,
                                               DWRITE_FONT_STYLE_NORMAL, &font)) &&
        SUCCEEDED(font->HasCharacter(character, &has)) && has) {
      return name;
    }
  }
  return {};
}

std::wstring FromUtf8(const std::string& text) {
  std::wstring wide(text.size(), L'\0');
  wide.resize(static_cast<std::size_t>(
      MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(),
                          static_cast<int>(wide.size()))));
  return wide;
}

}  // namespace

int main(int argc, char** argv) {
  Expect(FindEmojiRuns(L"5.你好 π √ ① № ℃").empty(), "text and plain symbols");
  Expect(FindEmojiRuns(L"3.3\uFE0F\u20E3") == Runs{{2, 3}}, "a keycap takes its digit, not the label");
  Expect(FindEmojiRuns(L"1 \U0001F602") == Runs{{2, 2}}, "a face");
  Expect(FindEmojiRuns(L"\U0001F926\u200D\u2642\uFE0F!") == Runs{{0, 5}}, "a joined sequence");
  Expect(FindEmojiRuns(L"\U0001F44D\U0001F3FD\U0001F44D") == (Runs{{0, 4}, {4, 2}}), "a skin tone");
  Expect(FindEmojiRuns(L"\U0001F1EF\U0001F1F5\U0001F1F9\U0001F1FC") == (Runs{{0, 4}, {4, 4}}),
         "two flags");
  Expect(FindEmojiRuns(L"\u2611\uFE0F \u2611 \u2611\uFE0E") == Runs{{0, 2}}, "emoji style only");
  Expect(FindEmojiRuns(L"\u26F9\U0001F3FB") == Runs{{0, 3}}, "a skin tone on an older sign");
  Expect(FindEmojiRuns(L"\uFE0F\u20E3\u200D\xD83D").empty(), "stray parts");

  Expect(FindMathRuns(L"5.π", {}) == Runs{{2, 1}} && FindMathRuns(L"1 ⌈⌉", {}) == Runs{{2, 2}} &&
             FindMathRuns(L"5.−∞", {}) == Runs{{2, 2}},
         "mathematics without its label");
  Expect(FindMathRuns(L"派 kΩ μm ℃ № ①", {}).empty(), "units, marks and text");
  Expect(FindMathRuns(L"\u27A1\uFE0F \u2194\uFE0F", FindEmojiRuns(L"\u27A1\uFE0F \u2194\uFE0F")).empty(),
         "an arrow shown as an emoji");

  ComPtr<IDWriteFactory> factory;
  ComPtr<IDWriteTextFormat> format;
  if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(factory.GetAddressOf()))) ||
      FAILED(factory->CreateTextFormat(L"Microsoft YaHei UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 17,
                                       L"zh-CN", &format))) {
    std::cerr << "DirectWrite is unavailable\n";
    return EXIT_FAILURE;
  }
  for (const wchar_t* text : {L"3\uFE0F\u20E3", L"#\uFE0F\u20E3", L"\U0001F926\u200D\u2642\uFE0F"}) {
    const auto shown = Inspect(factory.Get(), format.Get(), text);
    Expect(!shown.missing && shown.glyphs == 1, "a sequence is one glyph");
  }
  for (const wchar_t* text : {L"5.√", L"5.π", L"5.ℝ", L"5.∮", L"5.⊗"}) {
    Expect(Inspect(factory.Get(), format.Get(), text).family == L"Cambria Math",
           "mathematics uses its own font");
  }
  format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  const float baseline = Inspect(factory.Get(), format.Get(), L"5.派").baseline;
  for (const wchar_t* text : {L"5.√", L"5.\U0001F602", L"5.3\uFE0F\u20E3"}) {
    const float shown = Inspect(factory.Get(), format.Get(), text).baseline;
    Expect(shown > baseline - 0.5F && shown < baseline + 0.5F, "the baseline stays where text has it");
  }
  using ziliu::ui::detail::HasRareHan;
  Expect(HasRareHan(L"㐂") && HasRareHan(L"5.\U00020BB7") && HasRareHan(L"\U00030EDE"), "rare characters");
  Expect(!HasRareHan(L"5.你好 π \U0001F602"), "ordinary text is not rare");
  // Segoe UI has no Chinese at all, so that every character needs the fallback.
  ComPtr<IDWriteTextFormat> latin;
  const auto fallback = ziliu::ui::detail::CreateHanFallback(factory.Get());
  Expect(fallback != nullptr, "the fallback is built");
  if (SUCCEEDED(factory->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                                          DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 17,
                                          L"zh-CN", &latin))) {
    ziliu::ui::detail::UseHanFallback(fallback.Get(), latin.Get());
    latin->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const float expected = Inspect(factory.Get(), latin.Get(), L"5.国").baseline;
    const std::pair<UINT32, const wchar_t*> samples[] = {
        {0x56FD, L"5.国"},          {0x3402, L"5.㐂"},          {0x20BB7, L"5.\U00020BB7"},
        {0x2A6D6, L"5.\U0002A6D6"}, {0x2B5AF, L"5.\U0002B5AF"}, {0x2CE93, L"5.\U0002CE93"},
        {0x2E9F5, L"5.\U0002E9F5"}, {0x2F81A, L"5.\U0002F81A"}};
    for (const auto& [character, text] : samples) {
      const std::wstring family = SansFamilyWith(factory.Get(), character);
      if (family.empty()) continue;  // Depends on the fonts installed.
      const auto shown = Inspect(factory.Get(), latin.Get(), text);
      // WenQuanYi Zen Hei, for the last one, reports its Chinese name.
      Expect(!shown.missing && (shown.family == family || character == 0x2F81A),
             "a sans-serif font shows the character");
      Expect(shown.baseline > expected - 0.5F && shown.baseline < expected + 0.5F,
             "a fallback font leaves the baseline alone");
    }
  }
  // The same where Windows' own font is the only one: the label then decides the
  // baseline, whichever fonts this machine has.
  const wchar_t* const only_yahei[] = {L"Microsoft YaHei UI"};
  const auto plain_fallback = ziliu::ui::detail::CreateHanFallback(factory.Get(), only_yahei, 1);
  ComPtr<IDWriteTextFormat> plain;
  Expect(plain_fallback != nullptr &&
             SUCCEEDED(factory->CreateTextFormat(
                 L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                 DWRITE_FONT_STRETCH_NORMAL, 17, L"zh-CN", &plain)),
         "a format with one fallback font");
  if (plain != nullptr) {
    ziliu::ui::detail::UseHanFallback(plain_fallback.Get(), plain.Get());
    plain->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    for (const auto& [ordinary, special] :
         {std::pair{L"5.国", L"5.㐂"}, {L"5.国", L"5.\U00020BB7"}, {L"5.国", L"5.√"},
          {L"5.国", L"5.\U0001F602"}, {L"国", L"㐂"}, {L"国", L"\U00020BB7"}}) {
      const float expected = Inspect(factory.Get(), plain.Get(), ordinary).baseline;
      const float shown = Inspect(factory.Get(), plain.Get(), special).baseline;
      Expect(shown > expected - 0.5F && shown < expected + 0.5F,
             "special characters stay level with ordinary neighbours");
    }
  }
  // GDI text: a font without the characters is noticed, one that has them is not.
  const HDC dc = CreateCompatibleDC(nullptr);
  for (const auto& [family, lacks] : {std::pair{L"Microsoft YaHei UI", false}, {L"Segoe UI", true}}) {
    const HFONT font = CreateFontW(-17, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                   DEFAULT_PITCH, family);
    const HGDIOBJ old = SelectObject(dc, font);
    Expect(ziliu::ui::detail::LacksHan(dc, L"1.国") == lacks, "a GDI font lacks a character");
    Expect(ziliu::ui::detail::LacksHan(dc, L"1.\U00020BB7"), "GDI leaves the planes alone");
    Expect(!ziliu::ui::detail::LacksHan(dc, L"abc"), "Latin text stays with GDI");
    SelectObject(dc, old);
    DeleteObject(font);
  }
  DeleteDC(dc);
  // Every symbol Ziliu itself offers has a glyph in the fonts of Windows.
  for (int index = 1; index < argc; ++index) {
    std::ifstream table(argv[index]);
    Expect(table.good(), std::string("cannot read ") + argv[index]);
    std::string line;
    while (std::getline(table, line)) {
      const auto tab = line.rfind('\t');
      if (line.empty() || line.front() == '#' || tab == std::string::npos) continue;
      if (Inspect(factory.Get(), format.Get(), FromUtf8(line.substr(tab + 1))).missing) {
        Expect(false, "no glyph: " + line);
      }
    }
  }
  if (failures != 0) return EXIT_FAILURE;
  std::cout << "symbol font tests passed\n";
  return EXIT_SUCCESS;
}
