// Server on/off switch: both modes, and that nothing brings a switched-off server back.
#include "ServerSwitch.h"
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>

using namespace tv;

namespace {
int gFailures = 0;
void check(bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL line %d: %s\n", line, expr);
        ++gFailures;
    }
}
#define CHECK(expr) check(static_cast<bool>(expr), #expr, __LINE__)

constexpr uint32_t kAccessDenied = 5u;

// A small Service Control Manager: requests take effect after a few polls.
struct FakeScm {
    uint32_t state = kSvcRunning;
    uint32_t startType = kSvcAutoStart;
    uint32_t configErr = 0, stopErr = 0, startErr = 0;
    int pendingPolls = 3;
    int left = 0;
    bool stopHangs = false, startDies = false;
    int startCalls = 0, stopCalls = 0;
    std::function<void()> onPoll;

    uint32_t queryStatus(ServiceStatusInfo& out) {
        out = {state, 0};
        return 0;
    }
    uint32_t setStartType(uint32_t type) {
        if (configErr) return configErr;
        startType = type;
        return 0;
    }
    uint32_t startService() {
        ++startCalls;
        if (startErr) return startErr;
        state = kSvcStartPending;
        left = pendingPolls;
        return 0;
    }
    uint32_t stopService() {
        ++stopCalls;
        if (stopErr) return stopErr;
        state = kSvcStopPending;
        left = pendingPolls;
        return 0;
    }
    void sleepMs(uint32_t) {
        if (onPoll) onPoll();
        if (left > 0 && --left == 0) {
            if (state == kSvcStopPending && !stopHangs) state = kSvcStopped;
            else if (state == kSvcStartPending) state = startDies ? kSvcStopped : kSvcRunning;
        }
    }
    // What the tray, the app window's launcher and login do through ensureServiceRunning().
    void appTriesToStart() {
        if (state == kSvcStopped && !serviceSwitchedOff(state, startType)) startService();
    }
    void reboot() {
        state = kSvcStopped;
        left = 0;
        if (startType == kSvcAutoStart) state = kSvcRunning;
    }
};

void testServiceOffStaysOff() {
    FakeScm scm;
    scm.onPoll = [&] { scm.appTriesToStart(); }; // races with the stop at every step
    CHECK(runServiceSwitchOff(scm) == ServiceSwitchError::None);
    CHECK(scm.state == kSvcStopped && scm.stopCalls == 1 && scm.startCalls == 0);
    CHECK(serviceSwitchedOff(scm.state, scm.startType));
    for (int i = 0; i < 10; ++i) scm.appTriesToStart();
    CHECK(scm.state == kSvcStopped && scm.startCalls == 0);
    scm.reboot();
    scm.appTriesToStart(); // tray at login
    CHECK(scm.state == kSvcStopped && scm.startCalls == 0);
    CHECK(runServiceSwitchOff(scm) == ServiceSwitchError::None); // already off
    CHECK(scm.stopCalls == 1);
}

void testServiceOnAgain() {
    FakeScm scm;
    CHECK(runServiceSwitchOff(scm) == ServiceSwitchError::None);
    CHECK(runServiceSwitchOn(scm) == ServiceSwitchError::None);
    CHECK(scm.state == kSvcRunning && scm.startType == kSvcAutoStart && scm.startCalls == 1);
    scm.reboot();
    CHECK(scm.state == kSvcRunning);
    CHECK(runServiceSwitchOn(scm) == ServiceSwitchError::None); // already on
    CHECK(scm.startCalls == 1);

    // On while the stop is still pending waits, then starts.
    FakeScm stopping;
    stopping.state = kSvcStopPending;
    stopping.startType = kSvcDemandStart;
    stopping.left = 2;
    CHECK(runServiceSwitchOn(stopping) == ServiceSwitchError::None);
    CHECK(stopping.state == kSvcRunning && stopping.startCalls == 1);
}

