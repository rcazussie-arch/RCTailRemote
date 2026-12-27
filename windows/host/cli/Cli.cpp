#include "AccessLog.h"
#include "Cli.h"
#include "PasswordAuth.h"
#include "CliInternal.h"
#include "DirectNetwork.h"
#include "HttpClient.h"
#include "I18n.h"
#include "SettingsStore.h"
#include "Service.h"
#include "Tailnet.h"
#include "WakeOnLAN.h"
#include "WinFs.h"
#include "../../panel/BrowserSelect.h"
#include <windows.h>
#include <shellapi.h>
#include "DriverShellSync.h"
#include <winhttp.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>

namespace tv {
namespace {
using cli::fail;
using cli::fetchStatus;

std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

void attachParentConsoleIfNeeded() {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
    auto isRedirected = [](HANDLE h) {
        if (!h || h == INVALID_HANDLE_VALUE) return false;
        DWORD t = GetFileType(h);
        return t == FILE_TYPE_PIPE || t == FILE_TYPE_DISK;
    };
    const bool outRedir = isRedirected(out);
    const bool errRedir = isRedirected(err);
    if (outRedir && errRedir) return;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        FILE* f = nullptr;
        if (!outRedir) freopen_s(&f, "CONOUT$", "w", stdout);
        if (!errRedir) freopen_s(&f, "CONOUT$", "w", stderr);
    }
}

struct HttpResult {
    DWORD status = 0;
    DWORD winHttpError = 0;
    std::string body;
};

bool isHostNotRunningError(DWORD err) {
    return err == ERROR_WINHTTP_CANNOT_CONNECT;
}

HttpResult localApi(const wchar_t* method, const wchar_t* path, const std::string& body = {}, int receiveTimeoutMs = 3000) {
    std::wstring headers = body.empty()
        ? L"Origin: http://127.0.0.1:17581\r\n"
        : L"Origin: http://127.0.0.1:17581\r\nContent-Type: application/json\r\n";
    if (const std::string localKey = settings::readLocalKey(); !localKey.empty()) {
        headers += settings::kLocalKeyHeaderW;
        headers += L": ";
        headers += i18n::toWide(localKey);
        headers += L"\r\n";
    }
    tv::http::RequestOptions opts;
    opts.method = method;
    opts.path = path;
    opts.headers = headers.c_str();
    opts.body = body;
    opts.maxBytes = 1024 * 1024;
    auto resp = tv::http::requestDirect(L"127.0.0.1", 17581, opts, 1500, 1500, 2000, receiveTimeoutMs);
    HttpResult res;
    res.status = resp.status;
    res.winHttpError = resp.winHttpError;
    res.body = std::move(resp.body);
    return res;
}

void printHelp() {
    std::fputs(
        "RCTailRemote - Remote desktop over Tailscale\n"
        "\n"
        "Usage:\n"
        "  rctailremote                         Open the RCTailRemote desktop window\n"
        "  rctailremote open                    Open or focus the RCTailRemote desktop panel\n"
        "  rctailremote start [--headless]      Launch host in background and wait until ready\n"
        "  rctailremote stop                    Stop the running RCTailRemote host\n"
        "  rctailremote status                  Show host status, URL, displays, and online peers\n"
        "  rctailremote url                     Print this device's HTTPS remote desktop URL\n"
        "  rctailremote password                Set or change the remote password\n"
        "  rctailremote log [N]                 Show the latest N access log entries (default 50)\n"
        "  rctailremote connect <peer|url> [--clean]\n"
        "                                     Open a remote desktop in Chromium/Edge --app mode\n"
        "  rctailremote ime-capslock [on|off|status]\n"
        "                                     Toggle MacBook-style Caps Lock -> Hangul/Eng IME\n"
        "  rctailremote display add [--width W] [--height H] [--hidpi]\n"
        "                                     Create or resize the virtual display\n"
        "  rctailremote display remove          Remove the virtual display\n"
        "  rctailremote wake <peer|mac>         Send Wake-on-LAN packet to an offline peer or MAC\n"
        "  rctailremote --help                  Show this help message\n"
        "\n"
        "Troubleshooting & agent guide: https://github.com/rcazussie-arch/RCTailRemote/blob/main/SKILL.md\n",
        stdout);
    std::fflush(stdout);
}

int runUrl() {
    auto status = fetchStatus();
    if (!status) {
        return fail("RCTailRemote is not running. Run `rctailremote start` first.");
    }
    auto url = status->root().str("url");
    if (url.empty()) {
        auto reason = status->root().str("networkError");
        return fail(reason.empty() ? "Tailscale HTTPS URL is not ready yet." : reason);
    }
    std::fprintf(stdout, "%s\n", url.c_str());
    std::fflush(stdout);
    return 0;
}

int runUpdate() {
    auto checkRes = localApi(L"POST", L"/api/update/check", R"({"manual":true})", 15000);
    if (checkRes.status == 0) {
        if (isHostNotRunningError(checkRes.winHttpError)) {
            return fail("RCTailRemote is not running. Run `rctailremote start` first.");
        }
        return fail(checkRes.winHttpError == ERROR_WINHTTP_TIMEOUT
                        ? "Timed out waiting for RCTailRemote host to check for updates."
                        : ("Could not communicate with RCTailRemote host (WinHTTP error " +
                           std::to_string(checkRes.winHttpError) + ")."));
    }
    auto checkDoc = JsonDoc::parse(checkRes.body);
    if (checkRes.status != 200 || !checkDoc.isObject()) {
        std::string err = checkDoc.isObject() ? checkDoc.root().str("error") : "";
        return fail(err.empty() ? "Could not check for updates." : err);
    }
    auto root = checkDoc.root();
    if (!root.boolean("ok", true)) {
        std::string err = root.str("error");
        return fail(err.empty() ? "Could not check for updates." : err);
    }
    auto updateObj = root["update"];
    std::string current = root.str("currentVersion");
    if (current.empty()) current = updateObj.str("current");
    const bool updateAvailable = root.boolean("updateAvailable", false);
    std::string latest = updateObj.str("available");
    if (!updateAvailable || latest.empty() || latest == current) {
        if (current.empty()) {
            std::fputs("Up to date.\n", stdout);
        } else {
            std::fprintf(stdout, "Up to date (%s).\n", current.c_str());
        }
        std::fflush(stdout);
        return 0;
    }

    auto installRes = localApi(L"POST", L"/api/update/install", {}, 15000);
    if (installRes.status == 0) {
        if (isHostNotRunningError(installRes.winHttpError)) {
            return fail("RCTailRemote is not running. Run `rctailremote start` first.");
        }
        return fail(installRes.winHttpError == ERROR_WINHTTP_TIMEOUT
                        ? "Timed out waiting for RCTailRemote host to start update."
                        : ("Could not communicate with RCTailRemote host (WinHTTP error " +
                           std::to_string(installRes.winHttpError) + ")."));
    }
    auto installDoc = JsonDoc::parse(installRes.body);
    if (installRes.status != 200) {
        std::string err = installDoc.isObject() ? installDoc.root().str("error") : "";
        return fail(err.empty() ? "Could not start update." : err);
    }
    std::fprintf(stdout, "Updating %s -> %s...\n", current.c_str(), latest.c_str());
    std::fflush(stdout);
    return 0;
}

std::optional<int> parseIntStrict(std::string_view s) {
    if (s.empty()) return std::nullopt;
    int v = 0;
    auto [end, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    if (ec != std::errc{} || end != s.data() + s.size()) return std::nullopt;
    return v;
}

std::optional<int> intFlag(const std::string& name, const std::vector<std::string>& args) {
    for (size_t i = 0; i + 1 < args.size(); ++i) {
        if (args[i] == name) {
            return parseIntStrict(args[i + 1]);
        }
    }
    return std::nullopt;
}

int runDirect(const std::vector<std::string>& args) {
    if (args.size() < 3) {
        return fail("Usage: rctailremote direct on [--port N] | off | rotate-token");
    }
    const std::string& action = args[2];
    auto payloadDoc = MutJsonDoc::object();
    std::optional<bool> setEnabled;
    std::optional<int> setPort;
    bool rotateToken = false;
    if (action == "on") {
        setEnabled = true;
        payloadDoc.root().set("enabled", true);
        if (auto port = intFlag("--port", args)) {
            setPort = *port;
            payloadDoc.root().set("port", *port);
        }
    } else if (action == "off") {
        setEnabled = false;
        payloadDoc.root().set("enabled", false);
    } else if (action == "rotate-token") {
        rotateToken = true;
        payloadDoc.root().set("rotateToken", true);
    } else {
        return fail("Unknown direct subcommand: " + action);
    }

    auto res = localApi(L"POST", L"/api/direct", payloadDoc.dump(), 10000);
    if (res.status == 0) {
        if (!isHostNotRunningError(res.winHttpError)) {
            return fail(res.winHttpError == ERROR_WINHTTP_TIMEOUT
                            ? "Timed out waiting for RCTailRemote host to update Direct Network settings."
                            : ("Could not communicate with RCTailRemote host (WinHTTP error " +
                               std::to_string(res.winHttpError) + ")."));
        }
        DirectConfig cfg = loadDirectConfig();
        if (setEnabled) cfg.enabled = *setEnabled;
        if (setPort) {
            if (!isValidDirectPort(*setPort))
                return fail("Direct port must be between 1024 and 65535 (excluding 7443 and 17581).");
            cfg.port = static_cast<uint16_t>(*setPort);
        }
        if (rotateToken || (cfg.enabled && cfg.token.empty())) {
            std::string tokErr;
            cfg.token = generateDirectToken(&tokErr);
            if (cfg.token.empty()) return fail(tokErr.empty() ? "Failed to generate random token" : tokErr);
        }
        std::string saveErr;
        if (!saveDirectConfig(cfg, &saveErr)) {
            return fail(saveErr.empty() ? "Could not save Direct Network settings." : saveErr);
        }
        std::fprintf(stdout, "Direct:   %s (port %d; starts on next `rctailremote start`)\n",
                     cfg.enabled ? "enabled" : "disabled", cfg.port);
        if (cfg.enabled && !cfg.token.empty()) {
            auto ifaces = listDirectInterfaces();
            if (!ifaces.empty()) {
                std::fputs("URLs:\n", stdout);
                for (const auto& iface : ifaces) {
                    auto u = directShareURL(iface.address, cfg.port, cfg.token);
                    std::fprintf(stdout, "  - %s\n", u.c_str());
                }
            }
        }
        std::fflush(stdout);
        return 0;
    }

    auto parsed = JsonDoc::parse(res.body);
    if (res.status != 200 || !parsed.isObject()) {
        std::string err = parsed.isObject() ? parsed.root().str("error") : "";
        return fail(err.empty() ? "Could not update Direct Network settings." : err);
    }
    bool enabled = parsed.root().boolean("enabled", false);
    int port = parsed.root().i32("port", int(DirectConfig::kDefaultPort));
    std::fprintf(stdout, "Direct:   %s (port %d)\n", enabled ? "enabled" : "disabled", port);
    if (enabled && parsed["urls"].isArray() && parsed["urls"].size() > 0) {
        std::fputs("URLs:\n", stdout);
        parsed["urls"].forEachArray([](JsonVal u) {
            if (u.isString()) std::fprintf(stdout, "  - %s\n", u.str().c_str());
        });
    }
    std::fflush(stdout);
    return 0;
}

int runDisplay(const std::vector<std::string>& args) {
    if (args.size() < 3) {
        return fail("Usage: rctailremote display <add|remove> [--width W] [--height H] [--hidpi]");
    }
    const auto& action = args[2];
    if (action == "remove") {
        auto res = localApi(L"DELETE", L"/api/displays/virtual", {}, 15000);
        if (res.status == 0) {
            return fail("RCTailRemote is not running. Run `rctailremote start` first.");
        }
        auto parsed = JsonDoc::parse(res.body);
        if (res.status != 200) {
            std::string err = parsed.isObject() ? parsed.root().str("error") : "";
            return fail(err.empty() ? "Could not remove virtual display." : err);
        }
        std::fputs("Display:  removed\n", stdout);
        std::fflush(stdout);
        return 0;
    }
    if (action != "add") {
        return fail("Unknown display action `" + action + "`. Expected `add` or `remove`.");
    }

    int width = 1920, height = 1080;
    bool hiDPI = false;
    for (size_t i = 3; i < args.size(); ++i) {
        if (args[i] == "--hidpi") { hiDPI = true; continue; }
        if ((args[i] == "--width" || args[i] == "--height") && i + 1 < args.size()) {
            const bool isW = (args[i] == "--width");
            int val = parseIntStrict(args[++i]).value_or(0);
            if (val < 640 || val > 32768) {
                return fail("Invalid display dimension. Expected an integer between 640 and 32768.");
            }
            if (isW) width = val; else height = val;
        } else {
            return fail("Unknown option `" + args[i] + "`.");
        }
    }

    auto payloadDoc = MutJsonDoc::object();
    payloadDoc.root().set("width", width).set("height", height).set("hiDPI", hiDPI);
    auto res = localApi(L"POST", L"/api/displays", payloadDoc.dump(), 15000);
    if (res.status == 0) {
        return fail("RCTailRemote is not running. Run `rctailremote start` first.");
    }
    auto parsed = JsonDoc::parse(res.body);
    if (res.status != 200 || !parsed.isObject()) {
        std::string err = parsed.isObject() ? parsed.root().str("error") : "";
        return fail(err.empty() ? "Could not create virtual display." : err);
    }
    std::fprintf(stdout, "Display:  %dx%d (%dx%d px)\n",
                 parsed.root().i32("width", width), parsed.root().i32("height", height),
                 parsed.root().i32("pixelWidth", width), parsed.root().i32("pixelHeight", height));
    std::fflush(stdout);
    return 0;
}

int runWake(const std::vector<std::string>& args) {
    std::string target;
    std::string broadcastOverride;
    for (size_t i = 2; i < args.size(); ++i) {
        const auto& arg = args[i];
        if (arg == "--broadcast") {
            if (i + 1 >= args.size()) return fail("Missing IPv4 address after --broadcast.");
            broadcastOverride = args[++i];
        } else if (arg == "--help" || arg == "-h") {
            std::fputs("Usage: rctailremote wake <peer|mac> [--broadcast <ip>]\n", stdout);
            std::fflush(stdout);
            return 0;
        } else if (!arg.empty() && arg[0] == '-') {
            return fail("Unknown flag: " + arg);
        } else if (target.empty()) {
            target = arg;
        } else {
            return fail("Unexpected argument: " + arg);
        }
    }
    if (target.empty()) {
        return fail("Usage: rctailremote wake <peer|mac> [--broadcast <ip>]");
    }
    if (!broadcastOverride.empty() && !wol::isValidBroadcastIPv4(broadcastOverride)) {
        return fail("Invalid broadcast IPv4 address: " + broadcastOverride);
    }

    auto cached = wol::findCachedPeer(target);
    auto targetInterfaces = wol::resolveInterfaces(target, cached ? &*cached : nullptr);
    auto rawMac = wol::normalizeMac(target);
    if (targetInterfaces.empty()) {
        if (rawMac) {
            std::string err;
            if (!wol::sendMagicPacket(*rawMac, broadcastOverride, &err)) {
                return fail(err.empty() ? "Could not send Wake-on-LAN packet." : err);
            }
            std::fprintf(stdout, "Wake packet sent via %s (%s).\n", deviceName().c_str(), rawMac->c_str());
            std::fflush(stdout);
            return 0;
        }
        return fail("No cached MAC address found for '" + target +
                    "'. Run `rctailremote status` while the peer is online first, or pass a MAC address (XX:XX:XX:XX:XX:XX).");
    }

    std::vector<TailnetPeer> onlinePeers;
    const auto localLans = wol::activeLanInterfaces();
    bool hasLocalMatch = false;
    for (const auto& iface : targetInterfaces) {
        if (wol::matchesSubnet(localLans, iface.subnet, iface.ip)) {
            hasLocalMatch = true;
            break;
        }
    }
    if (!hasLocalMatch) {
        auto ts = readTailnet();
        if (ts.ok()) {
            onlinePeers = availableDesktops(ts.net.peers);
        }
    }

    auto wr = wol::wakeInterfaces(targetInterfaces, broadcastOverride, onlinePeers, deviceName());
    if (!wr.ok) {
        return fail(wr.error.empty() ? "Could not send Wake-on-LAN packet." : wr.error);
    }
    std::fprintf(stdout, "Wake packet sent via %s (%s).\n", wr.via.c_str(), wr.mac.c_str());
    std::fflush(stdout);
    return 0;
}

} // namespace

namespace cli {
int fail(const std::string& msg) {
    std::fprintf(stderr, "Error: %s\n", msg.c_str());
    std::fflush(stderr);
    return 1;
}

std::optional<JsonDoc> fetchStatus() {
    auto res = localApi(L"GET", L"/api/status");
    if (res.status != 200) return std::nullopt;
    auto parsed = JsonDoc::parse(res.body);
    if (!parsed.isObject()) return std::nullopt;
    return parsed;
}
} // namespace cli

std::vector<std::string> commandLineArgs() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> out;
    if (argv) {
        out.reserve(argc);
        for (int i = 0; i < argc; ++i) out.push_back(utf8(argv[i]));
        LocalFree(argv);
    }
    return out;
}

