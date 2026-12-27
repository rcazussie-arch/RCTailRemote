#include "ServerControl.h"
#include "I18n.h"
#include "LegacyInstall.h"
#include "Service.h"
#include "Tailnet.h"
#include "WinFs.h"
#include <objbase.h>
#include <shellapi.h>
#include <vector>

namespace tv {
namespace {
constexpr wchar_t kServiceName[] = L"RCTailRemote";
constexpr wchar_t kUserKey[] = L"Software\\RCTailRemote";
constexpr wchar_t kUserOffValue[] = L"ServerSwitchedOff";
constexpr DWORD kElevatedWaitMs = 45000;

static_assert(kSvcAutoStart == SERVICE_AUTO_START && kSvcDemandStart == SERVICE_DEMAND_START);
static_assert(kSvcStopped == SERVICE_STOPPED && kSvcStopPending == SERVICE_STOP_PENDING &&
              kSvcRunning == SERVICE_RUNNING);
static_assert(kWinErrServiceCannotAcceptCtrl == ERROR_SERVICE_CANNOT_ACCEPT_CTRL);

struct Service {
    SC_HANDLE scm = nullptr;
    SC_HANDLE svc = nullptr;
    explicit Service(DWORD access) {
        scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
        if (scm) svc = OpenServiceW(scm, kServiceName, access);
    }
    ~Service() {
        if (svc) CloseServiceHandle(svc);
        if (scm) CloseServiceHandle(scm);
    }
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;
};

struct SwitchOps {
    SC_HANDLE svc;
    static uint32_t lastErr() {
        const DWORD e = GetLastError();
        return e ? e : ERROR_GEN_FAILURE;
    }
    uint32_t queryStatus(ServiceStatusInfo& out) {
        SERVICE_STATUS_PROCESS ssp{};
        DWORD needed = 0;
        if (!QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp), &needed))
            return lastErr();
        out.currentState = ssp.dwCurrentState;
        out.win32ExitCode = ssp.dwWin32ExitCode;
        return 0;
    }
    uint32_t setStartType(uint32_t type) {
        return ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, type, SERVICE_NO_CHANGE, nullptr, nullptr, nullptr,
                                    nullptr, nullptr, nullptr, nullptr) ? 0u : lastErr();
    }
    uint32_t startService() { return StartServiceW(svc, 0, nullptr) ? 0u : lastErr(); }
    uint32_t stopService() {
        SERVICE_STATUS st{};
        return ControlService(svc, SERVICE_CONTROL_STOP, &st) ? 0u : lastErr();
    }
    void sleepMs(uint32_t ms) { Sleep(ms); }
};

// Returns Open when this process lacks the rights.
ServiceSwitchError switchServiceDirectly(bool on) {
    Service s(SERVICE_QUERY_STATUS | SERVICE_CHANGE_CONFIG | SERVICE_START | SERVICE_STOP);
    if (!s.svc) return ServiceSwitchError::Open;
    SwitchOps ops{s.svc};
    return on ? runServiceSwitchOn(ops) : runServiceSwitchOff(ops);
}

ServerSwitchResult switchServiceElevated(bool on, HWND owner) {
    const auto exe = fs::join(executableDirectory(), L"RCTailRemote.exe");
    if (!fs::exists(exe)) return ServerSwitchResult::Failed;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.hwnd = owner;
    sei.lpVerb = L"runas";
    sei.lpFile = exe.c_str();
    sei.lpParameters = on ? L"--server-on" : L"--server-off";
    sei.nShow = SW_HIDE;
    auto result = ServerSwitchResult::Failed;
    if (!ShellExecuteExW(&sei)) {
        if (GetLastError() == ERROR_CANCELLED) result = ServerSwitchResult::Cancelled;
    } else if (sei.hProcess) {
        DWORD code = 1;
        if (WaitForSingleObject(sei.hProcess, kElevatedWaitMs) == WAIT_OBJECT_0 &&
            GetExitCodeProcess(sei.hProcess, &code) && code == 0) {
            result = ServerSwitchResult::Done;
        }
        CloseHandle(sei.hProcess);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}

bool launchTray() {
    const auto dir = executableDirectory();
    const auto exe = fs::join(dir, L"RCTailRemote.exe");
    std::wstring cmd = L"\"" + exe + L"\" --tray";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, CREATE_NEW_PROCESS_GROUP, nullptr,
                        dir.c_str(), &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool userTrayRunning() {
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, L"Local\\CokacRemote.Host");
    if (!m) return false;
    CloseHandle(m);
    return true;
}
} // namespace

