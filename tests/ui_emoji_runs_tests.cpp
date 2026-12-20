// Emoji sequences are found whole, and drawn without a missing glyph.
#include "../src/ui/src/emoji_runs.h"

#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace {

using Microsoft::WRL::ComPtr;
using ziliu::ui::detail::FindEmojiRuns;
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
  STDMETHODIMP DrawGlyphRun(void*, FLOAT, FLOAT, DWRITE_MEASURING_MODE, const DWRITE_GLYPH_RUN* run,
                            const DWRITE_GLYPH_RUN_DESCRIPTION*, IUnknown*) override {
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
  ziliu::ui::detail::UseEmojiFont(layout.Get(), text);
  layout->Draw(nullptr, &inspector, 0, 0);
  return inspector;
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
  std::cout << "emoji run tests passed\n";
  return EXIT_SUCCESS;
}