int runLog(const std::vector<std::string>& args) {
    size_t count = 50;
    if (args.size() > 3) return fail("Usage: rctailremote log [N]");
    if (args.size() == 3) {
        size_t parsed = 0;
        const auto& s = args[2];
        auto res = std::from_chars(s.data(), s.data() + s.size(), parsed);
        if (res.ec != std::errc{} || res.ptr != s.data() + s.size() || parsed == 0 || parsed > 100000) {
            return fail("Usage: rctailremote log [N] (1..100000)");
        }
        count = parsed;
    }
    if (serviceManaged()) {
        std::string text;
        if (!AccessLog::readServiceLog(count, text))
            return fail("Cannot read service log. Check the service or request fewer entries.");
        if (text.empty()) std::puts("No access log entries yet.");
        else std::fwrite(text.data(), 1, text.size(), stdout);
        return 0;
    }
    auto lines = AccessLog::shared().tail(count);
    if (lines.empty()) {
        std::puts("No access log entries yet.");
        return 0;
    }
    for (const auto& line : lines) {
        std::puts(line.c_str());
    }
    return 0;
}

int runOpenPanel() {
    auto app = fs::join(executableDirectory(), L"RCTailRemote.exe");
    if (!fs::exists(app)) return fail("Could not locate RCTailRemote.exe.");
    HINSTANCE res = ShellExecuteW(nullptr, L"open", app.c_str(), L"--panel", nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(res) <= 32) return fail("Could not launch RCTailRemote panel.");
    return 0;
}