void testServiceOffWhileStarting() {
    FakeScm scm;
    scm.state = kSvcStartPending;
    scm.left = 2;
    CHECK(runServiceSwitchOff(scm) == ServiceSwitchError::None);
    CHECK(scm.state == kSvcStopped && scm.startType == kSvcDemandStart);
}

void testServiceFailures() {
    {
        FakeScm scm; // no rights: nothing changes
        scm.configErr = kAccessDenied;
        CHECK(runServiceSwitchOff(scm) == ServiceSwitchError::Config);
        CHECK(scm.state == kSvcRunning && scm.startType == kSvcAutoStart && scm.stopCalls == 0);
        CHECK(runServiceSwitchOn(scm) == ServiceSwitchError::Config);
        CHECK(scm.startCalls == 0);
    }
    {
        FakeScm scm; // stop refused: still on, also after a restart
        scm.stopErr = kAccessDenied;
        CHECK(runServiceSwitchOff(scm) == ServiceSwitchError::Control);
        CHECK(scm.state == kSvcRunning && scm.startType == kSvcAutoStart);
    }
    {
        FakeScm scm; // slow stop: reported, but the choice to be off is kept
        scm.stopHangs = true;
        CHECK(runServiceSwitchOff(scm) == ServiceSwitchError::Timeout);
        CHECK(serviceSwitchedOff(scm.state, scm.startType));
    }
    {
        FakeScm scm; // the service exits right after starting: no endless restart
        scm.state = kSvcStopped;
        scm.startDies = true;
        CHECK(runServiceSwitchOn(scm) == ServiceSwitchError::Control);
        CHECK(scm.startCalls == 1);
    }
}

void testServiceRules() {
    CHECK(serviceSwitchedOff(kSvcStopped, kSvcDemandStart));
    CHECK(serviceSwitchedOff(kSvcStopPending, kSvcDemandStart));
    CHECK(!serviceSwitchedOff(kSvcRunning, kSvcDemandStart));
    CHECK(!serviceSwitchedOff(kSvcStopped, kSvcAutoStart)); // `rctailremote stop`, or a crash
    CHECK(!serviceSwitchedOff(kSvcStopped, 0xFFFFFFFFu));   // unreadable configuration
}

void testStates() {
    auto service = [](uint32_t st, bool running) {
        ServerFacts f;
        f.serviceManaged = true;
        f.serviceState = st;
        f.serverRunning = running;
        return resolveServerState(f);
    };
    CHECK(service(kSvcRunning, true) == ServerState::On);
    CHECK(service(kSvcRunning, false) == ServerState::Starting);
    CHECK(service(kSvcStartPending, false) == ServerState::Starting);
    CHECK(service(kSvcStopPending, true) == ServerState::Stopping);
    CHECK(service(kSvcStopped, true) == ServerState::Stopping); // never claim off while it answers
    CHECK(service(kSvcStopped, false) == ServerState::Off);

    auto user = [](bool off, bool tray, bool running) {
        ServerFacts f;
        f.userSwitchedOff = off;
        f.trayHostsServer = tray;
        f.serverRunning = running;
        return resolveServerState(f);
    };
    CHECK(user(false, true, true) == ServerState::On);
    CHECK(user(false, true, false) == ServerState::Starting);
    CHECK(user(true, true, true) == ServerState::Stopping);
    CHECK(user(true, true, false) == ServerState::Off);
    CHECK(user(false, false, false) == ServerState::Off); // tray was quit
    CHECK(serverWantedOn(ServerState::On) && serverWantedOn(ServerState::Starting));
    CHECK(!serverWantedOn(ServerState::Off) && !serverWantedOn(ServerState::Stopping));
}

// Stands in for the tray window: collects the exit messages of the server thread.
struct Mailbox {
    std::mutex m;
    std::condition_variable cv;
    int posted = 0;
    void post() {
        std::lock_guard lock(m);
        ++posted;
        cv.notify_all();
    }
    bool take() {
        std::unique_lock lock(m);
        if (!cv.wait_for(lock, std::chrono::seconds(5), [&] { return posted > 0; })) return false;
        --posted;
        return true;
    }
};

