// The real TextService in this process, driven through TSF against a small
// in-memory text store. The Broker is replaced at link time by an in-process
// SessionHost (PipeClient is defined below), so the test needs no registration,
// starts no process and never touches the user's settings, log or Broker.
#include "../src/tsf/src/commit_trail.h"
#include "../src/tsf/src/switch_key.h"

#include "ziliu/core/session_host.h"
#include "ziliu/core/settings.h"
#include "ziliu/ipc/pipe_client.h"
#include "ziliu/tsf/module_state.h"
#include "ziliu/tsf/text_service.h"

#include <windows.h>
#include <msctf.h>
#include <ctfutb.h>
#include <olectl.h>
#include <textstor.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace {

namespace core = ziliu::core;
namespace usage = ziliu::core::usage;
using Microsoft::WRL::ComPtr;

int failures = 0;
void Expect(bool condition, const std::string& message) {
  if (!condition) {
    std::cerr << "FAILED: " << message << '\n';
    ++failures;
  }
}

bool g_no_candidates = false;

class FakeEngine final : public core::Engine {
 public:
  void Reset() override { keys_.clear(); }
  bool ProcessLetter(wchar_t letter) override { keys_.push_back(letter); return true; }
  bool ProcessSeparator() override { return !keys_.empty(); }
  bool Backspace() override {
    if (keys_.empty()) return false;
    keys_.pop_back();
    return true;
  }
  bool PageUp() override { return true; }
  bool PageDown() override { return true; }
  void SetCandidatePageSize(std::size_t) override {}
  void SetCandidateWindowPageCount(std::size_t) override {}
  void SetTraditional(bool) override {}
  void SetChineseCandidatesOnly(bool) override {}
  core::SelectionResult Select(std::size_t index) override {
    if (keys_.empty() || index > 2 || g_no_candidates) return {};
    keys_.clear();
    const std::wstring words[] = {L"又想", L"邮箱", L"油箱"};
    return {true, words[index]};
  }
  [[nodiscard]] core::CompositionSnapshot Snapshot() const override {
    if (keys_.empty()) return {};
    if (g_no_candidates) return {keys_, {}, 0};
    return {keys_, {{L"又想", L"", 0}, {L"邮箱", L"", 0}, {L"油箱", L"", 0}}, 0};
  }

 private:
  std::wstring keys_;
};

std::unique_ptr<core::SessionHost> g_host;
std::vector<usage::Event> g_events;
std::vector<core::ipc::Request> g_reports;

void NewBroker() {
  g_events.clear();
  g_reports.clear();
  g_host = std::make_unique<core::SessionHost>([](bool) { return std::make_unique<FakeEngine>(); });
  g_host->SetUsageObserver([](usage::Event&& event) { g_events.push_back(std::move(event)); });
}

// A minimal single-field text store. `transitory` hides the text, like the
// stores TSF creates for IMM32 programs; `scope` declares an input scope.
class TextStore final : public ITextStoreACP, public ITfInputScope {
 public:
  explicit TextStore(HWND window) : window_(window) {}

  std::wstring text;
  LONG start = 0;
  LONG end = 0;
  bool transitory = false;
  bool refuse_read = false;
  InputScope scope = IS_DEFAULT;

