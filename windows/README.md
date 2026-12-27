# RCTailRemote for Windows x64

Ultra-lightweight native Win32/Direct2D/DXGI/Media Foundation/WASAPI remote desktop host for Windows 10/11 x64 over Tailscale HTTPS (`7443`) with mandatory Argon2id password authentication, Tailscale interface socket isolation, and append-only audit logging.

## Host and remote

- **Host · Share this PC** (`호스트 · 이 PC 공유`) shows this PC's link and QR code. Open the link on another device to control this PC.
- **Remote · Control another computer** (`리모트 · 다른 컴퓨터 제어`) lists other computers. Choose **Connect** or open the other computer's HTTPS link in a browser. Use that computer's remote password.
  **Connect** opens the app's own window, which also sends system shortcuts such as `Alt+Tab` and the Windows key to the remote computer. Press `Ctrl+Alt+Shift+Win+Esc` to get the keyboard back.

Both devices need Tailscale on the same tailnet. Only the host needs RCTailRemote. To reverse direction, set up the other computer as a host too. [Connection guide in Korean and English](../macos/Packaging/Connection-Guide.txt)

## Install & Run

From 1.4.14 the program (`RCTailRemote.exe`), the `rctailremote` command, the service, and the settings and log folders carry the RCTailRemote name. Setup moves the password, settings, logs and start-at-login choice over from an older version, and leaves that version running if the new one cannot be set up. The `cokacremote` command is gone, and a taskbar pin to the old program has to be pinned again. Packages with `-local-test` in their name are self-signed test builds.

- **Installer**: Run `RCTailRemote-<version>-windows-x64-setup.exe` (single-file self-extracting setup).
- **Portable**: Extract `RCTailRemote-<version>-windows-x64.zip` and run `RCTailRemote.exe` in your signed-in Windows desktop session.
- **Password (required)**: Set a remote password via the hub window footer (`Set password` / `비밀번호 설정`) or `rctailremote password` before connecting remotely.
- **Remote Unlock (optional)**: Runs as a normal logged-in user app by default. Enable the opt-in **Remote unlock** checkbox in the panel if you need remote access to UAC prompts and the Windows Lock Screen (`Ctrl+Alt+Del` / `SendSAS`).

## Turn the server on or off

The switch next to **Host · Share this PC** in the app window, and **Turn Server Off…** / **Turn Server On** (`서버 끄기…` / `서버 켜기`) in the tray menu, control the server. The app window and the tray icon stay available while the server is off.

- Turning it off ends every remote session. Nobody can connect with RCTailRemote until the server is turned on again at this PC, so do not turn it off remotely unless someone can reach the PC.
- It stays off after a restart, an update, or opening the app again.
- With **Remote unlock** on, the server is the `RCTailRemote` Windows service, and Windows asks for administrator approval. Off means the service is stopped and set to manual start; on sets it back to automatic. Without Remote unlock, no approval is needed.
- Quitting from the tray menu is different. With Remote unlock on, **Quit (server stays on)** closes only the tray icon. Without it, **Quit (also stops the server)** stops the server until the app starts again.
- `rctailremote start` turns the server on. `rctailremote stop` stops it and closes the tray, but does not keep it off: it starts again at the next login or app start.

## Windows CLI

```powershell
rctailremote start [--headless]      # Start host in background (also turns the server switch on)
rctailremote stop                    # Stop host until the next login or app start
rctailremote status                  # Show URL, displays, active sessions, peers
rctailremote url                     # Print Tailscale HTTPS URL
rctailremote password                # Set or change remote password (Argon2id)
rctailremote log [N]                 # Print latest N access log entries (default 50)
rctailremote open                    # Open or focus the Win32 RCTailRemote panel
rctailremote connect <peer|url> [--clean]
                                    # Open peer in Chromium/Edge --app viewer (--clean disables extensions)
rctailremote ime-capslock [on|off|status]
                                    # Toggle MacBook-style Caps Lock -> Hangul/Eng (VK_HANGUL)
rctailremote display add [--width W] [--height H] [--hidpi]
rctailremote display remove
rctailremote wake <peer|mac>
```

## Security & Efficiency Highlights

- **Tailscale WinTun Socket Binding**: Media UDP sockets bind outbound traffic (`IP_UNICAST_IF` / `IPV6_UNICAST_IF`) and verify inbound datagrams (`WSARecvMsg` + `IP_PKTINFO`/`IPV6_PKTINFO`) against the active Tailscale adapter index, dropping spoofed packets arriving on Wi-Fi/Ethernet.
- **Audit Access Log**: The desktop host writes to `%LOCALAPPDATA%\RCTailRemote\Logs\access.log`. Remote unlock runs the host as SYSTEM and writes to `%ProgramData%\RCTailRemote\Logs\access.log`. In service mode, `rctailremote log [N]` and the tray menu read the running host through the authenticated loopback API. The tray shows the latest 200 entries in memory. The service log remains restricted to SYSTEM and administrators.
- **Hardware & Zero-Overhead Pipeline**: Zero idle background polling wakeups, Windows 11 EcoQoS bypass (`ThreadPowerThrottling` disabled + `THREAD_PRIORITY_HIGHEST`) on active RTC/WASAPI threads, 2048-slot TailRTC TX slab, 1200-byte Opus audio ceiling, D3D11 SRV caching, zero-allocation SW NV12 buffer reuse, SEH-guarded WGC fallback, Direct2D software render target fallback, and headless/mouseless cursor visibility.

## Command-Line Build & Tests

Requires PowerShell, Visual Studio C++ Build Tools (2022 or newer), and Windows 10/11 SDK. CMake and Ninja bundled with Visual Studio Build Tools are discovered automatically. No Python, MSYS2, MinGW, or FFmpeg toolchain is required (packaging uses Node.js + built-in Windows `tar.exe` when Python 3 is not installed).

```powershell
# Build host + all Windows C++ unit tests
.\windows\build.ps1 -Architecture x64 -Version 1.4.14 -Cache .\.build -UnitTests
ctest --test-dir .\.build\build-x64 -C Release --output-on-failure

# Local testing only
.\windows\release.ps1 -Architecture x64 -Version 1.4.14 -Cache .\.build -LocalTestSign -OutputDir .\dist\local-test

# Public release with a CA-issued Windows code signing certificate
.\windows\release.ps1 -Architecture x64 -Version 1.4.14 -Cache .\.build -SignThumbprint $env:SIGN_THUMBPRINT
```

Local test signing requires PowerShell 7.2 or later. Local test packages include `-local-test` in the filename. The temporary certificate is never added to the trusted root store. A test signature does not establish publisher trust on other PCs. Public releases require a trusted certificate in the current user’s personal store and a timestamp.

The `test_acl_refresh` and `test_service_junction` integration tests need persistent DACL changes and permission to create junctions. CTest reports missing capabilities as skipped locally. CI treats either missing capability as a failure.
