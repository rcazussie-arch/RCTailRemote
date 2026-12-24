# Windows Host (`CokacRemote` x64)

Ultra-lightweight native Win32/Direct2D/DXGI/Media Foundation/WASAPI remote desktop host for Windows 10/11 x64 over Tailscale HTTPS (`7443`) with mandatory Argon2id password authentication, Tailscale interface socket isolation, and append-only audit logging.

## Install & Run

- **Installer**: Run `CokacRemote-1.4.10-windows-x64-setup.exe` (`< 500 KB` single-file self-extracting setup).
- **Portable**: Extract `CokacRemote-1.4.10-windows-x64.zip` and run `CokacRemote.exe` in your signed-in Windows desktop session.
- **Password (required)**: Set a remote password via the hub window footer (`Set password` / `비밀번호 설정`) or `cokacremote password` before connecting remotely.
- **Remote Unlock (optional)**: Runs as a normal logged-in user app by default. Enable the opt-in **Remote unlock** checkbox in the panel if you need remote access to UAC prompts and the Windows Lock Screen (`Ctrl+Alt+Del` / `SendSAS`).

## Windows CLI

```powershell
cokacremote start [--headless]      # Start host in background
cokacremote stop                    # Stop host
cokacremote status                  # Show URL, displays, active sessions, peers
cokacremote url                     # Print Tailscale HTTPS URL
cokacremote password                # Set or change remote password (Argon2id)
cokacremote log [N]                 # Print latest N access log entries (default 50)
cokacremote open                    # Open or focus the Win32 CokacRemote panel
cokacremote connect <peer|url> [--clean]
                                    # Open peer in Chromium/Edge --app viewer (--clean disables extensions)
cokacremote ime-capslock [on|off|status]
                                    # Toggle MacBook-style Caps Lock -> Hangul/Eng (VK_HANGUL)
cokacremote display add [--width W] [--height H] [--hidpi]
cokacremote display remove
cokacremote wake <peer|mac>
```

## Security & Efficiency Highlights

- **Tailscale WinTun Socket Binding**: Media UDP sockets bind outbound traffic (`IP_UNICAST_IF` / `IPV6_UNICAST_IF`) and verify inbound datagrams (`WSARecvMsg` + `IP_PKTINFO`/`IPV6_PKTINFO`) against the active Tailscale adapter index, dropping spoofed packets arriving on Wi-Fi/Ethernet.
- **Audit Access Log**: Append-only log at `%LOCALAPPDATA%\CokacRemote\Logs\access.log` (protected with user/SYSTEM-only DACL), lossless 1 MB timestamped rotation, 60-second repeated-attempt counting, accessible via `cokacremote log [N]` or the System Tray menu (`Open Access Log` / `접속 기록 열기`).
- **Hardware & Zero-Overhead Pipeline**: Zero idle background polling wakeups, Windows 11 EcoQoS bypass (`ThreadPowerThrottling` disabled + `THREAD_PRIORITY_HIGHEST`) on active RTC/WASAPI threads, 2048-slot TailRTC TX slab, 1200-byte Opus audio ceiling, D3D11 SRV caching, zero-allocation SW NV12 buffer reuse, SEH-guarded WGC fallback, Direct2D software render target fallback, and headless/mouseless cursor visibility.

## Command-Line Build & Tests

Requires PowerShell, Visual Studio C++ Build Tools (2022 or newer), and Windows 10/11 SDK. CMake and Ninja bundled with Visual Studio Build Tools are discovered automatically. No Python, MSYS2, MinGW, or FFmpeg toolchain is required (packaging uses Node.js + built-in Windows `tar.exe` when Python 3 is not installed).

```powershell
# Build host + all Windows C++ unit tests
.\windows\build.ps1 -Architecture x64 -Version 1.4.10 -Cache .\.build -UnitTests
ctest --test-dir .\.build\build-x64 -C Release --output-on-failure

# Build release ZIP + <500 KB single-file setup.exe
.\windows\release.ps1 -Architecture x64 -Version 1.4.10 -Cache .\.build
```
