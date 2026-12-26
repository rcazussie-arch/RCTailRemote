#pragma once
// Server on/off rules shared by the service, tray, panel and CLI.
// Free of Windows headers so the unit test also builds elsewhere.
#include "SetupError.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>
#include <utility>

namespace tv {

enum class ServerState { On, Off, Starting, Stopping };

constexpr uint32_t kSvcAutoStart = 2u;   // SERVICE_AUTO_START
constexpr uint32_t kSvcDemandStart = 3u; // SERVICE_DEMAND_START

// In service mode "off" is recorded in the Service Control Manager itself: a
// stopped service with manual start. Only administrators can change it, it
// survives a restart, and nothing in the app may start the service while it holds.
constexpr bool serviceSwitchedOff(uint32_t state, uint32_t startType) noexcept {
    return startType == kSvcDemandStart && (state == kSvcStopped || state == kSvcStopPending);
}

struct ServerFacts {
    bool serviceManaged = false;
    uint32_t serviceState = 0;   // valid when serviceManaged
    bool userSwitchedOff = false; // per-user flag, used without the service
    bool trayHostsServer = false; // a tray in normal mode is running
    bool serverRunning = false;   // the server itself answers or is alive
};

constexpr ServerState resolveServerState(const ServerFacts& f) noexcept {
    if (f.serviceManaged) {
        if (f.serviceState == kSvcStopPending) return ServerState::Stopping;
        if (f.serviceState == kSvcStopped) return f.serverRunning ? ServerState::Stopping : ServerState::Off;
        return f.serverRunning ? ServerState::On : ServerState::Starting;
    }
    if (f.userSwitchedOff) return f.serverRunning ? ServerState::Stopping : ServerState::Off;
    if (f.serverRunning) return ServerState::On;
    return f.trayHostsServer ? ServerState::Starting : ServerState::Off;
}

constexpr bool serverWantedOn(ServerState s) noexcept {
    return s == ServerState::On || s == ServerState::Starting;
}

// Also used as the exit code of the elevated --server-on / --server-off helpers.
enum class ServiceSwitchError : uint32_t {
    None = 0,
    Open = 1,
    Config = 2,
    Control = 3,
    Timeout = 4,
};

constexpr uint32_t kWinErrServiceCannotAcceptCtrl = 1061u;
constexpr int kServiceSwitchPolls = 200; // 20 s at 100 ms

// Ops: queryStatus(ServiceStatusInfo&), setStartType(uint32_t), startService(),
// stopService() return a Windows error code; sleepMs(uint32_t).
template <typename Ops>
ServiceSwitchError runServiceSwitchOff(Ops& ops) {
    ServiceStatusInfo st{};
    if (ops.queryStatus(st)) return ServiceSwitchError::Control;
    // Manual start first: a tray that is waiting for the stop must not start it again.
    if (ops.setStartType(kSvcDemandStart)) return ServiceSwitchError::Config;
    for (int i = 0; i < kServiceSwitchPolls; ++i) {
        if (st.currentState == kSvcStopped) return ServiceSwitchError::None;
        if (st.currentState == kSvcRunning) {
            const uint32_t err = ops.stopService();
            if (err && err != kWinErrServiceNotActive && err != kWinErrServiceCannotAcceptCtrl) {
                ops.setStartType(kSvcAutoStart);
                return ServiceSwitchError::Control;
            }
        }
        ops.sleepMs(100);
        if (ops.queryStatus(st)) return ServiceSwitchError::Control;
    }
    if (st.currentState == kSvcStopped) return ServiceSwitchError::None;
    // Still up: do not leave a running server that would silently stay off after a restart.
    if (st.currentState != kSvcStopPending) ops.setStartType(kSvcAutoStart);
    return ServiceSwitchError::Timeout;
}

template <typename Ops>
ServiceSwitchError runServiceSwitchOn(Ops& ops) {
    if (ops.setStartType(kSvcAutoStart)) return ServiceSwitchError::Config;
    bool started = false;
    for (int i = 0; i < kServiceSwitchPolls; ++i) {
        ServiceStatusInfo st{};
        if (ops.queryStatus(st)) return ServiceSwitchError::Control;
        if (st.currentState == kSvcRunning) return ServiceSwitchError::None;
        if (st.currentState == kSvcStopped) {
            if (started) return ServiceSwitchError::Control;
            const uint32_t err = ops.startService();
            if (err && err != kWinErrServiceAlreadyRunning) return ServiceSwitchError::Control;
            started = true;
        }
        ops.sleepMs(100);
    }
    return ServiceSwitchError::Timeout;
}

// Runs the server inside the tray process (normal mode) and lets it stop and
// start again while the tray stays. All methods belong to the tray's UI thread;
// `onExit` is called on the server thread and must only post a message that
// leads to reap().
class UserHost {
public:
    using Serve = std::function<bool(std::atomic_bool& stop, std::string& err)>;
    enum class Exit { SwitchedOff, Restarted, Unexpected };

    UserHost(Serve serve, std::function<void()> onExit)
        : serve_(std::move(serve)), onExit_(std::move(onExit)) {}
    ~UserHost() { shutdown(); }
    UserHost(const UserHost&) = delete;
    UserHost& operator=(const UserHost&) = delete;

    void setWanted(bool on) {
        wanted_ = on;
        if (!on) stop_ = true;
        else if (!thread_.joinable()) launch();
        // Turned on again while stopping: reap() starts it.
    }

    Exit reap() {
        if (!thread_.joinable() || !ended_) return wanted_ ? Exit::Restarted : Exit::SwitchedOff;
        thread_.join();
        if (!stop_) {
            wanted_ = false;
            return Exit::Unexpected;
        }
        if (!wanted_) return Exit::SwitchedOff;
        launch();
        return Exit::Restarted;
    }

    void shutdown() {
        wanted_ = false;
        stop_ = true;
        if (thread_.joinable()) thread_.join();
    }

    bool running() const { return thread_.joinable() && !ended_; }
    bool failed() const { return !ok_; }
    const std::string& error() const { return error_; } // after reap()

private:
    void launch() {
        stop_ = false;
        ended_ = false;
        ok_ = true;
        error_.clear();
        thread_ = std::thread([this] {
            ok_ = serve_(stop_, error_);
            ended_ = true;
            onExit_();
        });
    }

    Serve serve_;
    std::function<void()> onExit_;
    std::thread thread_;
    std::atomic_bool stop_{false};
    std::atomic_bool ended_{true};
    bool wanted_ = false;
    bool ok_ = true;
    std::string error_;
};

} // namespace tv
