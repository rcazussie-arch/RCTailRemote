// The viewer window: the host's web page in WebView2, plus the system shortcuts that a
// browser window never sees because Windows acts on them first.
#include "PanelState.h"
#include "Tailnet.h"
#include "ViewerBridge.h"
#include "ViewerKeys.h"
#include "WinFs.h"
#include <WebView2.h>
#include <atomic>
#include <functional>
#include <shellapi.h>
#include <shlobj.h>
#include <type_traits>

namespace {
constexpr wchar_t kViewerClass[] = L"RCTailRemote.Viewer";
constexpr UINT kStartFailed = WM_APP + 1;
constexpr UINT kReleaseKeyboard = WM_APP + 2;
// System menu commands: multiples of 16 below 0xF000.
constexpr UINT kMenuCapture = 0x1010, kMenuReload = 0x1020, kMenuBrowser = 0x1030;

template <class T> class Com {
  public:
    Com() = default;
    Com(const Com &) = delete;
    Com &operator=(const Com &) = delete;
    ~Com() { reset(); }
    void reset(T *p = nullptr) {
        if (p) p->AddRef();
        if (p_) p_->Release();
        p_ = p;
    }
    T *get() const { return p_; }
    T *operator->() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    T **put() {
        reset();
        return &p_;
    }

  private:
    T *p_ = nullptr;
};

template <class Interface, class... Args> class Callback final : public Interface {
  public:
    explicit Callback(std::function<void(Args...)> fn) : fn_(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(Interface)) {
            *out = static_cast<Interface *>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE Invoke(Args... args) override {
        fn_(args...);
        return S_OK;
    }

  private:
    std::atomic<ULONG> refs_{1};
    std::function<void(Args...)> fn_;
};

// Owns the reference that `new` starts with; WebView2 keeps its own.
template <class Interface, class... Args, class Use>
HRESULT withCallback(std::type_identity_t<std::function<void(Args...)>> fn, Use use) {
    auto *cb = new Callback<Interface, Args...>(std::move(fn));
    const HRESULT hr = use(cb);
    cb->Release();
    return hr;
}

std::wstring takeString(PWSTR raw) {
    std::wstring s = raw ? raw : L"";
    CoTaskMemFree(raw);
    return s;
}

struct Viewer {
    HWND window = nullptr;
    HHOOK hook = nullptr;
    std::wstring url, origin;
    bool ko = false;
    bool remoteShown = false;
    bool capture = true;
    bool fullscreen = false;
    WINDOWPLACEMENT before{sizeof(WINDOWPLACEMENT)};
    viewer::KeyRouter keys;
    Com<ICoreWebView2Controller> controller;
    Com<ICoreWebView2> web;

    bool armed() const {
        return capture && remoteShown && web && GetForegroundWindow() == window && !IsIconic(window);
    }
    void post(const std::wstring &json) {
        if (web) web->PostWebMessageAsJson(json.c_str());
    }
    void letGo() {
        keys.reset();
        post(L"{\"type\":\"release\"}");
    }
    void resize() {
        if (!controller) return;
        RECT r{};
        GetClientRect(window, &r);
        controller->put_Bounds(r);
    }
    void focus() {
        if (controller) controller->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
    }
    void setFullscreen(bool on);
    void startFailed() { PostMessageW(window, kStartFailed, 0, 0); }
    void start();
    void attach();
};

Viewer *self = nullptr;

void openExternally(const std::wstring &url) {
    // Web addresses only: the page must not start other apps through their URL schemes.
    if (url.rfind(L"https://", 0) == 0 || url.rfind(L"http://", 0) == 0) panel_ui::openUrl(url);
}

LRESULT CALLBACK keyboardHook(int code, WPARAM message, LPARAM data) {
    if (code != HC_ACTION || !self) return CallNextHookEx(nullptr, code, message, data);
    const auto &k = *reinterpret_cast<const KBDLLHOOKSTRUCT *>(data);
    const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
    // Hangul and Hanja share scan codes with the right Alt and Ctrl keys; the IME needs them.
    if (k.vkCode == VK_HANGUL || k.vkCode == VK_HANJA || k.vkCode == VK_PACKET)
        return CallNextHookEx(nullptr, code, message, data);
    DWORD scan = k.scanCode;
    bool extended = (k.flags & LLKHF_EXTENDED) != 0;
    if (!scan) { // sent by a program that names only the virtual key
        const UINT mapped = MapVirtualKeyW(k.vkCode, MAPVK_VK_TO_VSC_EX);
        scan = mapped & 0xFF;
        extended = extended || (mapped & 0xFF00) != 0;
    }
    if (!scan || scan > 0xFF) return CallNextHookEx(nullptr, code, message, data);

    auto pressed = [](int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; };
    const uint8_t mods = uint8_t((pressed(VK_SHIFT) ? viewer::kShift : 0) | (pressed(VK_CONTROL) ? viewer::kCtrl : 0) |
                                 (pressed(VK_MENU) ? viewer::kAlt : 0));
    const auto out = self->keys.route(uint16_t(scan | (extended ? viewer::kExt : 0)), down, mods, self->armed());
    switch (out.action) {
    case viewer::KeyAction::Pass:
        return CallNextHookEx(nullptr, code, message, data);
    case viewer::KeyAction::Swallow:
        return 1;
    case viewer::KeyAction::Release:
        PostMessageW(self->window, kReleaseKeyboard, 0, 0);
        return 1;
    case viewer::KeyAction::Forward:
        break;
    }
    std::wstring json = L"{\"type\":\"key\",\"code\":\"";
    for (const char *c = out.code; *c; ++c) json.push_back(wchar_t(*c));
    json += L"\",\"down\":";
    json += down ? L"true" : L"false";
    json += L",\"repeat\":";
    json += out.repeat ? L"true" : L"false";
    json += L",\"mods\":" + std::to_wstring(int(out.mods)) + L"}";
    self->post(json);
    return 1;
}

void Viewer::setFullscreen(bool on) {
    if (on == fullscreen) return;
    fullscreen = on;
    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    if (on) {
        GetWindowPlacement(window, &before);
        MONITORINFO mi{sizeof mi};
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &mi);
        const RECT &r = mi.rcMonitor;
        SetWindowLongPtrW(window, GWL_STYLE, style & ~LONG_PTR(WS_OVERLAPPEDWINDOW));
        SetWindowPos(window, HWND_TOP, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        SetWindowLongPtrW(window, GWL_STYLE, style | WS_OVERLAPPEDWINDOW);
        SetWindowPlacement(window, &before);
        SetWindowPos(window, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
    resize();
}

void Viewer::attach() {
    EventRegistrationToken token{};
    Com<ICoreWebView2Settings> settings;
    if (SUCCEEDED(web->get_Settings(settings.put())) && settings) {
        settings->put_AreDevToolsEnabled(FALSE);
        settings->put_IsStatusBarEnabled(FALSE);
        settings->put_AreDefaultContextMenusEnabled(FALSE);
        Com<ICoreWebView2Settings3> keysSetting;
        // Ctrl+F, F5 and the like belong to the remote screen.
        if (SUCCEEDED(settings->QueryInterface(__uuidof(ICoreWebView2Settings3),
                                               reinterpret_cast<void **>(keysSetting.put()))))
            keysSetting->put_AreBrowserAcceleratorKeysEnabled(FALSE);
    }

    withCallback<ICoreWebView2WebMessageReceivedEventHandler, ICoreWebView2 *,
                 ICoreWebView2WebMessageReceivedEventArgs *>(
        [this](ICoreWebView2 *, ICoreWebView2WebMessageReceivedEventArgs *args) {
            PWSTR raw = nullptr;
            if (FAILED(args->get_Source(&raw)) || viewer::originOf(takeString(raw)) != origin) return;
            raw = nullptr;
            if (FAILED(args->TryGetWebMessageAsString(&raw))) return;
            const std::wstring text = takeString(raw);
            if (text != L"remote:1" && text != L"remote:0") return;
            const bool shown = text == L"remote:1";
            if (remoteShown && !shown) letGo();
            remoteShown = shown;
        },
        [&](auto *cb) { return web->add_WebMessageReceived(cb, &token); });

    withCallback<ICoreWebView2NavigationStartingEventHandler, ICoreWebView2 *,
                 ICoreWebView2NavigationStartingEventArgs *>(
        [this](ICoreWebView2 *, ICoreWebView2NavigationStartingEventArgs *args) {
            PWSTR raw = nullptr;
            const std::wstring to = SUCCEEDED(args->get_Uri(&raw)) ? takeString(raw) : L"";
            if (viewer::originOf(to) != origin) { // this window shows one host only
                args->put_Cancel(TRUE);
                openExternally(to);
                return;
            }
            keys.reset();
            remoteShown = false;
        },
        [&](auto *cb) { return web->add_NavigationStarting(cb, &token); });

    withCallback<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2 *,
                 ICoreWebView2NewWindowRequestedEventArgs *>(
        [](ICoreWebView2 *, ICoreWebView2NewWindowRequestedEventArgs *args) {
            PWSTR raw = nullptr;
            args->put_Handled(TRUE);
            if (SUCCEEDED(args->get_Uri(&raw))) openExternally(takeString(raw));
        },
        [&](auto *cb) { return web->add_NewWindowRequested(cb, &token); });

    withCallback<ICoreWebView2DocumentTitleChangedEventHandler, ICoreWebView2 *, IUnknown *>(
        [this](ICoreWebView2 *, IUnknown *) {
            PWSTR raw = nullptr;
            if (SUCCEEDED(web->get_DocumentTitle(&raw))) SetWindowTextW(window, takeString(raw).c_str());
        },
        [&](auto *cb) { return web->add_DocumentTitleChanged(cb, &token); });

    withCallback<ICoreWebView2ContainsFullScreenElementChangedEventHandler, ICoreWebView2 *, IUnknown *>(
        [this](ICoreWebView2 *, IUnknown *) {
            BOOL on = FALSE;
            if (SUCCEEDED(web->get_ContainsFullScreenElement(&on))) setFullscreen(on != FALSE);
        },
        [&](auto *cb) { return web->add_ContainsFullScreenElementChanged(cb, &token); });

    withCallback<ICoreWebView2ProcessFailedEventHandler, ICoreWebView2 *, ICoreWebView2ProcessFailedEventArgs *>(
        [this](ICoreWebView2 *, ICoreWebView2ProcessFailedEventArgs *args) {
            COREWEBVIEW2_PROCESS_FAILED_KIND kind{};
            args->get_ProcessFailedKind(&kind);
            keys.reset();
            remoteShown = false;
            if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED) startFailed();
            else if (kind == COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) web->Reload();
        },
        [&](auto *cb) { return web->add_ProcessFailed(cb, &token); });

    const HRESULT hr = withCallback<ICoreWebView2AddScriptToExecuteOnDocumentCreatedCompletedHandler, HRESULT, PCWSTR>(
        [this](HRESULT, PCWSTR) {
            // Without the script the page still works, only without the extra shortcuts.
            if (web && FAILED(web->Navigate(url.c_str()))) startFailed();
        },
        [&](auto *cb) { return web->AddScriptToExecuteOnDocumentCreated(viewer::kBridgeScript, cb); });
    if (FAILED(hr)) startFailed();
}

void Viewer::start() {
    std::wstring data;
    PWSTR local = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)) && local)
        data = tv::fs::join(tv::fs::join(local, L"CokacRemote"), L"WebView2");
    CoTaskMemFree(local);