bool userServerSwitchedOff() {
    DWORD value = 0, size = sizeof(value);
    for (const wchar_t* key : {kUserKey, legacy::kAppKey}) {
        if (RegGetValueW(HKEY_CURRENT_USER, key, kUserOffValue, RRF_RT_REG_DWORD, nullptr, &value, &size) == ERROR_SUCCESS)
            return value != 0;
        size = sizeof(value);
    }
    return false;
}

bool setUserServerSwitchedOff(bool off) {
    if (!off) {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, legacy::kAppKey, kUserOffValue);
        const LSTATUS st = RegDeleteKeyValueW(HKEY_CURRENT_USER, kUserKey, kUserOffValue);
        return st == ERROR_SUCCESS || st == ERROR_FILE_NOT_FOUND || st == ERROR_PATH_NOT_FOUND;
    }
    const DWORD one = 1;
    return RegSetKeyValueW(HKEY_CURRENT_USER, kUserKey, kUserOffValue, REG_DWORD, &one, sizeof(one)) == ERROR_SUCCESS;
}

ServerState queryServerState(bool serverRunning) {
    ServerFacts facts;
    facts.serverRunning = serverRunning;
    if (serviceManaged()) {
        Service s(SERVICE_QUERY_STATUS);
        ServiceStatusInfo st{};
        if (s.svc && SwitchOps{s.svc}.queryStatus(st) == 0) {
            facts.serviceManaged = true;
            facts.serviceState = st.currentState;
            return resolveServerState(facts);
        }
    }
    facts.userSwitchedOff = userServerSwitchedOff();
    facts.trayHostsServer = userTrayRunning();
    return resolveServerState(facts);
}

bool serverSwitchedOff() {
    return serviceManaged() ? serviceIsSwitchedOff() : userServerSwitchedOff();
}

ServerSwitchResult switchServer(bool on, HWND owner) {
    if (serviceManaged()) {
        const auto err = switchServiceDirectly(on);
        auto result = err == ServiceSwitchError::None ? ServerSwitchResult::Done
                    : err == ServiceSwitchError::Open ? switchServiceElevated(on, owner)
                                                      : ServerSwitchResult::Failed;
        // Keep the choice if the service is removed later and the tray hosts the server.
        if (result == ServerSwitchResult::Done) setUserServerSwitchedOff(!on);
        return result;
    }
    if (!setUserServerSwitchedOff(!on)) return ServerSwitchResult::Failed;
    if (HWND tray = FindWindowW(L"CokacRemoteHost", nullptr))
        return PostMessageW(tray, kTrayServerSwitchMsg, 0, 0) ? ServerSwitchResult::Done : ServerSwitchResult::Failed;
    if (!on) return ServerSwitchResult::Done;
    return launchTray() ? ServerSwitchResult::Done : ServerSwitchResult::Failed;
}

bool confirmServerOff(HWND owner, const std::string& lang) {
    return MessageBoxW(owner, i18n::tr(lang, i18n::Key::ServerOffConfirmBody).c_str(),
                       i18n::tr(lang, i18n::Key::ServerOffConfirmTitle).c_str(),
                       MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
}

int runServerSwitchHelper(bool on) {
    return static_cast<int>(switchServiceDirectly(on));
}

} // namespace tv