void nap() { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }

void testUserHostOffOn() {
    Mailbox box;
    std::atomic_int serves{0}, alive{0};
    UserHost host(
        [&](std::atomic_bool& stop, std::string&) {
            ++serves;
            ++alive;
            while (!stop) nap();
            --alive;
            return true;
        },
        [&] { box.post(); });
    CHECK(!host.running() && serves == 0); // switched off at startup: nothing runs

    host.setWanted(true);
    host.setWanted(true);
    while (!alive) nap();
    CHECK(host.running() && serves == 1);

    host.setWanted(false);
    CHECK(box.take());
    CHECK(host.reap() == UserHost::Exit::SwitchedOff);
    CHECK(!host.running() && alive == 0);
    CHECK(host.reap() == UserHost::Exit::SwitchedOff); // a stray message does not start it
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK(serves == 1 && alive == 0);

    host.setWanted(true);
    while (!alive) nap();
    CHECK(serves == 2);

    // Off and on again before the old server has finished: exactly one new server.
    host.setWanted(false);
    host.setWanted(true);
    CHECK(box.take());
    CHECK(host.reap() == UserHost::Exit::Restarted);
    while (serves != 3 || !alive) nap();
    CHECK(alive == 1 && host.running());

    // On and off again before it has finished stopping: stays off.
    host.setWanted(false);
    host.setWanted(true);
    host.setWanted(false);
    CHECK(box.take());
    CHECK(host.reap() == UserHost::Exit::SwitchedOff);
    CHECK(!host.running() && serves == 3);

    host.setWanted(true);
    host.shutdown(); // quitting the tray also stops the server
    CHECK(!host.running() && alive == 0);
}

void testUserHostFailure() {
    Mailbox box;
    int serves = 0;
    UserHost host(
        [&](std::atomic_bool&, std::string& err) {
            ++serves;
            err = "port in use";
            return false;
        },
        [&] { box.post(); });
    host.setWanted(true);
    CHECK(box.take());
    CHECK(host.reap() == UserHost::Exit::Unexpected);
    CHECK(host.failed() && host.error() == "port in use" && !host.running());
    CHECK(serves == 1); // no retry loop
    host.setWanted(true);
    CHECK(box.take());
    CHECK(host.reap() == UserHost::Exit::Unexpected && serves == 2);
}

struct InstallOps {
    uint32_t state = kSvcStopped;
    int starts = 0;
    uint32_t openScm() { return 0; }
    uint32_t openService() { return 0; }
    uint32_t createService() { return 0; }
    uint32_t changeConfig() { return 0; }
    uint32_t deleteService() { return 0; }
    void closeService() {}
    void setDescription() {}
    uint32_t queryStatus(ServiceStatusInfo& out) { out = {state, 0}; return 0; }
    uint32_t startService() { ++starts; state = kSvcRunning; return 0; }
    void sleepMs(uint32_t) {}
};

void testUpdateKeepsOff() {
    InstallOps off;
    CHECK(runInstallServiceFlow(off, true) == 0u);
    CHECK(off.starts == 0 && off.state == kSvcStopped);
    InstallOps on;
    CHECK(runInstallServiceFlow(on) == 0u);
    CHECK(on.starts == 1 && on.state == kSvcRunning);
}
} // namespace

int main() {
    testServiceRules();
    testServiceOffStaysOff();
    testServiceOnAgain();
    testServiceOffWhileStarting();
    testServiceFailures();
    testStates();
    testUserHostOffOn();
    testUserHostFailure();
    testUpdateKeepsOff();
    if (gFailures) {
        std::fprintf(stderr, "test_server_switch: %d failure(s)\n", gFailures);
        return 1;
    }
    std::printf("test_server_switch: all passed\n");
    return 0;
}