    const HRESULT hr =
        withCallback<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment *>(
            [this](HRESULT result, ICoreWebView2Environment *env) {
                if (FAILED(result) || !env) return startFailed();
                const HRESULT made = withCallback<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT,
                                                  ICoreWebView2Controller *>(
                    [this](HRESULT created, ICoreWebView2Controller *c) {
                        if (FAILED(created) || !c) return startFailed();
                        controller.reset(c);
                        if (FAILED(controller->get_CoreWebView2(web.put())) || !web) return startFailed();
                        resize();
                        attach();
                        focus();
                    },
                    [&](auto *cb) { return env->CreateCoreWebView2Controller(window, cb); });
                if (FAILED(made)) startFailed();
            },
            [&](auto *cb) {
                return CreateCoreWebView2EnvironmentWithOptions(nullptr, data.empty() ? nullptr : data.c_str(), nullptr,
                                                                cb);
            });
    if (FAILED(hr)) startFailed(); // the WebView2 runtime is missing
}

LRESULT CALLBACK viewerProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    Viewer *v = self;
    if (!v) return DefWindowProcW(w, msg, wp, lp);
    switch (msg) {
    case WM_SIZE:
        if (v->controller) v->controller->put_IsVisible(wp != SIZE_MINIMIZED);
        if (wp != SIZE_MINIMIZED) v->resize();
        return 0;
    case WM_MOVE:
        if (v->controller) v->controller->NotifyParentWindowPositionChanged();
        break;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) v->letGo();
        break; // DefWindowProc moves the focus here, which WM_SETFOCUS passes on
    case WM_SETFOCUS:
        v->focus();
        return 0;
    case WM_DPICHANGED: {
        const RECT &r = *reinterpret_cast<const RECT *>(lp);
        if (!v->fullscreen)
            SetWindowPos(w, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_SYSCOMMAND:
        switch (wp & 0xFFF0) {
        case kMenuCapture:
            v->capture = !v->capture;
            if (!v->capture) v->letGo();
            CheckMenuItem(GetSystemMenu(w, FALSE), kMenuCapture, v->capture ? MF_CHECKED : MF_UNCHECKED);
            return 0;
        case kMenuReload:
            if (v->web) v->web->Reload();
            return 0;
        case kMenuBrowser:
            if (panel_ui::openUrl(v->url, true)) DestroyWindow(w);
            return 0;
        }
        break;
    case kReleaseKeyboard:
        v->letGo();
        ShowWindow(w, SW_MINIMIZE);
        return 0;
    case kStartFailed:
        // Connect the way earlier versions did.
        if (!panel_ui::openUrl(v->url, true))
            MessageBoxW(w, tv::i18n::tr(tv::resolvedLanguage(), tv::i18n::Key::ErrOpenBrowser).c_str(),
                        L"RCTailRemote", MB_ICONWARNING);
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        if (v->hook) UnhookWindowsHookEx(v->hook);
        v->hook = nullptr;
        if (v->controller) v->controller->Close();
        v->web.reset();
        v->controller.reset();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
}
} // namespace

