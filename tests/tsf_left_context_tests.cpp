#include "../src/tsf/src/left_context.h"

#include <cstdlib>
#include <iostream>
#include <string>
#include <string_view>

namespace {
void Expect(bool condition, std::string_view message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    std::exit(EXIT_FAILURE);
  }
}
}  // namespace

int main() {
  using ziliu::tsf::detail::TrimLeftContext;
  Expect(TrimLeftContext(L"", 64).empty(), "empty prefix stays empty");
  Expect(TrimLeftContext(L"汽车", 64) == L"汽车", "short prefix is kept");
  Expect(TrimLeftContext(L"abcdef", 3) == L"def", "only the text nearest the caret is kept");

  std::wstring pair_at_cut = L"x";
  pair_at_cut.push_back(static_cast<wchar_t>(0xD83D));
  pair_at_cut.push_back(static_cast<wchar_t>(0xDE00));
  pair_at_cut += L"ab";
  Expect(TrimLeftContext(pair_at_cut, 3) == L"ab",
         "a surrogate pair split by the bound is dropped, not half-sent");
  std::wstring whole_pair = pair_at_cut.substr(1);
  Expect(TrimLeftContext(whole_pair, 4) == whole_pair, "complete surrogate pairs survive");

  std::wstring trailing_high = L"ab";
  trailing_high.push_back(static_cast<wchar_t>(0xD83D));
  Expect(TrimLeftContext(trailing_high, 64) == L"ab", "an unpaired trailing high surrogate is dropped");

  std::wstring with_nul = L"old";
  with_nul.push_back(L'\0');
  with_nul += L"new";
  Expect(TrimLeftContext(with_nul, 64) == L"new", "text before an embedded NUL is discarded");

  Expect(ziliu::tsf::detail::ReadLeftContext(nullptr, 0, 64).empty(),
         "a missing context yields no left context");
  return EXIT_SUCCESS;
}
