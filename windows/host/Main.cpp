#include "LegacyInstall.h"
#include "AccessLog.h"
#include "media/TimerResolution.h"
#include "media/WgcTrayBridge.h"
#include "cli/Cli.h"
#include "Firewall.h"
#include "Host.h"
#include "I18n.h"
#include "Json.h"
#include "ServerControl.h"
#include "Service.h"
#include "SettingsStore.h"
#include "Tailnet.h"
#include "transfer/Transfer.h"
#include "updater/Updater.h"
#include "VirtualDisplay.h"
#include "WinFs.h"
#include <windows.h>
#include "HttpClient.h"
#include <objbase.h>
#include <shellapi.h>
#include <roapi.h>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace tv {
int runPanel(HINSTANCE instance, std::wstring_view cmdLine, int show);
int runViewer(HINSTANCE instance, const std::wstring& url, int show);
}
namespace installer {
int runInstaller(HINSTANCE instance, int show);
}

namespace {
std::atomic_bool quitting = false;
HANDLE stopEvent = nullptr;
NOTIFYICONDATAW icon{sizeof(icon)};
constexpr UINT tray = WM_APP + 1;
constexpr UINT msgStartupWarning = WM_APP + 2;
static_assert(tv::kTrayServerSwitchMsg == WM_APP + 3);
constexpr UINT msgHostExited = WM_APP + 4;
constexpr UINT msgServerSwitchDone = WM_APP + 5;
UINT taskbarCreatedMsg = 0;

// The server when it runs inside this tray (normal mode); null in service mode.
tv::UserHost* userHost = nullptr;
bool hostStartedBySwitch = false;
bool serverSwitchBusy = false;
int trayResult = 0;

std::mutex startupWarningMutex;
std::wstring startupWarningText;

bool isServiceHostRunning() {
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"Global\\CokacRemote.Host");
    if (m) {
        CloseHandle(m);
        return true;
    }
    return GetLastError() == ERROR_ACCESS_DENIED;
}

void waitForServiceHost(DWORD timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (!quitting && !isServiceHostRunning() && GetTickCount64() < deadline) {
        Sleep(100);
    }
}

void panel(const wchar_t* params = nullptr);

void showServiceLog(HWND owner, bool ko) {
    std::string text;
    if (!tv::AccessLog::readServiceLog(200, text)) {
        MessageBoxW(owner, ko ? L"서비스 접속 기록을 읽을 수 없습니다." : L"Cannot read service log.",
                    L"RCTailRemote", MB_ICONWARNING);
        return;
    }
    if (text.empty()) text = ko ? "접속 기록이 없습니다." : "No access log entries yet.";
    std::wstring lines;
    for (wchar_t c : tv::i18n::toWide(text)) {
        if (c == L'\n') lines += L'\r';
        lines += c;
    }
    // View a snapshot in memory without leaving a second copy on disk.
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW wc{};
    wc.hInstance = instance;
    wc.lpszClassName = L"CokacRemoteServiceLog";
    wc.lpfnWndProc = [](HWND w, UINT msg, WPARAM wp, LPARAM lp) -> LRESULT {
        if (msg == WM_SIZE) {
            MoveWindow(GetDlgItem(w, 1), 0, 0, LOWORD(lp), HIWORD(lp), TRUE);
            return 0;
        }
        return DefWindowProcW(w, msg, wp, lp);
    };
    RegisterClassW(&wc);
    HWND frame = CreateWindowW(wc.lpszClassName, ko ? L"서비스 접속 기록 (최근 200개)" : L"Service access log (last 200)",
                               WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 920, 520, nullptr, nullptr, instance, nullptr);
    if (!frame) return;
    HWND edit = CreateWindowW(L"EDIT", lines.c_str(), WS_CHILD | WS_VISIBLE | ES_READONLY | ES_MULTILINE |
                              WS_VSCROLL | WS_HSCROLL | ES_AUTOHSCROLL, 0, 0, 0, 0, frame, (HMENU)1, instance, nullptr);
    if (!edit) { DestroyWindow(frame); return; }
    SendMessageW(edit, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);
    RECT rect{};
    GetClientRect(frame, &rect);
    MoveWindow(edit, 0, 0, rect.right, rect.bottom, TRUE);
    ShowWindow(frame, SW_SHOWNORMAL);
    SendMessageW(edit, WM_VSCROLL, SB_BOTTOM, 0);
}