namespace tv {
int runViewer(HINSTANCE instance, const std::wstring &url, int show) {
    Viewer v;
    v.url = url;
    v.origin = viewer::originOf(url);
    if (v.origin.empty()) return 1;
    v.ko = resolvedLanguage().rfind("ko", 0) == 0;
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 1;
    self = &v;

    WNDCLASSW wc{};
    wc.lpfnWndProc = viewerProc;
    wc.hInstance = instance;
    wc.lpszClassName = kViewerClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassW(&wc);

    POINT cursor{};
    GetCursorPos(&cursor);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY), &mi);
    const int workW = mi.rcWork.right - mi.rcWork.left, workH = mi.rcWork.bottom - mi.rcWork.top;
    v.window = CreateWindowExW(0, kViewerClass, L"RCTailRemote", WS_OVERLAPPEDWINDOW, mi.rcWork.left + workW / 10,
                               mi.rcWork.top + workH / 10, workW * 8 / 10, workH * 8 / 10, nullptr, nullptr, instance,
                               nullptr);
    if (!v.window) {
        self = nullptr;
        CoUninitialize();
        return 1;
    }
    HMENU menu = GetSystemMenu(v.window, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | MF_CHECKED, kMenuCapture,
                v.ko ? L"시스템 단축키를 원격으로 보내기" : L"Send system shortcuts to the remote computer");
    AppendMenuW(menu, MF_STRING, kMenuReload, v.ko ? L"새로 고침" : L"Reload");
    AppendMenuW(menu, MF_STRING, kMenuBrowser, v.ko ? L"브라우저로 열기" : L"Open in browser");

    v.hook = SetWindowsHookExW(WH_KEYBOARD_LL, keyboardHook, instance, 0);
    ShowWindow(v.window, show);
    SetForegroundWindow(v.window);
    v.start();
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    self = nullptr;
    CoUninitialize();
    return 0;
}
} // namespace tv