int runImeCapsLock(const std::vector<std::string>& args) {
    if (args.size() == 2 || (args.size() == 3 && args[2] == "status")) {
        std::printf("CapsLock->IME: %s\n", capsLockSwitchesIme() ? "on" : "off");
        return 0;
    }
    if (args.size() != 3 || (args[2] != "on" && args[2] != "off")) {
        return fail("Usage: rctailremote ime-capslock [on|off|status]");
    }
    const bool enable = (args[2] == "on");
    auto doc = MutJsonDoc::object();
    doc.root().set("capsLockSwitchesIme", enable);
    auto res = localApi(L"POST", L"/api/settings", doc.dump(), 3000);
    if (res.status == 200) {
        std::printf("CapsLock->IME: %s (applied live)\n", enable ? "on" : "off");
        return 0;
    }
    std::string err;
    if (!setCapsLockSwitchesIme(enable, &err)) {
        return fail(err.empty() ? "Could not save setting." : err);
    }
    std::printf("CapsLock->IME: %s (saved)\n", enable ? "on" : "off");
    return 0;
}

std::wstring findInstalledChromium(panel_ui::BrowserFamily family) {
    auto probe = [](const std::wstring& rel) -> std::wstring {
        wchar_t buf[MAX_PATH]{};
        if (ExpandEnvironmentStringsW(rel.c_str(), buf, ARRAYSIZE(buf)) > 0 && fs::exists(buf)) {
            return buf;
        }
        return {};
    };
    switch (family) {
        case panel_ui::BrowserFamily::Chrome:
            for (auto p : {L"%ProgramFiles%\\Google\\Chrome\\Application\\chrome.exe",
                           L"%ProgramFiles(x86)%\\Google\\Chrome\\Application\\chrome.exe",
                           L"%LocalAppData%\\Google\\Chrome\\Application\\chrome.exe"}) {
                if (auto hit = probe(p); !hit.empty()) return hit;
            }
            break;
        case panel_ui::BrowserFamily::Edge:
            for (auto p : {L"%ProgramFiles(x86)%\\Microsoft\\Edge\\Application\\msedge.exe",
                           L"%ProgramFiles%\\Microsoft\\Edge\\Application\\msedge.exe"}) {
                if (auto hit = probe(p); !hit.empty()) return hit;
            }
            break;
        case panel_ui::BrowserFamily::Brave:
            for (auto p : {L"%ProgramFiles%\\BraveSoftware\\Brave-Browser\\Application\\brave.exe",
                           L"%LocalAppData%\\BraveSoftware\\Brave-Browser\\Application\\brave.exe"}) {
                if (auto hit = probe(p); !hit.empty()) return hit;
            }
            break;
        default:
            break;
    }
    return {};
}

