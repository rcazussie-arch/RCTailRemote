# RCTailRemote

[한국어 설명](README.ko.md) · [Download](https://github.com/rcazussie-arch/RCTailRemote/releases/latest) · [Changes](CHANGELOG.md)

Remote desktop for **macOS** and **Windows (x64)** over your own Tailscale network. Install it on the computer you want to control, set a password, and connect from the app on another Mac or PC, or from any browser.

**Original project: [TailRemote](https://github.com/LewisOrton/tailremote)** by Lewis Orton and the TailRemote contributors. RCTailRemote builds on the [CokacRemote fork](https://github.com/kstost/cokactail) of TailRemote v2.3.1. This independent fork retains the original AGPL-3.0 license, copyright notices and commit history. See [NOTICE.md](NOTICE.md) for attribution and [CHANGELOG.md](CHANGELOG.md) for earlier releases.

From 1.4.14 the program, command, service and folders are named RCTailRemote on Windows and Mac. Versions up to 1.4.13 were installed as CokacRemote: uninstall them first, then install this one and set the password again. Settings are not carried over.

## Which computer needs the app?

Install RCTailRemote on the **host**, the computer whose screen you want to control. On the **remote**, the device in your hands, a browser is enough. With RCTailRemote installed there too, the remote screen opens in the app's own window, which also sends system shortcuts. Connect both devices to the same Tailscale network.

| Remote (app or browser) | Host (install RCTailRemote here) |
| --- | --- |
| MacBook | Windows PC |
| Windows PC | Mac mini |
| Windows PC | Another Windows PC |
| Mac | Another Mac |

For access in both directions, set up each computer as a host. Always use the destination's HTTPS address and remote password. [한국어 연결 안내 / Connection guide](macos/Packaging/Connection-Guide.txt)

## What this fork changes

- **A remote password is required.** Every remote connection must enter a password set on the host before it can see the screen, send input, use the clipboard or transfer files. Until one is set, remote access is refused. Details and limits are in [SECURITY.md](SECURITY.md).
- **An access log.** Run `rctailremote log` to see sign-ins and session start and end times. The host writes to `~/Library/Logs/RCTailRemote/access.log` on macOS, `%LOCALAPPDATA%\RCTailRemote\Logs\access.log` on Windows, or `%ProgramData%\RCTailRemote\Logs\access.log` in Windows service mode.
- **Tailscale only.** Direct Network (LAN / other VPN) mode is disabled, because it would carry the password over plain HTTP. Media UDP sockets are bound directly to the Tailscale interface (`IP_BOUND_IF` on macOS, `IP_UNICAST_IF` + `WSARecvMsg` `IP_PKTINFO`/`IPV6_PKTINFO` on Windows).
- **No auto-update.** The host never contacts an update server. Check [RCTailRemote releases](https://github.com/rcazussie-arch/RCTailRemote/releases) for published builds.
- **Locale packs are served by the host** instead of a CDN.
- **macOS & Windows x64 hosts.** Supports Apple Silicon macOS 13+ and Windows 10/11 x64 (pure Win32/Direct2D/DXGI/WMF/WASAPI, zero third-party DLLs).
- **Its own identifiers** (command `rctailremote`, bundle identifier `io.github.rcazussie-arch.rctailremote`) so it does not collide with, or pass for, the original.

Upstream's native iOS, Android and Steam apps are not expected to work with this fork, since they do not know the password step. Use a browser.

## The app's own window

Choose a computer in the app (**My Devices** on a Mac, **Remote · Control another computer** on Windows) and its screen opens in a window of the app instead of a browser.

| | Mac (since 1.4.14) | Windows (since 1.4.13) |
| --- | --- | --- |
| Goes to the remote computer | `Command-Tab`, `Command-Space`, `Command-Q`, `Control`-arrows, screenshots, F1 to F12 | Windows key, `Alt+Tab`, `Alt+F4`, `Ctrl+Esc`, `Print Screen` |
| Gives the keyboard back | `Control-Option-Shift-Command-Esc` | `Ctrl+Alt+Shift+Win+Esc` |
| Settings | **Remote Screen** in the menu bar | Right-click the title bar |
| Needs | Accessibility permission | Microsoft Edge WebView2 |

Copied text is shared both ways without a paste key, starting with what is on your clipboard when you connect. Text that a password manager marks as private is not sent, but a password you copy yourself is. You can turn sharing off in the same menu. Images need the paste key. In the Mac window, files sent from the remote computer cannot be downloaded yet; choose **Open in Browser** for that.

## Download

Get the [latest release](https://github.com/rcazussie-arch/RCTailRemote/releases/latest) or build it yourself as described below. The packages carry no paid certificate: the Windows files (`local-test`) are self-signed and the Mac file (`not-notarized`) is not notarized by Apple, so both systems warn when you first open them. Compare the SHA-256 sums on the release page.

## Build

```sh
# macOS (Swift 5.10+ / Xcode Command Line Tools)
./macos/install.sh
open ~/Applications/RCTailRemote.app
```

```powershell
# Windows x64 (Visual Studio C++ Build Tools + Windows 10/11 SDK + Ninja/CMake)
.\windows\build.ps1 -Architecture x64 -Version 1.4.14
.\windows\release.ps1 -Architecture x64 -Version 1.4.14 -LocalTestSign -OutputDir .\dist\local-test
```

See [docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) for signing and tests.

## Use

1. Install [Tailscale](https://tailscale.com) on the host and on the device you will connect from, signed in to the same tailnet.
2. On the host, start RCTailRemote and set a remote password in the window footer or with `rctailremote password`. On a Mac host, grant Screen Recording and Accessibility.
3. Open the address shown in the hub window (`https://<host>.<tailnet>.ts.net:7443`) in a browser on the other device, or choose the host in the RCTailRemote app there, and enter the password.

```sh
rctailremote start                  # Start the host and print its address
rctailremote password               # Set or change the remote password
rctailremote log [N]                # Show recent sign-ins and remote sessions
rctailremote status                 # Address, displays, permissions, sessions and peers
rctailremote open                   # (Windows) Open or focus the desktop panel
rctailremote connect <peer> --clean # (Windows) Open peer in extension-free --app window
rctailremote ime-capslock on|off    # (Windows) Toggle MacBook-style Caps Lock -> 한/영
rctailremote stop                   # Stop the host
```

The host starts when you log in, so a Mac that has just restarted can be reached only after someone has logged in at its keyboard. A Mac that is merely locked can be reached and unlocked remotely.

On Windows, the app window and the tray menu have a switch that turns the server off and keeps it off, also after a restart. See [windows/README.md](windows/README.md#turn-the-server-on-or-off).

## Platform support

RCTailRemote supports **macOS** (Apple Silicon, macOS 13.0 or later) and **Windows** (x64, Windows 10/11). See [windows/README.md](windows/README.md) for Windows build, installer, and CLI details. The device you connect from can be anything with a browser and Tailscale, including Windows, macOS, Linux, iOS and Android.

## Disclaimer

RCTailRemote is provided free of charge, "AS IS", without warranty of any kind, either express or implied. The software may contain bugs, errors, security vulnerabilities, or other defects and is not guaranteed to operate correctly, reliably, or securely under all circumstances.

**Use this software entirely at your own risk.**

To the maximum extent permitted by applicable law, the developers and contributors shall not be held liable for any damages or losses arising from the use of or inability to use this software, including but not limited to data loss, data corruption, privacy breaches, unauthorized access, unintended remote actions, system failures, financial losses, business interruptions, or any other direct, indirect, incidental, or consequential damages.

Users are responsible for maintaining appropriate backups, implementing adequate security measures, and ensuring that the software is suitable for their intended use.

## License

[AGPL-3.0](LICENSE). Third-party notices are in [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md). If you run a modified version that others connect to, section 13 of the license requires you to offer them its source; the connection screen links to this repository for that purpose, so change that link if you fork this in turn.
