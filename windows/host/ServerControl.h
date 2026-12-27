#pragma once
#include "I18n.h"
#include "ServerSwitch.h"
#include <windows.h>
#include <string>

namespace tv {

// Local-only control of the server. Never expose any of this over the HTTP API:
// a remote viewer must not be able to switch the server through a request.

// Posted to the tray window (class RCTailRemoteHost) after the per-user flag changed.
constexpr UINT kTrayServerSwitchMsg = WM_APP + 3;

constexpr i18n::Key serverStateKey(ServerState s) noexcept {
    return s == ServerState::On       ? i18n::Key::ServerOn
         : s == ServerState::Starting ? i18n::Key::ServerStarting
         : s == ServerState::Stopping ? i18n::Key::ServerStopping
                                      : i18n::Key::ServerOff;
}

enum class ServerSwitchResult { Done, Cancelled, Failed };

bool userServerSwitchedOff();
bool setUserServerSwitchedOff(bool off);

// `serverRunning`: whether the caller found the server alive.
ServerState queryServerState(bool serverRunning);
// Off was chosen with the switch, as opposed to the server just not running.
bool serverSwitchedOff();

// Blocks until done. In service mode this may show a UAC prompt, so call it off the UI thread.
ServerSwitchResult switchServer(bool on, HWND owner);
// Asks before switching off. Returns true to go ahead.
bool confirmServerOff(HWND owner, const std::string& lang);

// Elevated helpers behind --server-on / --server-off.
int runServerSwitchHelper(bool on);

} // namespace tv