int runConnect(const std::vector<std::string>& args) {
    std::string target;
    bool clean = false;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--clean") clean = true;
        else if (args[i] == "--help" || args[i] == "-h") {
            std::puts("Usage: rctailremote connect <peer|url> [--clean]");
            return 0;
        } else if (target.empty()) target = args[i];
        else return fail("Usage: rctailremote connect <peer|url> [--clean]");
    }
    if (target.empty()) return fail("Usage: rctailremote connect <peer|url> [--clean]");

    std::string url;
    if (target.rfind("https://", 0) == 0) {
        url = target;
    } else {
        auto toLow = [](std::string s) {
            for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        };
        const std::string needle = toLow(target);
        if (auto st = fetchStatus(); st && st->isObject()) {
            auto peers = st->root()["peers"];
            if (peers.isArray()) {
                peers.forEachArray([&](JsonVal p) {
                    if (!url.empty()) return;
                    if (toLow(p.str("name")) == needle || toLow(p.str("dns")) == needle) {
                        url = p.str("url");
                    }
                });
            }
        }
        if (url.empty()) {
            if (target.find('.') != std::string::npos) {
                url = "https://" + target + (target.find(':') == std::string::npos ? ":7443" : "");
            } else {
                return fail("Peer '" + target + "' not found. Pass a peer name from `rctailremote status` or an https:// URL.");
            }
        }
    }

    std::wstring browser = panel_ui::resolveAppModeBrowser(L"", findInstalledChromium);
    std::wstring urlW = i18n::toWide(url);
    if (!browser.empty()) {
        std::wstring params = L"--app=\"" + urlW + L"\"";
        if (clean) {
            PWSTR localApp = nullptr;
            if (SUCCEEDED(getKnownFolderPath(FOLDERID_LocalAppData, nullptr, &localApp)) && localApp) {
                std::wstring profileDir = fs::join(fs::join(localApp, L"RCTailRemote"), L"ViewerProfile");
                CoTaskMemFree(localApp);
                fs::createDirectories(profileDir);
                params += L" --user-data-dir=\"" + profileDir + L"\" --disable-extensions";
            }
        }
        HINSTANCE r = ShellExecuteW(nullptr, L"open", browser.c_str(), params.c_str(), nullptr, SW_SHOWNORMAL);
        if (reinterpret_cast<INT_PTR>(r) > 32) return 0;
    }
    HINSTANCE r = ShellExecuteW(nullptr, L"open", urlW.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) <= 32) return fail("Failed to open viewer URL.");
    return 0;
}

