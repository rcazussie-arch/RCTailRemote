#pragma once
#include "SetupError.h"
#include <windows.h>
#include <tlhelp32.h>

namespace tv {

// Versions up to 1.4.13 were a separate program that uses the same ports (17581 and Tailscale's
// 7443) and the same Tailscale entry. The two must never run side by side.
inline bool oldVersionRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe))
        found = _wcsicmp(pe.szExeFile, L"CokacRemote.exe") == 0;
    CloseHandle(snap);
    return found;
}

// Installed counts too: it would start again at the next sign-in.
inline bool oldVersionPresent() {
    bool found = false;
    if (SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT)) {
        if (SC_HANDLE svc = OpenServiceW(scm, L"CokacRemote", SERVICE_QUERY_STATUS)) {
            found = true;
            CloseServiceHandle(svc);
        }
        CloseServiceHandle(scm);
    }
    HKEY key = nullptr;
    if (!found && RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                                L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\CokacRemote", 0,
                                KEY_QUERY_VALUE, &key) == ERROR_SUCCESS) {
        found = true;
        RegCloseKey(key);
    }
    return found || oldVersionRunning();
}

} // namespace tv
