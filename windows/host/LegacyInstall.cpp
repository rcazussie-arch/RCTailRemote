#include "LegacyInstall.h"
#include "DriverShellSync.h"
#include "Service.h"
#include "SettingsStore.h"
#include "WinFs.h"
#include <windows.h>
#include <utility>
#include <vector>

namespace tv::legacy {
namespace {
constexpr wchar_t kNewName[] = L"RCTailRemote";
constexpr wchar_t kNewAppKey[] = L"Software\\RCTailRemote";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
// Task Manager keeps its own on/off state for each Run value here.
constexpr wchar_t kApprovedKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";

struct Key {
    HKEY h = nullptr;
    ~Key() { if (h) RegCloseKey(h); }
};

bool isSystem() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    alignas(TOKEN_USER) BYTE buf[SECURITY_MAX_SID_SIZE + sizeof(TOKEN_USER)]{};
    DWORD size = sizeof(buf);
    const bool system = GetTokenInformation(token, TokenUser, buf, size, &size) &&
                        IsWellKnownSid(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, WinLocalSystemSid);
    CloseHandle(token);
    return system;
}

std::wstring folder(REFKNOWNFOLDERID id, const wchar_t* name) {
    PWSTR p = nullptr;
    if (FAILED(getKnownFolderPath(id, nullptr, &p)) || !p) return {};
    auto dir = fs::join(p, name);
    CoTaskMemFree(p);
    return dir;
}

bool readValue(HKEY key, const wchar_t* name, DWORD& type, std::vector<BYTE>& data) {
    DWORD size = 0;
    if (RegQueryValueExW(key, name, nullptr, &type, nullptr, &size) != ERROR_SUCCESS) return false;
    data.resize(size);
    return RegQueryValueExW(key, name, nullptr, &type, data.data(), &size) == ERROR_SUCCESS;
}

// Copies what `to` does not have yet, with subkeys. False if anything could not be copied.
bool copyMissing(HKEY from, HKEY to) {
    bool ok = true;
    wchar_t name[512];
    for (DWORD i = 0;; ++i) {
        DWORD len = ARRAYSIZE(name);
        const LSTATUS st = RegEnumValueW(from, i, name, &len, nullptr, nullptr, nullptr, nullptr);
        if (st == ERROR_NO_MORE_ITEMS) break;
        if (st != ERROR_SUCCESS) return false;
        if (RegQueryValueExW(to, name, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS) continue;
        DWORD type = 0;
        std::vector<BYTE> data;
        ok = readValue(from, name, type, data) &&
             RegSetValueExW(to, name, 0, type, data.data(), DWORD(data.size())) == ERROR_SUCCESS && ok;
    }
    for (DWORD i = 0;; ++i) {
        DWORD len = ARRAYSIZE(name);
        const LSTATUS st = RegEnumKeyExW(from, i, name, &len, nullptr, nullptr, nullptr, nullptr);
        if (st == ERROR_NO_MORE_ITEMS) break;
        if (st != ERROR_SUCCESS) return false;
        Key source, target;
        ok = RegOpenKeyExW(from, name, 0, KEY_READ, &source.h) == ERROR_SUCCESS &&
             RegCreateKeyExW(to, name, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &target.h, nullptr) == ERROR_SUCCESS &&
             copyMissing(source.h, target.h) && ok;
    }
    return ok;
}

void adoptUserKey() {
    Key from, to;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kAppKey, 0, KEY_READ, &from.h) != ERROR_SUCCESS) return;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kNewAppKey, 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &to.h, nullptr) ==
            ERROR_SUCCESS &&
        copyMissing(from.h, to.h)) {
        RegDeleteTreeW(HKEY_CURRENT_USER, kAppKey);
    }
}

void adoptLoginEntry(const std::wstring& programDir) {
    Key run;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ | KEY_WRITE, &run.h) != ERROR_SUCCESS) return;
    if (RegQueryValueExW(run.h, kName, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) return;
    const std::wstring command = L"\"" + fs::join(programDir, L"RCTailRemote.exe") + L"\" --tray";
    Key approved;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kApprovedKey, 0, KEY_READ | KEY_WRITE, &approved.h) == ERROR_SUCCESS) {
        DWORD type = 0;
        std::vector<BYTE> state;
        if (readValue(approved.h, kName, type, state)) {
            RegSetValueExW(approved.h, kNewName, 0, type, state.data(), DWORD(state.size()));
            RegDeleteValueW(approved.h, kName);
        }
    }
    if (RegSetValueExW(run.h, kNewName, 0, REG_SZ, reinterpret_cast<const BYTE*>(command.c_str()),
                       DWORD((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS) {
        RegDeleteValueW(run.h, kName);
    }
}

// Never replaces anything in `to`. What is in use now is tried again at the next start.
void moveFolder(const std::wstring& from, const std::wstring& to) {
    if (from.empty() || to.empty() || !fs::isDirectory(from) || fs::isReparsePoint(from) || fs::isReparsePoint(to)) return;
    if (!fs::exists(to) && MoveFileExW(from.c_str(), to.c_str(), 0)) return;
    fs::createDirectories(to);
    std::vector<std::wstring> names;
    fs::forEachDirEntry(from, [&](const fs::DirEntry& entry) {
        names.push_back(entry.name);
        return true;
    });
    for (const auto& name : names) {
        const auto target = fs::join(to, name);
        if (!fs::exists(target)) MoveFileExW(fs::join(from, name).c_str(), target.c_str(), 0);
    }
    RemoveDirectoryW(from.c_str()); // only when empty
}
} // namespace

bool installed() {
    if (legacyServiceStatus().installed) return true;
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        wchar_t dir[MAX_PATH]{};
        DWORD size = sizeof(dir);
        if (RegGetValueW(root, kAppKey, L"InstallLocation", RRF_RT_REG_SZ, nullptr, dir, &size) == ERROR_SUCCESS &&
            dir[0] && fs::exists(fs::join(dir, kExe))) {
            return true;
        }
    }
    return false;
}

void adoptUserData(const std::wstring& programDir) {
    if (programDir.empty() || isSystem() || installed()) return;
    // The panel and the tray may start together.
    HANDLE once = CreateMutexW(nullptr, FALSE, L"Local\\RCTailRemote.AdoptUserData");
    if (once) WaitForSingleObject(once, 10000);
    adoptUserKey();
    adoptLoginEntry(programDir);
    if (settings::adoptLegacy() != settings::Adopt::Failed) {
        settings::removeLegacy();
        moveFolder(folder(FOLDERID_LocalAppData, kName), folder(FOLDERID_LocalAppData, kNewName));
    }
    if (once) {
        ReleaseMutex(once);
        CloseHandle(once);
    }
}

void moveMachineLogs(bool back) {
    auto from = folder(FOLDERID_ProgramData, kName), to = folder(FOLDERID_ProgramData, kNewName);
    if (back) std::swap(from, to);
    // The settings folder is created with its own protection first; see SettingsStore.
    if (!from.empty() && fs::isDirectory(to)) moveFolder(fs::join(from, L"Logs"), fs::join(to, L"Logs"));
}
} // namespace tv::legacy
