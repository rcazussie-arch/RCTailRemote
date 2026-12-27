#pragma once
#include <windows.h>
#include <atomic>
#include <string>

namespace tv {
struct ServiceChildExit {
    bool hasExitCode = false;
    DWORD exitCode = 0;
    std::string at;
};
enum class ServiceStartStatus {
    NotManaged,
    AlreadyRunning,
    Started,
    InProgress,
    SwitchedOff, // turned off with the server switch; only the switch starts it again
    Cancelled,
    Failed,
};
struct ServiceStartResult {
    ServiceStartStatus status = ServiceStartStatus::Failed;
    std::string error;
};
void wakeDisplay();
bool syncInputDesktop();
bool triggerRemoteSas();
bool serviceInstalled();
bool serviceManaged();
bool serviceIsSwitchedOff();
ServiceChildExit lastServiceChildExit();
int installService();
int uninstallService();
int startService();
int requestStartService();
ServiceStartResult ensureServiceRunning(bool allowElevation, const std::atomic_bool* cancel = nullptr);
int runService();
}