  STDMETHODIMP QueryInterface(REFIID id, void** object) override {
    if (id == IID_IUnknown || id == IID_ITextStoreACP) {
      *object = static_cast<ITextStoreACP*>(this);
    } else if (id == IID_ITfInputScope) {
      *object = static_cast<ITfInputScope*>(this);
    } else {
      *object = nullptr;
      return E_NOINTERFACE;
    }
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override {
    const ULONG count = --references_;
    if (count == 0) delete this;
    return count;
  }

  STDMETHODIMP AdviseSink(REFIID, IUnknown* sink, DWORD) override {
    return sink->QueryInterface(IID_PPV_ARGS(sink_.ReleaseAndGetAddressOf()));
  }
  STDMETHODIMP UnadviseSink(IUnknown*) override { sink_.Reset(); return S_OK; }
  STDMETHODIMP RequestLock(DWORD flags, HRESULT* result) override {
    if (locked_ || (refuse_read && (flags & TS_LF_READWRITE) != TS_LF_READWRITE)) {
      *result = (flags & TS_LF_SYNC) != 0 ? TS_E_SYNCHRONOUS : E_FAIL;
      return S_OK;
    }
    locked_ = true;
    *result = sink_->OnLockGranted(flags & TS_LF_READWRITE);
    locked_ = false;
    return S_OK;
  }
  STDMETHODIMP GetStatus(TS_STATUS* status) override {
    status->dwDynamicFlags = 0;
    status->dwStaticFlags = TS_SS_NOHIDDENTEXT | (transitory ? TS_SS_TRANSITORY : 0U);
    return S_OK;
  }
  STDMETHODIMP QueryInsert(LONG first, LONG last, ULONG, LONG* out_first, LONG* out_last) override {
    *out_first = first;
    *out_last = last;
    return S_OK;
  }
  STDMETHODIMP GetSelection(ULONG, ULONG, TS_SELECTION_ACP* selection, ULONG* fetched) override {
    selection->acpStart = Hidden() ? 0 : start;
    selection->acpEnd = Hidden() ? 0 : end;
    selection->style.ase = TS_AE_END;
    selection->style.fInterimChar = FALSE;
    *fetched = 1;
    return S_OK;
  }
  STDMETHODIMP SetSelection(ULONG, const TS_SELECTION_ACP* selection) override {
    if (!transitory) {
      start = selection->acpStart;
      end = selection->acpEnd;
    }
    return S_OK;
  }
  STDMETHODIMP GetText(LONG first, LONG last, WCHAR* plain, ULONG capacity, ULONG* plain_count,
                       TS_RUNINFO* runs, ULONG run_capacity, ULONG* run_count,
                       LONG* next) override {
    const std::wstring visible = Hidden() ? std::wstring() : text;
    if (last < 0) last = static_cast<LONG>(visible.size());
    if (first < 0 || first > last || last > static_cast<LONG>(visible.size())) return TF_E_INVALIDPOS;
    ULONG count = static_cast<ULONG>(last - first);
    if (capacity != 0) count = std::min(count, capacity);
    if (capacity != 0) visible.copy(plain, count, static_cast<std::size_t>(first));
    *plain_count = capacity != 0 ? count : 0;
    *run_count = 0;
    if (run_capacity != 0 && count != 0) {
      runs[0] = {count, TS_RT_PLAIN};
      *run_count = 1;
    }
    *next = first + static_cast<LONG>(count);
    return S_OK;
  }
  STDMETHODIMP SetText(DWORD, LONG first, LONG last, const WCHAR* value, ULONG count,
                       TS_TEXTCHANGE* change) override {
    if (transitory) first = last = static_cast<LONG>(text.size());
    text.replace(static_cast<std::size_t>(first), static_cast<std::size_t>(last - first), value,
                 count);
    start = end = first + static_cast<LONG>(count);
    *change = {first, last, end};
    if (transitory) *change = {0, 0, 0};
    return S_OK;
  }
  STDMETHODIMP GetFormattedText(LONG, LONG, IDataObject**) override { return E_NOTIMPL; }
  STDMETHODIMP GetEmbedded(LONG, REFGUID, REFIID, IUnknown**) override { return E_NOTIMPL; }
  STDMETHODIMP QueryInsertEmbedded(const GUID*, const FORMATETC*, BOOL* insertable) override {
    *insertable = FALSE;
    return S_OK;
  }
  STDMETHODIMP InsertEmbedded(DWORD, LONG, LONG, IDataObject*, TS_TEXTCHANGE*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP InsertTextAtSelection(DWORD flags, const WCHAR* value, ULONG count, LONG* first,
                                     LONG* last, TS_TEXTCHANGE* change) override {
    const LONG from = Hidden() ? static_cast<LONG>(text.size()) : start;
    const LONG to = Hidden() ? from : end;
    if ((flags & TS_IAS_QUERYONLY) != 0) {
      *first = from;
      *last = to;
      return S_OK;
    }
    TS_TEXTCHANGE local{};
    const HRESULT result = SetText(0, from, to, value, count, &local);
    if (first != nullptr) *first = local.acpStart;
    if (last != nullptr) *last = local.acpNewEnd;
    if (change != nullptr) *change = local;
    return result;
  }
  STDMETHODIMP InsertEmbeddedAtSelection(DWORD, IDataObject*, LONG*, LONG*,
                                         TS_TEXTCHANGE*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP RequestSupportedAttrs(DWORD, ULONG count, const TS_ATTRID* ids) override {
    return Request(count, ids);
  }
  STDMETHODIMP RequestAttrsAtPosition(LONG, ULONG count, const TS_ATTRID* ids, DWORD) override {
    return Request(count, ids);
  }
  STDMETHODIMP RequestAttrsTransitioningAtPosition(LONG, ULONG, const TS_ATTRID*, DWORD) override {
    requested_ = false;
    return S_OK;
  }
  STDMETHODIMP FindNextAttrTransition(LONG, LONG, ULONG, const TS_ATTRID*, DWORD, LONG* next,
                                      BOOL* found, LONG* offset) override {
    *next = 0;
    *found = FALSE;
    *offset = 0;
    return S_OK;
  }
  STDMETHODIMP RetrieveRequestedAttrs(ULONG capacity, TS_ATTRVAL* values, ULONG* count) override {
    *count = 0;
    if (requested_ && capacity != 0) {
      values[0].idAttr = GUID_PROP_INPUTSCOPE;
      values[0].dwOverlapId = 0;
      VariantInit(&values[0].varValue);
      values[0].varValue.vt = VT_UNKNOWN;
      values[0].varValue.punkVal = static_cast<ITfInputScope*>(this);
      AddRef();
      *count = 1;
    }
    requested_ = false;
    return S_OK;
  }
  STDMETHODIMP GetEndACP(LONG* value) override {
    *value = Hidden() ? 0 : static_cast<LONG>(text.size());
    return S_OK;
  }
  STDMETHODIMP GetActiveView(TsViewCookie* cookie) override { *cookie = 1; return S_OK; }
  STDMETHODIMP GetACPFromPoint(TsViewCookie, const POINT*, DWORD, LONG*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP GetTextExt(TsViewCookie, LONG, LONG, RECT* rectangle, BOOL* clipped) override {
    *rectangle = {10, 10, 20, 30};
    *clipped = FALSE;
    return S_OK;
  }
  STDMETHODIMP GetScreenExt(TsViewCookie, RECT* rectangle) override {
    *rectangle = {0, 0, 400, 300};
    return S_OK;
  }
  STDMETHODIMP GetWnd(TsViewCookie, HWND* window) override { *window = window_; return S_OK; }

  STDMETHODIMP GetInputScopes(InputScope** scopes, UINT* count) override {
    *scopes = static_cast<InputScope*>(CoTaskMemAlloc(sizeof(InputScope)));
    if (*scopes == nullptr) return E_OUTOFMEMORY;
    **scopes = scope;
    *count = 1;
    return S_OK;
  }
  STDMETHODIMP GetPhrase(BSTR**, UINT*) override { return E_NOTIMPL; }
  STDMETHODIMP GetRegularExpression(BSTR*) override { return E_NOTIMPL; }
  STDMETHODIMP GetSRGS(BSTR*) override { return E_NOTIMPL; }
  STDMETHODIMP GetXML(BSTR*) override { return E_NOTIMPL; }

  // What the application does with a key or a mouse click, then tells TSF.
  void Replace(LONG first, LONG last, std::wstring_view value) {
    const TS_TEXTCHANGE change{first, last, first + static_cast<LONG>(value.size())};
    text.replace(static_cast<std::size_t>(first), static_cast<std::size_t>(last - first), value);
    start = end = change.acpNewEnd;
    if (!transitory) {
      sink_->OnTextChange(0, &change);
      sink_->OnSelectionChange();
    }
  }
  void Select(LONG first, LONG last) {
    start = first;
    end = last;
    if (!transitory) sink_->OnSelectionChange();
  }

 private:
  ~TextStore() = default;
  [[nodiscard]] bool Hidden() const { return transitory; }
  HRESULT Request(ULONG count, const TS_ATTRID* ids) {
    requested_ = std::any_of(ids, ids + count, [this](const TS_ATTRID& id) {
      return scope != IS_DEFAULT && IsEqualGUID(id, GUID_PROP_INPUTSCOPE);
    });
    return S_OK;
  }
  std::atomic<ULONG> references_{1};
  HWND window_;
  ComPtr<ITextStoreACPSink> sink_;
  bool locked_ = false;
  bool requested_ = false;
};

class Field final {
 public:
  Field(ITfThreadMgr* manager, TfClientId client, HWND window) {
    store.Attach(new TextStore(window));
    Check(manager->CreateDocumentMgr(document.GetAddressOf()), "document manager");
    Check(document->CreateContext(client, 0, static_cast<ITextStoreACP*>(store.Get()),
                                  context.GetAddressOf(), &cookie),
          "context");
    Check(document->Push(context.Get()), "push context");
    manager_ = manager;
  }
  ~Field() { static_cast<void>(document->Pop(TF_POPF_ALL)); }
  Field(const Field&) = delete;
  Field& operator=(const Field&) = delete;
  void Focus() { Check(manager_->SetFocus(document.Get()), "focus"); }
  static void Check(HRESULT result, const char* what) {
    if (FAILED(result)) {
      std::cerr << "TSF setup failed: " << what << " 0x" << std::hex
                << static_cast<unsigned long>(result) << '\n';
      std::exit(EXIT_FAILURE);
    }
  }
  ComPtr<TextStore> store;
  ComPtr<ITfDocumentMgr> document;
  ComPtr<ITfContext> context;
  TfEditCookie cookie = 0;

 private:
  ITfThreadMgr* manager_ = nullptr;
};

// The real thread manager, except that TSF accepts key sinks only from a
// registered text service (the test calls the sink itself) and that nothing is
// added to the user's language bar.
class ThreadManager final : public ITfThreadMgr, public ITfKeystrokeMgr {
 public:
  explicit ThreadManager(ITfThreadMgr* real) : real_(real) {}
  STDMETHODIMP QueryInterface(REFIID id, void** object) override {
    if (id == IID_IUnknown || id == IID_ITfThreadMgr) {
      *object = static_cast<ITfThreadMgr*>(this);
    } else if (id == IID_ITfKeystrokeMgr) {
      *object = static_cast<ITfKeystrokeMgr*>(this);
    } else if (id == __uuidof(ITfLangBarItemMgr)) {
      *object = nullptr;
      return E_NOINTERFACE;
    } else {
      return real_->QueryInterface(id, object);
    }
    AddRef();
    return S_OK;
  }
  STDMETHODIMP_(ULONG) AddRef() override { return ++references_; }
  STDMETHODIMP_(ULONG) Release() override { return --references_; }  // Owned by main().

  STDMETHODIMP Activate(TfClientId* id) override { return real_->Activate(id); }
  STDMETHODIMP Deactivate() override { return real_->Deactivate(); }
  STDMETHODIMP CreateDocumentMgr(ITfDocumentMgr** d) override { return real_->CreateDocumentMgr(d); }
  STDMETHODIMP EnumDocumentMgrs(IEnumTfDocumentMgrs** e) override {
    return real_->EnumDocumentMgrs(e);
  }
  STDMETHODIMP GetFocus(ITfDocumentMgr** d) override { return real_->GetFocus(d); }
  STDMETHODIMP SetFocus(ITfDocumentMgr* d) override { return real_->SetFocus(d); }
  STDMETHODIMP AssociateFocus(HWND w, ITfDocumentMgr* d, ITfDocumentMgr** p) override {
    return real_->AssociateFocus(w, d, p);
  }
  STDMETHODIMP IsThreadFocus(BOOL* f) override { return real_->IsThreadFocus(f); }
  STDMETHODIMP GetFunctionProvider(REFCLSID c, ITfFunctionProvider** p) override {
    return real_->GetFunctionProvider(c, p);
  }
  STDMETHODIMP EnumFunctionProviders(IEnumTfFunctionProviders** e) override {
    return real_->EnumFunctionProviders(e);
  }
  STDMETHODIMP GetGlobalCompartment(ITfCompartmentMgr** m) override {
    return real_->GetGlobalCompartment(m);
  }

  STDMETHODIMP AdviseKeyEventSink(TfClientId, ITfKeyEventSink*, BOOL) override { return S_OK; }
  STDMETHODIMP UnadviseKeyEventSink(TfClientId) override { return S_OK; }
  STDMETHODIMP GetForeground(CLSID*) override { return E_NOTIMPL; }
  STDMETHODIMP TestKeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP TestKeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP KeyDown(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP KeyUp(WPARAM, LPARAM, BOOL*) override { return E_NOTIMPL; }
  STDMETHODIMP GetPreservedKey(ITfContext*, const TF_PRESERVEDKEY*, GUID*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP IsPreservedKey(REFGUID, const TF_PRESERVEDKEY*, BOOL*) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP PreserveKey(TfClientId, REFGUID, const TF_PRESERVEDKEY*, const WCHAR*,
                           ULONG) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP UnpreserveKey(REFGUID, const TF_PRESERVEDKEY*) override { return E_NOTIMPL; }
  STDMETHODIMP SetPreservedKeyDescription(REFGUID, const WCHAR*, ULONG) override {
    return E_NOTIMPL;
  }
  STDMETHODIMP GetPreservedKeyDescription(REFGUID, BSTR*) override { return E_NOTIMPL; }
  STDMETHODIMP SimulatePreservedKey(ITfContext*, REFGUID, BOOL*) override { return E_NOTIMPL; }

 private:
  ITfThreadMgr* real_;
  std::atomic<ULONG> references_{1};
};

ziliu::tsf::TextService* g_service = nullptr;
bool g_mouse_clicked = false;

// Gives each key its own message time, as a real message loop does.
void NextMessage() {
  const LONG before = GetMessageTime();
  do {
    Sleep(5);
    PostThreadMessageW(GetCurrentThreadId(), WM_APP, 0, 0);
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      if (message.message != WM_APP) DispatchMessageW(&message);
    }
  } while (GetMessageTime() == before);
  // Someone may be typing on this computer: their Shift is not the test's.
  BYTE released[256]{};
  SetKeyboardState(released);
}

// Returns whether the input method ate the key; otherwise the field edits itself.
// tests: 1 as usual, 2 for a host that tests twice, 0 for one that only delivers.
// A host may also deliver a key the test declined.
bool g_always_deliver = false;
bool Press(Field& field, WPARAM key, int tests = 1) {
  NextMessage();
  BOOL eaten = FALSE;
  for (int i = 0; i < tests; ++i) {
    static_cast<void>(g_service->OnTestKeyDown(field.context.Get(), key, 1, &eaten));
  }
  if (eaten != FALSE || tests == 0 || g_always_deliver) {
    eaten = FALSE;
    static_cast<void>(g_service->OnKeyDown(field.context.Get(), key, 1, &eaten));
  }
  if (eaten == FALSE) {
    auto& store = *field.store.Get();
    if (key == VK_BACK && store.start != store.end) {
      store.Replace(store.start, store.end, L"");
    } else if (key == VK_BACK && store.start > 0) {
      store.Replace(store.start - 1, store.start, L"");
    } else if (key == VK_LEFT && store.start > 0) {
      store.Select(store.start - 1, store.start - 1);
    } else if (key == VK_SPACE) {
      store.Replace(store.start, store.end, L" ");
    } else if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9) {
      store.Replace(store.start, store.end,
                    std::wstring(1, static_cast<wchar_t>(key - VK_NUMPAD0 + L'0')));
    } else if (key >= L'0' && key <= L'9') {
      store.Replace(store.start, store.end, std::wstring(1, static_cast<wchar_t>(key)));
    }
  }
  BOOL ignored = FALSE;
  static_cast<void>(g_service->OnTestKeyUp(field.context.Get(), key, 1, &ignored));
  return eaten != FALSE;
}

void Type(Field& field, std::string_view letters) {
  for (const char c : letters) Press(field, static_cast<WPARAM>(c - 'a' + 'A'));
}

std::vector<usage::Event> Deletions() {
  std::vector<usage::Event> found;
  for (const auto& event : g_events) {
    if (event.kind == usage::EventKind::kDelete) found.push_back(event);
  }
  return found;
}

void LeaveField() { static_cast<void>(g_service->OnKillThreadFocus()); }

void TestTrail() {
  using ziliu::tsf::detail::CommitTrail;
  CommitTrail trail;
  trail.Append(L"你好");
  auto first = trail.OnBackspace(L"说你好");
  Expect(first && first->text == L"好" && first->verified, "matching document text is verified");
  Expect(!trail.OnBackspace(L"别处"), "other text is not a deletion of ours");
  const auto second = trail.OnBackspace(L"说你");
  Expect(second && second->text == L"你" && trail.empty(), "the caret may come back");

  trail.Append(L"你好");
  const auto blind = trail.OnBackspace(std::nullopt);
  Expect(blind && blind->text == L"好" && !blind->verified, "unreadable program: assumed");
  trail.OnOtherKey();
  Expect(!trail.OnBackspace(std::nullopt) && trail.empty(),
         "unreadable program: nothing is assumed after another key");

  trail.Append(std::wstring(L"a") + L"\xD83D\xDE00");
  const auto emoji = trail.OnBackspace(std::nullopt);
  Expect(emoji && emoji->text.size() == 2, "a surrogate pair is one character");
  trail.Clear();
  trail.Append(std::wstring(200, L'字'));
  int count = 0;
  while (trail.OnBackspace(std::nullopt)) ++count;
  Expect(count == static_cast<int>(CommitTrail::kLimit), "the trail is bounded");
}

void TestReadableField(Field& field) {
  NewBroker();
  field.Focus();
  auto& store = *field.store.Get();
  store.Replace(0, 0, L"原文");
  Type(field, "youxiang");
  Expect(Press(field, VK_SPACE) && store.text == L"原文又想", "first choice committed");
  Expect(!Press(field, VK_BACK, 2) && !Press(field, VK_BACK), "Backspace is left to the program");
  Expect(store.text == L"原文", "the program deleted the commit");
  Expect(!Press(field, VK_BACK) && store.text == L"原", "older text deleted too");
  auto deleted = Deletions();
  Expect(deleted.size() == 2, "two deletions: repeated tests counted once, older text never");
  if (deleted.size() == 2) {
    Expect(deleted[0].commit == L"想" && deleted[0].partial && deleted[0].verified &&
               deleted[1].commit == L"又" && !deleted[1].partial && deleted[1].verified &&
               deleted[0].commit_id == 1 && deleted[1].commit_id == 1,
           "deletions name the commit and the removed characters");
  }
  Type(field, "youxiang");
  Press(field, L'2');
  Expect(store.text == L"原邮箱", "retyped with another choice");
  const auto summary = usage::Aggregate(g_events, {60'000, 1});
  Expect(summary.corrections_observed == 1 && summary.corrections_inferred == 0 &&
             summary.commits_deleted == 1 && summary.words.size() == 1 &&
             summary.words[0].word == L"邮箱" && summary.words[0].corrections == 1,
         "delete and retype is one observed correction");
  for (const auto& event : g_events) {
    Expect(usage::EncodeEvent(event).find(usage::ToUtf8(L"原")) == std::string::npos &&
               usage::EncodeEvent(event).find(usage::ToUtf8(L"文")) == std::string::npos,
           "text that was already in the field never enters the log");
  }

  // A caret moved elsewhere, then back.
  const auto before = Deletions().size();
  Press(field, VK_LEFT);
  Press(field, VK_BACK);
  Expect(store.text == L"原箱", "deleted in the middle");
  Expect(Deletions().size() == before, "a deletion before the moved caret is not assumed");

  // Directly typed digits are not ours; the text behind them still is.
  store.Select(2, 2);
  Type(field, "youxiang");
  Press(field, VK_SPACE);
  Press(field, L'7');
  Press(field, VK_BACK);
  Expect(Deletions().size() == before, "a digit typed past the input method is not logged");
  Press(field, VK_BACK);
  Expect(Deletions().size() == before + 1, "then the commit is reached");

  // Deleting a selection is a different edit.
  Type(field, "youxiang");
  Press(field, VK_SPACE);
  const auto selected = Deletions().size();
  store.Select(store.end - 2, store.end);
  Press(field, VK_BACK);
  Press(field, VK_BACK);
  Expect(Deletions().size() == selected, "selection deletes are not logged");

  // Punctuation and raw letters committed past the engine.
  g_events.clear();
  Type(field, "ni");
  Press(field, VK_RETURN);
  Press(field, VK_OEM_PERIOD);
  Press(field, VK_BACK);
  Press(field, VK_BACK);
  std::string kinds;
  for (const auto& event : g_events) kinds += "SCATD"[static_cast<int>(event.kind)];
  Expect(kinds == "CTTDD", "raw letters, punctuation and their deletion: " + kinds);
  if (kinds == "CTTDD") {
    Expect(g_events[1].commit == L"ni" && g_events[1].origin == usage::TextOrigin::kRawText &&
               g_events[2].commit == L"。" && g_events[3].commit == L"。" &&
               g_events[3].origin == usage::TextOrigin::kPunctuation &&
               g_events[4].commit == L"i" && g_events[4].origin == usage::TextOrigin::kRawText,
           "each names its text and origin");
  }

  // A composition left pending when the focus goes away.
  g_events.clear();
  Type(field, "ni");
  LeaveField();
  Expect(g_events.size() == 1 && g_events[0].kind == usage::EventKind::kAbandon &&
             g_events[0].steps.size() == 2,
         "pending pinyin at focus loss is recorded");
  g_events.clear();
  Press(field, VK_BACK);
  Expect(g_events.empty() && g_reports.empty() == false, "no deletion is reported across focus loss");
}

// RichEdit in TSF mode (Notepad) never calls OnTestKeyDown.
void TestDeliveringHost(Field& field) {
  for (const int tests : {0, 1}) {
    NewBroker();
    g_always_deliver = tests == 1;
    field.Focus();
    auto& store = *field.store.Get();
    store.Replace(0, static_cast<LONG>(store.text.size()), L"");
    for (const char c : std::string("youxiang")) Press(field, WPARAM(c - 'a' + 'A'), tests);
    Press(field, VK_SPACE, tests);
    Press(field, VK_BACK, tests);
    Press(field, VK_BACK, tests);
    Press(field, VK_BACK, tests);
    const auto deleted = Deletions();
    Expect(store.text.empty() && deleted.size() == 2 && deleted[0].commit == L"想" &&
               deleted[1].commit == L"又" && deleted[1].verified,
           tests == 0 ? "a host that only delivers keys is observed"
                      : "a key both tested and delivered counts once");
    LeaveField();
  }
  g_always_deliver = false;
}

// Presses the Chinese/English switch key; `held_ms` passes before its release.
void ShiftDown(Field& field) {
  NextMessage();
  BOOL eaten = FALSE;
  static_cast<void>(g_service->OnTestKeyDown(field.context.Get(), VK_SHIFT, 1, &eaten));
  static_cast<void>(g_service->OnKeyDown(field.context.Get(), VK_SHIFT, 1, &eaten));
}
void ShiftUp(Field& field, DWORD held_ms = 0) {
  if (held_ms != 0) Sleep(held_ms);
  NextMessage();
  BOOL eaten = FALSE;
  static_cast<void>(g_service->OnTestKeyUp(field.context.Get(), VK_SHIFT, 1, &eaten));
  if (eaten != FALSE) {
    static_cast<void>(g_service->OnKeyUp(field.context.Get(), VK_SHIFT, 1, &eaten));
  }
}

// The 中/英 sign may wait a moment for the position of the caret.
bool ModeSignShown(DWORD wait_ms) {
  const auto started = GetTickCount64();
  for (;;) {
    NextMessage();
    // An installed Ziliu keeps such windows in other programs: look past them.
    HWND sign = nullptr;
    while ((sign = FindWindowExW(nullptr, sign, L"Ziliu.ModeIndicator.v1", nullptr)) != nullptr) {
      DWORD process = 0;
      GetWindowThreadProcessId(sign, &process);
      if (process == GetCurrentProcessId() && IsWindowVisible(sign)) return true;
    }
    if (GetTickCount64() - started >= wait_ms) return false;
  }
}
bool ModeSignGone() {
  const auto started = GetTickCount64();
  while (ModeSignShown(0)) {
    if (GetTickCount64() - started > 500) return false;
  }
  return true;
}

void TestModeSign(Field& field, ITfThreadMgr* manager, TfClientId client) {
  NewBroker();
  field.Focus();
  auto& store = *field.store.Get();
  store.Replace(0, static_cast<LONG>(store.text.size()), L"");
  ShiftDown(field);
  ShiftUp(field, 700);
  Expect(!ModeSignShown(200), "no sign when the switch key did not switch");
  ShiftDown(field);
  Expect(!ModeSignShown(0), "nor before it is released");
  ShiftUp(field);
  Expect(ModeSignShown(500), "a switch to English shows the sign");
  Expect(!Press(field, L'N'), "the next key still goes to the program");
  Expect(ModeSignGone(), "and sends the sign away");
  Type(field, "you");
  ShiftDown(field);
  ShiftUp(field);
  Expect(ModeSignShown(500), "so does a switch to Chinese");
  Expect(Press(field, L'N') && ModeSignGone(), "until pinyin is typed");
  // Leaving Chinese with pinyin pending commits it as before.
  store.Replace(0, static_cast<LONG>(store.text.size()), L"");
  ShiftDown(field);
  ShiftUp(field);
  Expect(store.text == L"n" && ModeSignShown(500), "pending letters are committed under the sign");
  LeaveField();
  Expect(ModeSignGone(), "the sign does not outlive the focus");
  field.Focus();
  ShiftDown(field);
  ShiftUp(field);
  Expect(ModeSignShown(500) && Press(field, VK_ESCAPE) == false && ModeSignGone(), "any key ends it");

  // Not a shortcut: another program changes the mode.
  ComPtr<ITfCompartmentMgr> compartments;
  ComPtr<ITfCompartment> open;
  Field::Check(manager->QueryInterface(IID_PPV_ARGS(compartments.GetAddressOf())), "compartments");
  Field::Check(compartments->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE,
                                            open.GetAddressOf()),
               "open/close compartment");
  VARIANT value{};
  value.vt = VT_I4;
  value.lVal = 0;
  Field::Check(open->SetValue(client, &value), "close keyboard");
  value.lVal = 1;
  Field::Check(open->SetValue(client, &value), "open keyboard");
  Expect(!ModeSignShown(200), "a change from elsewhere shows nothing");
  store.Replace(0, static_cast<LONG>(store.text.size()), L"");
  LeaveField();
}

void TestTyping(Field& field, ITfThreadMgr* manager, TfClientId client) {
  NewBroker();
  field.Focus();
  auto& store = *field.store.Get();
  const auto clear = [&] { store.Replace(0, static_cast<LONG>(store.text.size()), L""); };

  // Pinyin typed over a selection replaces it on commit, not before.
  store.Replace(0, 0, L"旧词尾巴");
  store.Select(0, 2);
  Type(field, "youxiang");
  Expect(store.start == 0 && store.end == 2, "typing pinyin leaves the selection alone");
  Press(field, VK_SPACE);
  Expect(store.text == L"又想尾巴", "the commit replaces the selected text");
  clear();

  // Digits that name no candidate stay out of the document.
  Type(field, "ni");
  Expect(Press(field, L'8') && Press(field, L'0') && Press(field, VK_NUMPAD9) && store.text.empty(),
         "digits without a candidate do not leak while composing");
  Expect(Press(field, VK_NUMPAD2) && store.text == L"邮箱", "the numeric keypad selects too");
  Expect(!Press(field, VK_NUMPAD5) && store.text == L"邮箱5", "and types digits otherwise");
  clear();

  // Pinyin without any candidate is committed as typed.
  g_no_candidates = true;
  Type(field, "vlog");
  Expect(Press(field, VK_SPACE) && store.text == L"vlog", "Space commits letters without candidates");
  Expect(!Press(field, VK_SPACE) && store.text == L"vlog ", "nothing is left composing");
  clear();
  Type(field, "vlog");
  Expect(Press(field, VK_OEM_PERIOD) && store.text == L"vlog。",
         "punctuation commits letters without candidates first");
  clear();
  g_no_candidates = false;

  // The switch key: a tap toggles, a long hold does not, and a release that went
  // to another window is forgotten.
  ShiftDown(field);
  ShiftUp(field, 700);
  Expect(Press(field, L'N'), "holding the switch key does not change the mode");
  Press(field, VK_ESCAPE);
  ShiftDown(field);
  g_mouse_clicked = true;  // Shift+click extends a selection.
  ShiftUp(field);
  Expect(Press(field, L'N'), "a click with the switch key held does not change the mode");
  Press(field, VK_ESCAPE);
  ShiftDown(field);
  ShiftUp(field);
  Expect(!Press(field, L'N'), "a tap switches to English");
  ShiftDown(field);
  ShiftUp(field);
  Expect(Press(field, L'N'), "and back");
  Press(field, VK_ESCAPE);
  ShiftDown(field);
  LeaveField();
  Press(field, VK_OEM_COMMA);
  Expect(store.text == L"，", "a switch key released elsewhere does not stay down");
  Type(field, "you");
  Expect(Press(field, L'2') && store.text == L"，邮箱", "digits select candidates again");
  clear();

  // Another program turns the keyboard off and on while pinyin is pending.
  ComPtr<ITfCompartmentMgr> compartments;
  ComPtr<ITfCompartment> open;
  Field::Check(manager->QueryInterface(IID_PPV_ARGS(compartments.GetAddressOf())), "compartments");
  Field::Check(compartments->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE,
                                            open.GetAddressOf()),
               "open/close compartment");
  Type(field, "shang");
  VARIANT value{};
  value.vt = VT_I4;
  value.lVal = 0;
  Field::Check(open->SetValue(client, &value), "close keyboard");
  value.lVal = 1;
  Field::Check(open->SetValue(client, &value), "open keyboard");
  Type(field, "ni");
  Press(field, VK_RETURN);
  Expect(store.text == L"ni", "pinyin from before the switch is gone");
  clear();
  LeaveField();
}

void TestUnreadableField(Field& field) {
  NewBroker();
  field.Focus();
  auto& store = *field.store.Get();
  store.transitory = true;
  Type(field, "youxiang");
  Press(field, VK_SPACE);
  Press(field, VK_BACK, 2);  // The host tests the same message twice.
  auto deleted = Deletions();
  Expect(store.text == L"又" && deleted.size() == 1 && deleted[0].commit == L"想" &&
             !deleted[0].verified,
         "a program that hides its text yields an unverified deletion");
  Press(field, VK_LEFT);
  Press(field, VK_BACK);
  Expect(Deletions().size() == 1, "and none once the caret may have moved");
  LeaveField();
}

void TestPrivacy(Field& private_field, Field& password_field, Field& refusing_field) {
  NewBroker();
  private_field.store->scope = IS_PRIVATE;
  private_field.Focus();
  Type(private_field, "youxiang");
  Expect(Press(private_field, VK_SPACE) && private_field.store->text == L"又想",
         "a private field still accepts input");
  Press(private_field, VK_OEM_PERIOD);
  Press(private_field, VK_BACK);
  Press(private_field, VK_BACK);
  Expect(g_events.empty() && g_reports.empty(), "a private field reports and logs nothing");
  LeaveField();

  password_field.store->scope = IS_PASSWORD;
  password_field.Focus();
  Expect(!Press(password_field, L'N') && !Press(password_field, VK_BACK),
         "a password field bypasses the input method");
  ShiftDown(password_field);
  ShiftUp(password_field);
  Expect(!ModeSignShown(200), "and shows no sign for the switch key");
  Expect(g_events.empty() && g_reports.empty(), "and reports nothing");
  LeaveField();

  // The field turns into a password field after a commit.
  refusing_field.Focus();
  Type(refusing_field, "youxiang");
  Press(refusing_field, VK_SPACE);
  refusing_field.store->scope = IS_PASSWORD;
  const auto reports = g_reports.size();
  Press(refusing_field, VK_BACK);
  Expect(g_reports.size() == reports, "a field that became secret reports nothing");
  refusing_field.store->scope = IS_DEFAULT;
  LeaveField();

  // A host that refuses a read lock while testing keys.
  Type(refusing_field, "youxiang");
  Press(refusing_field, VK_SPACE);
  refusing_field.store->refuse_read = true;
  const auto refused = g_reports.size();
  Press(refusing_field, VK_BACK);
  Expect(g_reports.size() == refused, "without a privacy check nothing is reported");
  refusing_field.store->refuse_read = false;
  LeaveField();
}

void WriteSettings(const std::filesystem::path& file, const core::Settings& settings) {
  // A distinct write time makes the running service reload the file.
  const auto previous = std::filesystem::exists(file)
                            ? std::filesystem::last_write_time(file)
                            : std::filesystem::file_time_type::min();
  std::ofstream(file, std::ios::binary | std::ios::trunc) << core::SerializeSettings(settings);
  if (previous != std::filesystem::file_time_type::min()) {
    std::filesystem::last_write_time(file, previous + std::chrono::seconds(2));
  }
}

void TestSwitches(Field& field, const std::filesystem::path& file) {
  core::Settings settings;
  settings.auto_pair_punctuation = false;
  const auto run = [&](const char* what) {
    NewBroker();
    WriteSettings(file, settings);
    field.Focus();
    Type(field, "youxiang");
    Press(field, VK_SPACE);
    Press(field, VK_OEM_PERIOD);
    Press(field, VK_BACK);
    Expect(g_reports.empty(), std::string(what) + ": nothing is reported");
    LeaveField();
  };
  settings.usage_log = false;
  run("log switched off");
  settings.usage_log = true;
  wchar_t path[MAX_PATH]{};
  GetModuleFileNameW(nullptr, path, MAX_PATH);
  settings.private_processes = {
      usage::ToUtf8(std::filesystem::path(path).filename().wstring())};
  run("private program");
  Expect(g_events.empty(), "private program: nothing is logged");
}

}  // namespace

// Link-time replacements for the DLL's module state and the pipe client.
namespace ziliu::tsf {
void AddModuleReference() noexcept {}
void ReleaseModuleReference() noexcept {}
long ModuleReferenceCount() noexcept { return 0; }
HINSTANCE ModuleInstance() noexcept { return GetModuleHandleW(nullptr); }
bool detail::MouseUsedSinceLastCall() { return std::exchange(g_mouse_clicked, false); }
}  // namespace ziliu::tsf

namespace ziliu::ipc {
PipeClient::PipeClient(std::wstring pipe_name, std::uint32_t timeout_milliseconds)
    : pipe_name_(std::move(pipe_name)), timeout_milliseconds_(timeout_milliseconds) {}
bool PipeClient::IsServerAvailable() const noexcept { return g_host != nullptr; }
std::optional<core::ipc::Response> PipeClient::Exchange(const core::ipc::Request& request) const {
  // Through the real wire format in both directions.
  std::vector<std::byte> bytes;
  core::ipc::Request decoded;
  if (!g_host || !core::ipc::EncodeRequest(request, &bytes) ||
      !core::ipc::DecodeRequest(bytes, &decoded)) {
    return std::nullopt;
  }
  if (decoded.command == core::ipc::Command::kReportEdit) g_reports.push_back(decoded);
  core::ipc::Response response;
  if (!core::ipc::EncodeResponse(g_host->Handle(decoded), &bytes) ||
      !core::ipc::DecodeResponse(bytes, &response)) {
    return std::nullopt;
  }
  return response;
}
}  // namespace ziliu::ipc

int main(int argc, char** argv) {
  if (argc != 2) {
    std::cerr << "usage: ziliu_tsf_typing_trace_tests <disposable-directory>\n";
    return 2;
  }
  TestTrail();

  // Settings come from a disposable profile. No ZiliuBroker.exe lies beside
  // this executable, so the service has nothing to launch.
  const std::filesystem::path root =
      std::filesystem::path(argv[1]) / std::to_string(GetCurrentProcessId());
  std::filesystem::create_directories(root / "Ziliu");
  SetEnvironmentVariableW(L"LOCALAPPDATA", root.c_str());
  wchar_t executable[MAX_PATH]{};
  GetModuleFileNameW(nullptr, executable, MAX_PATH);
  if (std::filesystem::exists(std::filesystem::path(executable).parent_path() /
                              L"ZiliuBroker.exe")) {
    std::cerr << "refusing to run beside ZiliuBroker.exe\n";
    return 2;
  }
  core::Settings settings;
  settings.auto_pair_punctuation = false;
  WriteSettings(root / "Ziliu" / "settings.ini", settings);

  if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return EXIT_FAILURE;
  {
    ComPtr<ITfThreadMgr> manager;
    Field::Check(CoCreateInstance(CLSID_TF_ThreadMgr, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(manager.GetAddressOf())),
                 "thread manager");
    ComPtr<ITfThreadMgrEx> manager_ex;
    Field::Check(manager.As(&manager_ex), "thread manager ex");
    TfClientId client = TF_CLIENTID_NULL;
    // Do not load the user's own input methods into this process.
    Field::Check(manager_ex->ActivateEx(&client, TF_TMAE_NOACTIVATETIP), "activate");
    const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr,
                                        GetModuleHandleW(nullptr), nullptr);
    NewBroker();
    ThreadManager service_manager(manager.Get());
    ComPtr<ziliu::tsf::TextService> service;
    service.Attach(new ziliu::tsf::TextService());
    g_service = service.Get();
    Field::Check(service->ActivateEx(&service_manager, client, 0), "text service");
    {
      Field readable(manager.Get(), client, window);
      Field delivering(manager.Get(), client, window);
      Field unreadable(manager.Get(), client, window);
      Field private_field(manager.Get(), client, window);
      Field password(manager.Get(), client, window);
      Field refusing(manager.Get(), client, window);
      Field switched(manager.Get(), client, window);
      Field typing(manager.Get(), client, window);
      TestReadableField(readable);
      TestDeliveringHost(delivering);
      TestUnreadableField(unreadable);
      TestTyping(typing, manager.Get(), client);
      TestModeSign(typing, manager.Get(), client);
      TestPrivacy(private_field, password, refusing);
      TestSwitches(switched, root / "Ziliu" / "settings.ini");
    }
    static_cast<void>(service->Deactivate());
    g_service = nullptr;
    service.Reset();
    static_cast<void>(manager->Deactivate());
    DestroyWindow(window);
  }
  CoUninitialize();
  std::error_code error;
  std::filesystem::remove_all(root, error);
  if (failures != 0) {
    std::cerr << failures << " typing trace test(s) failed\n";
    return EXIT_FAILURE;
  }
  std::cout << "typing trace tests passed\n";
  return EXIT_SUCCESS;
}