bool isCliCommand(const std::vector<std::string>& args) {
    if (args.size() < 2) return false;
    const auto& cmd = args[1];
    return cmd == "start" || cmd == "stop" || cmd == "url" || cmd == "status" ||
           cmd == "update" || cmd == "password" || cmd == "log" || cmd == "open" ||
           cmd == "connect" || cmd == "ime-capslock" ||
           cmd == "direct" || cmd == "display" || cmd == "wake" ||
           cmd == "help" || cmd == "--help" || cmd == "-h";
}

int runCli(const std::vector<std::string>& args, bool attachConsole) {
    if (attachConsole) attachParentConsoleIfNeeded();
    SetConsoleOutputCP(CP_UTF8);
    if (args.size() < 2) {
        printHelp();
        return 0;
    }
    const auto& cmd = args[1];
    if (cmd == "help" || cmd == "--help" || cmd == "-h") {
        printHelp();
        return 0;
    }
    if (cmd == "start") return cli::runStart();
    if (cmd == "stop") return cli::runStop();
    if (cmd == "url") return runUrl();
    if (cmd == "status") return cli::runStatus();
    if (cmd == "update") return runUpdate();
    if (cmd == "password") {
        char record[TR_AUTH_RECORD_CAP]{};
        if (args.size() != 2 || !tr_password_prompt(record)) return 1;
        if (localApi(L"POST", L"/api/password", record).status != 200)
            return fail("Cannot set password. Check that the local host is running.");
        std::puts("Password saved. Existing remote sessions closed.");
        return 0;
    }
    if (cmd == "log") return runLog(args);
    if (cmd == "open") return runOpenPanel();
    if (cmd == "connect") return runConnect(args);
    if (cmd == "ime-capslock") return runImeCapsLock(args);
    if (cmd == "direct") return runDirect(args);
    if (cmd == "display") return runDisplay(args);
    if (cmd == "wake") return runWake(args);
    printHelp();
    return 2;
}
} // namespace tv
