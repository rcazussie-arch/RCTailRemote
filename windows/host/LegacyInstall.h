#pragma once
#include <string>

// Versions up to 1.4.13 used the name CokacRemote for the program, its service, its registry
// keys and its data folders. An update takes the data over once and then removes the old names.
// Mutexes, events, pipes and window classes keep the old name on purpose: they stop an older
// version and this one from serving at the same time.
namespace tv::legacy {
inline constexpr wchar_t kName[] = L"CokacRemote"; // folder, service, Run value, Uninstall key
inline constexpr wchar_t kExe[] = L"CokacRemote.exe";
inline constexpr wchar_t kCli[] = L"cokacremote.com";
inline constexpr wchar_t kAppKey[] = L"Software\\CokacRemote";
inline constexpr wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\CokacRemote";

// An older version is still in place, so its data stays with it.
bool installed();

// Moves this user's settings, start-at-login entry, logs and viewer data to the new names.
// `programDir` holds RCTailRemote.exe. Does nothing when there is nothing to move, while an
// older version is installed, or as SYSTEM. Safe to repeat.
void adoptUserData(const std::wstring& programDir);

// Access logs under ProgramData. Call before the new service starts writing its own;
// `back` returns them when the update is undone.
void moveMachineLogs(bool back = false);
} // namespace tv::legacy