void closeExistingTrayAndWait(DWORD timeoutMs) {
    HWND existing = FindWindowW(L"CokacRemoteHost", nullptr);
    if (!existing) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(existing, &pid);
    HANDLE proc = (pid && pid != GetCurrentProcessId()) ? OpenProcess(SYNCHRONIZE, FALSE, pid) : nullptr;
    PostMessageW(existing, WM_CLOSE, 0, 0);
    if (proc) {
        WaitForSingleObject(proc, timeoutMs);
        CloseHandle(proc);
    } else {
        const ULONGLONG deadline = GetTickCount64() + timeoutMs;
        while (IsWindow(existing) && GetTickCount64() < deadline) Sleep(50);
    }
}

HANDLE acquireTrayMutexWithHandoff(bool serviceMode, bool managedService, bool openPanelOnExisting) {
    HANDLE traySingle = CreateMutexW(nullptr, FALSE, L"Local\\CokacRemote.Tray");
    if (!traySingle) return nullptr;
    if (GetLastError() != ERROR_ALREADY_EXISTS) return traySingle;

    // Wait for an existing Local\CokacRemote.Tray mutex to clear during mode transitions.
    bool shouldReplace = !serviceMode;
    if (serviceMode) {
        if (HANDLE oldHost = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\CokacRemote.Host")) {
            CloseHandle(oldHost);
            shouldReplace = true;
        }
    }
    if (!shouldReplace) {
        if (openPanelOnExisting) {
            if (managedService) {
                auto sr = tv::ensureServiceRunning(true);
                if (sr.status == tv::ServiceStartStatus::Failed && !sr.error.empty()) {
                    std::wstring text = tv::i18n::toWide(sr.error);
                    OutputDebugStringW(text.c_str());
                    MessageBoxW(nullptr, text.c_str(), L"RCTailRemote", MB_ICONWARNING);
                }
                if (sr.status == tv::ServiceStartStatus::AlreadyRunning ||
                    sr.status == tv::ServiceStartStatus::Started) {
                    waitForServiceHost(5000);
                }
            } else if (serviceMode) {
                waitForServiceHost(2000);
            }
            panel();
        }
        CloseHandle(traySingle);
        return nullptr;
    }

    CloseHandle(traySingle);
    closeExistingTrayAndWait(5000);
    const ULONGLONG deadline = GetTickCount64() + 5000;
    while (GetTickCount64() < deadline) {
        traySingle = CreateMutexW(nullptr, FALSE, L"Local\\CokacRemote.Tray");
        if (!traySingle) return nullptr;
        if (GetLastError() != ERROR_ALREADY_EXISTS) return traySingle;
        CloseHandle(traySingle);
        Sleep(100);
    }
    return nullptr;
}

void panel(const wchar_t* params) {
    auto app = tv::fs::join(tv::executableDirectory(), L"RCTailRemote.exe");
    std::wstring fullParams = L"--panel";
    if (params && *params) {
        fullParams += L" ";
        fullParams += params;
    }
    ShellExecuteW(nullptr, L"open", app.c_str(), fullParams.c_str(), nullptr, SW_SHOWNORMAL);
}

tv::ServerState trayServerState() {
    return tv::queryServerState(userHost ? userHost->running() : isServiceHostRunning());
}

void toggleServerFromTray(HWND window, const std::string& lang, bool on) {
    if (serverSwitchBusy) return;
    serverSwitchBusy = true;
    if (!on && !tv::confirmServerOff(window, lang)) {
        serverSwitchBusy = false;
        return;
    }
    if (!IsWindow(window)) return;
    std::thread([window, on] {
        const auto result = tv::switchServer(on, window);
        PostMessageW(window, msgServerSwitchDone, on ? 1 : 0, static_cast<LPARAM>(result));
    }).detach();
}

