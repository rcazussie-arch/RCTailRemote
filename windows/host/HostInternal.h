#pragma once
#include "DirectNetwork.h"
#include "AccessLog.h"
#include "PasswordAuth.h"
#include "rtc/Session.h"
#include "Tailnet.h"
#include "transfer/Transfer.h"
#include "updater/Updater.h"
#include "TailHTTP.h"
#include "SmallContainers.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace tv::host_detail {
using Req = http::Request;
using Res = http::Response;
struct Active { std::string owner, hostIP, clientId; bool direct = false; std::shared_ptr<Session> session; uint64_t authId = 0; uint64_t startedAtMs = 0; };
using SessionMap = tv::FlatMap<std::string, Active>;
// Caller holds the session lock. Pending offers have no start time and
// must never produce a session-end without a matching session-start.
inline SessionMap::iterator endSession(SessionMap& sessions, SessionMap::iterator it,
                                       AccessLog* log, std::string_view reason) {
    const auto& active = it->second;
    if (log && active.startedAtMs) {
        const auto now = GetTickCount64();
        const auto seconds = now > active.startedAtMs ? (now - active.startedAtMs) / 1000 : 0;
        log->record("session-end", {{"peer", active.owner}, {"id", it->first},
                                    {"duration", std::to_string(seconds) + "s"}, {"reason", reason}});
    }
    return sessions.erase(it);
}
struct AuthFailures {
    tv::FlatMap<std::string, std::vector<std::chrono::steady_clock::time_point>> byPeer;
    void clear() {
        byPeer.clear();
    }
};
struct HostState {
    bool test = false;
    bool physicalModes = false;
    int port = 0;
    std::string localHost;
    std::string localKey;
    std::wstring web;
    std::mutex mutex;
    std::mutex displayModeMutex;
    Tailnet net;
    DirectConfig directCfg;
    std::string directError;
    std::string lastSessionError;
    std::string lastSessionErrorCode;
    uint64_t lastSessionErrorAtMs = 0;
    std::string lastVddInstallError;
    AuthFailures authFailures;
    std::unique_ptr<tr_auth, decltype(&tr_auth_free)> auth{nullptr, tr_auth_free};
    Rtc rtc;
    Transfer transfer;
    updater::RemoteManager updaterMgr;
    SessionMap sessions;
    AccessLog* accessLog = nullptr;
    bool restorePending = false;
    std::optional<std::chrono::steady_clock::time_point> idleSince;
    std::function<bool(const Req&)> local;
    std::function<std::vector<Display>()> available;

    explicit HostState(std::wstring transferDir = {}) : transfer(std::move(transferDir)) {}
};
inline void recordSessionDiagLocked(HostState& state, const SessionDiag& d) {
    if (!d.error.empty()) {
        state.lastSessionError = d.error;
        state.lastSessionErrorCode = d.errorCode;
        state.lastSessionErrorAtMs = GetTickCount64();
    } else if (d.connectedAtMs > state.lastSessionErrorAtMs) {
        state.lastSessionError.clear();
        state.lastSessionErrorCode.clear();
    }
}
void reply(Res& res, const MutJsonDoc& body, int status = 200);
void replyEmpty(Res& res, int status = 200);
void replyError(Res& res, std::string_view msg, int status = 400);
void writeUpdateStatus(MutJsonVal out, const updater::RemoteSnapshot& s);
JsonDoc parseBody(const std::string& text);
std::string peerIP(const Req& req);
std::string directPeerIP(const Req& req);
bool isDirectCookieValid(const Req& req, const std::string& token);
void registerTailnetAuth(http::Server& server, HostState& state);
void registerDirectAuth(http::Server& srv, HostState& state);
void expireAuthFailures(HostState& state);
void registerSessionRoutes(http::Server& srv, bool isDirect, HostState& state);
void registerCommonRoutes(http::Server& srv, bool isDirect, HostState& state);
} // namespace tv::host_detail