void onUserHostExited(HWND window) {
    if (!userHost || userHost->reap() != tv::UserHost::Exit::Unexpected) return;
    if (userHost->failed()) {
        const std::wstring text = tv::i18n::toWide(userHost->error());
        OutputDebugStringW(text.c_str());
        // Started with the switch: keep the tray so it can be tried again.
        if (hostStartedBySwitch) tv::setUserServerSwitchedOff(true);
        MessageBoxW(nullptr, text.c_str(), L"RCTailRemote", MB_ICONERROR);
        if (hostStartedBySwitch) return;
        trayResult = 1;
    }
    PostMessageW(window, WM_CLOSE, 0, 0);
}

LRESULT CALLBACK messages(HWND window, UINT msg, WPARAM w, LPARAM l) {
    if (taskbarCreatedMsg && msg == taskbarCreatedMsg) {
        Shell_NotifyIconW(NIM_ADD, &icon);
        return 0;
    }
    if (msg == msgStartupWarning) {
        std::wstring text;
        {
            std::lock_guard lock(startupWarningMutex);
            text = std::move(startupWarningText);
            startupWarningText.clear();
        }
        if (!quitting && !text.empty()) {
            MessageBoxW(window, text.c_str(), L"RCTailRemote", MB_ICONWARNING);
        }
        return 0;
    }
    if (msg == tv::kTrayServerSwitchMsg) {
        if (userHost && !quitting) {
            hostStartedBySwitch = true;
            userHost->setWanted(!tv::userServerSwitchedOff());
        }
        return 0;
    }
    if (msg == msgHostExited) {
        if (!quitting) onUserHostExited(window);
        return 0;
    }
    if (msg == msgServerSwitchDone) {
        serverSwitchBusy = false;
        if (static_cast<tv::ServerSwitchResult>(l) == tv::ServerSwitchResult::Failed && !quitting) {
            MessageBoxW(window, tv::i18n::tr(tv::resolvedLanguage(),
                        w ? tv::i18n::Key::ErrServerOn : tv::i18n::Key::ErrServerOff).c_str(),
                        L"RCTailRemote", MB_ICONWARNING);
        }
        return 0;
    }
    if (msg == tray && l == WM_LBUTTONUP) { panel(); return 0; }
    if (msg == tray && l == WM_RBUTTONUP) {
        auto lang = tv::resolvedLanguage();
        const bool isKo = lang.rfind("ko", 0) == 0;
        const bool capsIme = tv::capsLockSwitchesIme();
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, tv::i18n::tr(lang, tv::i18n::Key::TrayOpen).c_str());
        const auto server = trayServerState();
        const bool serverOn = tv::serverWantedOn(server);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, tv::i18n::tr(lang, tv::serverStateKey(server)).c_str());
        AppendMenuW(menu, MF_STRING | (serverSwitchBusy ? MF_GRAYED : MF_ENABLED), 6,
                    tv::i18n::tr(lang, serverOn ? tv::i18n::Key::ServerTurnOff : tv::i18n::Key::ServerTurnOn).c_str());
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 4, isKo ? L"접속 기록 열기" : L"Open Access Log");
        AppendMenuW(menu, MF_STRING | (capsIme ? MF_CHECKED : MF_UNCHECKED), 5,
                    isKo ? L"Caps Lock으로 한/영 전환" : L"Caps Lock -> Hangul/Eng (IME)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        // Say what quitting does to the server: the service keeps it running, this process does not.
        AppendMenuW(menu, MF_STRING, 2, tv::i18n::tr(lang, !serverOn ? tv::i18n::Key::TrayQuit
                                                         : userHost  ? tv::i18n::Key::TrayQuitStopsServer
                                                                     : tv::i18n::Key::TrayQuitKeepsServer).c_str());
        POINT pt{}; GetCursorPos(&pt); SetForegroundWindow(window);
        auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, 0, window, nullptr);
        DestroyMenu(menu);
        if (choice == 1) panel();
        if (choice == 4) {
            if (tv::serviceManaged() || isServiceHostRunning()) {
                showServiceLog(window, isKo);
                return 0;
            }
            auto& log = tv::AccessLog::shared();
            log.ensureFileExists();
            if (!log.path().empty()) {
                ShellExecuteW(nullptr, L"open", log.path().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
        }
        if (choice == 5) {
            tv::setCapsLockSwitchesIme(!capsIme);
        }
        if (choice == 6 && IsWindow(window)) toggleServerFromTray(window, lang, !serverOn);
        if (choice == 2 && IsWindow(window)) DestroyWindow(window);
        return 0;
    }
    if (msg == WM_DESTROY) {
        quitting = true;
        if (stopEvent) SetEvent(stopEvent);
        Shell_NotifyIconW(NIM_DELETE, &icon);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window,msg,w,l);
}
}
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR args, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    {
        int wargc = 0;
        if (LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &wargc)) {
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--read-clipboard-files") {
                LocalFree(wargv);
                return tv::Transfer::runReadClipboardFilesHelper();
            }
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--setup") {
                LocalFree(wargv);
                return installer::runInstaller(instance, show);
            }
            const std::wstring_view mode = wargc >= 2 ? wargv[1] : L"";
            if (mode.empty() || mode == L"--tray" || mode == L"--panel" || mode == L"--viewer" ||
                !mode.starts_with(L"--")) {
                tv::legacy::adoptUserData(tv::executableDirectory());
            }
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--panel") {
                LocalFree(wargv);
                return tv::runPanel(instance, args ? args : L"", show);
            }
            if (wargc == 3 && std::wstring_view(wargv[1]) == L"--viewer") {
                const std::wstring url = wargv[2];
                LocalFree(wargv);
                return tv::runViewer(instance, url, show);
            }
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--apply-update") {
                std::vector<std::wstring> uargs;
                for (int i = 1; i < wargc; ++i) uargs.emplace_back(wargv[i]);
                LocalFree(wargv);
                return tv::updater::runApplyUpdate(uargs);
            }
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--install-vdd") {
                std::vector<std::wstring> vargs;
                for (int i = 1; i < wargc; ++i) vargs.emplace_back(wargv[i]);
                LocalFree(wargv);
                return tv::vdd::runInstallVdd(vargs);
            }
            if (wargc >= 2 && std::wstring_view(wargv[1]) == L"--sync-firewall") {
                LocalFree(wargv);
                return tv::ensureFirewallRules() ? 0 : 1;
            }
            LocalFree(wargv);
        }
    }
    auto cliArgs = tv::commandLineArgs();
    if (tv::isCliCommand(cliArgs)) return tv::runCli(cliArgs, true);
    std::wstring_view arg(args ? args : L"");
    if (arg == L"--service") return tv::runService();
    if (arg == L"--install-service") return tv::installService();
    if (arg == L"--uninstall-service") return tv::uninstallService();
    if (arg == L"--start-service") return tv::startService();
    if (arg == L"--request-start-service") return tv::requestStartService();
    if (arg == L"--server-on") return tv::runServerSwitchHelper(true);
    if (arg == L"--server-off") return tv::runServerSwitchHelper(false);
    if (arg == L"--host") {
        tv::allowHighTimerResolution();
        HANDLE single = CreateMutexW(nullptr, FALSE, L"Global\\CokacRemote.Host");
        if (!single) return 1;
        if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(single); return 0; }
        HANDLE stopEvt = OpenEventW(SYNCHRONIZE, FALSE, L"Global\\CokacRemote.ServiceStop");
        std::thread watcher([stopEvt] {
            if (!stopEvt) return;
            WaitForSingleObject(stopEvt, INFINITE);
            quitting = true;
            CloseHandle(stopEvt);
        });
        int result = 0;
        RoInitialize(RO_INIT_MULTITHREADED);
        std::string err;
        if (!tv::serve(false, quitting, nullptr, nullptr, nullptr, &err)) {
            OutputDebugStringA(err.c_str());
            result = 1;
        }
        RoUninitialize();
        quitting = true;
        if (watcher.joinable()) watcher.detach();
        CloseHandle(single);
        return result;
    }

    const bool managedService = tv::serviceManaged();
    const bool serviceMode = managedService || isServiceHostRunning();
    HANDLE hostSingle = nullptr;
    if (!serviceMode) {
        hostSingle = CreateMutexW(nullptr, FALSE, L"Local\\CokacRemote.Host");
        if (!hostSingle) return 1;
        if (GetLastError() == ERROR_ALREADY_EXISTS) {
            if (arg != L"--tray") panel();
            CloseHandle(hostSingle);
            return 0;
        }
    }
    HANDLE traySingle = acquireTrayMutexWithHandoff(serviceMode, managedService, arg != L"--tray");
    if (!traySingle) {
        if (hostSingle) CloseHandle(hostSingle);
        return 0;
    }
    tv::ensureDefaultLaunchAtLogin();

    taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc{};
    wc.lpfnWndProc = messages; wc.hInstance = instance; wc.lpszClassName = L"CokacRemoteHost";
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"RCTailRemote", 0, 0,0,0,0,nullptr,nullptr,instance,nullptr);
    if (!window) {
        CloseHandle(traySingle);
        if (hostSingle) CloseHandle(hostSingle);
        return 1;
    }
    icon.hWnd = window; icon.uID = 1; icon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    icon.uCallbackMessage = tray; icon.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
    wcscpy_s(icon.szTip,L"RCTailRemote");
    Shell_NotifyIconW(NIM_ADD, &icon);
    stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::thread bridge;
    if (serviceMode) bridge = std::thread(tv::runWgcTrayBridgeServer, std::cref(quitting));
    std::unique_ptr<tv::UserHost> hostOwner;
    if (!serviceMode) {
        hostOwner = std::make_unique<tv::UserHost>(
            [](std::atomic_bool& stop, std::string& err) {
                RoInitialize(RO_INIT_MULTITHREADED);
                const bool ok = tv::serve(false, stop, nullptr, nullptr, nullptr, &err);
                RoUninitialize();
                return ok;
            },
            [window] { PostMessageW(window, msgHostExited, 0, 0); });
        userHost = hostOwner.get();
        // Switched off earlier: the tray stays available, the server does not start.
        if (!tv::userServerSwitchedOff()) userHost->setWanted(true);
    }
    std::thread serviceStartup;
    const bool openPanel = (arg != L"--tray");
    if (serviceMode && (openPanel || managedService)) {
        serviceStartup = std::thread([openPanel, managedService, window] {
            const HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            bool waitHost = true;
            if (managedService && !quitting) {
                auto sr = tv::ensureServiceRunning(openPanel, &quitting);
                if (sr.status == tv::ServiceStartStatus::InProgress ||
                    sr.status == tv::ServiceStartStatus::SwitchedOff ||
                    sr.status == tv::ServiceStartStatus::Cancelled ||
                    sr.status == tv::ServiceStartStatus::Failed) {
                    waitHost = false;
                }
                if (sr.status == tv::ServiceStartStatus::Failed && openPanel && !quitting && !sr.error.empty()) {
                    std::wstring text = tv::i18n::toWide(sr.error);
                    OutputDebugStringW(text.c_str());
                    {
                        std::lock_guard lock(startupWarningMutex);
                        startupWarningText = std::move(text);
                    }
                    PostMessageW(window, msgStartupWarning, 0, 0);
                }
            }
            if (openPanel && !quitting) {
                if (waitHost) waitForServiceHost(5000);
                if (!quitting) panel();
            }
            if (SUCCEEDED(hr)) CoUninitialize();
        });
    } else if (!serviceMode && openPanel) {
        panel();
    }
    MSG msg{}; while (GetMessageW(&msg,nullptr,0,0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    quitting = true;
    if (stopEvent) SetEvent(stopEvent);
    if (serviceStartup.joinable()) serviceStartup.join();
    if (bridge.joinable()) bridge.join();
    if (userHost) userHost->shutdown();
    userHost = nullptr;
    if (stopEvent) {
        CloseHandle(stopEvent);
        stopEvent = nullptr;
    }
    CloseHandle(traySingle);
    if (hostSingle) CloseHandle(hostSingle);
    return trayResult;
}
