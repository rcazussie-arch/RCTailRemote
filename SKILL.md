---
name: cokacremote
description: Autonomously install, configure networking, start, inspect, and troubleshoot RCTailRemote remote desktop host via CLI.
---

# RCTailRemote Agent Skill

RCTailRemote is an AGPL-3.0 remote desktop host based on [TailRemote](https://github.com/LewisOrton/tailremote) by Lewis Orton via [CokacRemote](https://github.com/kstost/cokactail). On Mac only the displayed name changed. On Windows the command is `rctailremote`; read `cokacremote` below as that. Install the host on the computer being controlled. The remote uses a browser on the same Tailscale network and the host’s remote password. See the [connection guide](macos/Packaging/Connection-Guide.txt).

## Principles
- **Reply in the user’s language.** Check which computer is the host first. For Windows 10/11 x64 hosts follow [the Windows guide](windows/README.md). The Mac instructions below apply to Apple Silicon with macOS 13 or later. A device used only as a remote needs no host installation.
- **Be fully agentic**: Install, configure, verify, and troubleshoot autonomously. Ask the user only for account login, OS permission prompts, or network choice.
- **ELI5 when needed**: Explain in one sentence that RCTailRemote has no relay server, so remote access uses Tailscale, a free private "virtual LAN cable".

## 1. Network
- RCTailRemote works over **Tailscale only** (free personal tier, automatic HTTPS). Direct Network (LAN / other VPNs) is disabled in this fork because it would carry the password over plain HTTP.
- Set up Tailscale on the host yourself and remind the user to sign the viewing device into the same tailnet.

## 2. Install & Configure
- **macOS**: when available, download `RCTailRemote-<version>-arm64.dmg` and `SHA256SUMS.txt` from `https://github.com/rcazussie-arch/RCTailRemote/releases`, verify the SHA-256 checksum and the code signature (`codesign --verify --deep --strict`, `spctl -a -t open --context context:primary-signature`), and abort if either fails. If no Mac build is published, build from source with `./macos/install.sh` (Swift 5.10+).
- Install `CokacRemote.app` to `/Applications` and symlink `CokacRemote.app/Contents/MacOS/CokacRemote` onto `PATH` as `cokacremote`.
- **After a restart** the Mac can be reached only once someone has logged in at it. A locked Mac can be unlocked remotely by typing the account password.
- **Access log**: `cokacremote log [N]` prints recent sign-ins (worked, failed, blocked) and remote sessions with the peer's tailnet address; use it when the user asks who connected or suspects password guessing. The file is `~/Library/Logs/CokacRemote/access.log`.
- Discover commands via `cokacremote --help`, read its plain-text `Key: Value` output directly, and never hand-edit `settings.json`.
- Start host, add a HiDPI virtual display on a headless Mac if `Displays` is `0`, and verify `cokacremote status`.
- **Set the remote password (required)**: remote access is refused until the host has one. Have the user set it in the hub window footer or run `cokacremote password` in a terminal (it prompts twice without echo; at least 8 characters). Never choose, type, log, or store the password yourself.
- **Wake-on-LAN**: Run `cokacremote wake <peer|mac>` (optional `--broadcast <ip>`) to wake a sleeping peer by Tailnet name or MAC address; if this machine is on a different network, RCTailRemote automatically relays `POST /api/wake` over Tailscale HTTPS via any online RCTailRemote peer on the target's LAN.

## 3. Handoff (Never Stop at "Installed")
- **Open the desktop window** (`open -a CokacRemote`) so the user sees the QR code, status, and built-in `Grant` / `Open Console` buttons (prefer these over manual System Settings walkthroughs).
- Share the ready URL/QR and explain the viewer's network requirement:
  - **Tailscale**: Install **Tailscale** (same account), then open URL/QR in any browser and enter the remote password; no RCTailRemote app needed.
- Mention launch-at-login is automatic and that Stream modes in the viewer are **`Maxxing`** (formerly `Auto`) and **`Data Saver`**.

## 4. Troubleshooting (Diagnostics / Lag / Relay / Direct)
- **Start with `cokacremote status`**: It prints self-describing `Key: Value` diagnostics (OS/codecs, active capture/encoder/ICE/frame state, errors). Inspect it directly before hunting OS logs.
- **Tailscale**: Lag, a relay dot (`━━━ • ━━━`) on the browser viewer's top grab-handle, or **Advanced & Diagnostics -> Connection** = `DERP (<region>)` means relayed traffic. Run `cokacremote status` (`Hints`, `Sessions`, `Peers`), `tailscale status`, and `tailscale netcheck` (`direct` vs `relay:`, IPv6, `MappingVariesByDestIP`).
- **`Copy for AI` diagnostics & Stream modes**: The viewer's **Copy for AI** button includes a compact WebRTC transport stats summary (`rxBytes`, `decFrames`, `pair`, `local`, `remote` - with no IPs, ports, or tokens) to speed up triage. If the user is on a constrained or metered link, suggest switching the Stream mode from **`Maxxing`** (formerly `Auto`) to **`Data Saver`**.
- **Keyboard & touch input mapping (source of truth)**: For exact keycode, modifier, shortcut, or touch-gesture behavior, check these files in the matching RCTailRemote source revision: `web/input.js`, `web/input-touch.js`, and `macos/Sources/CokacRemote/Platform/PlatformInput.swift`.
- **Page loads but ICE stalls at `checking`**: Web UI/signaling uses `tcp:7443`, while WebRTC media uses ephemeral peer-to-peer UDP (`udp:*`). Check restrictive Tailscale ACLs/grants or host firewall rules and allow viewer-to-host `tcp:7443` + `udp:*` (or Direct-mode TCP + WebRTC UDP).
- **Network safety**: Ask before changing firewall, proxy/VPN routing, or router settings; only modify router/network settings on personal/home networks (never corporate/managed policies), and scope firewall rules to the CokacRemote binary or required ports rather than blanket opens. Change one setting at a time after noting its previous value; if connectivity or an existing VPN breaks, revert immediately and stop.
- Fix in order (do local fixes before asking the user to open router UI):
  1. **Proxy / TUN / VPN conflict**: Inspect active system proxies, virtual TUN interfaces, outbound firewalls, or competing VPNs that may intercept or double-tunnel mesh traffic. Bypass the mesh/VPN process and route its virtual subnet + UDP port directly (Tailscale: `100.64.0.0/10`, `fd7a:115c:a1e0::/48`, UDP `41641`, may float).
  2. **IPv6**: Check `tailscale netcheck` / OS interface IPv6; enable locally if off. If no LAN IPv6 prefix, detect default gateway, open router admin, and help enable IPv6 to bypass double NAT/CGNAT.
  3. **Router UPnP / NAT-PMP**: Check `UPnP` / `PMP` / `PCP` and `MappingVariesByDestIP`. If still Hard NAT without IPv6, share router gateway URL + host LAN IP (for `UDP 41641` or VPN listen port), open router admin, and help enable UPnP / NAT-PMP.
- Re-run `cokacremote status` and the VPN CLI (`tailscale status` / `wg show` / etc.) to confirm direct P2P.

### Browser extensions interfering with the viewer
RCTailRemote reuses your Chromium browser in `--app=` mode for instant startup and low memory usage. If a browser extension (e.g. Vimium, Dark Reader, overlay tools) interferes with shortcuts or rendering:
- Open `chrome://extensions` -> extension **Details** -> **Site access** -> switch to **On click** (or exclude `*.ts.net` / your LAN IP).
- Alternatively, open the viewer URL in a clean Guest window or dedicated browser profile.

## 5. Escalating Suspected Code Bugs
- If local environment, network, proxy, firewall, and OS permission checks all pass and the failure still looks like a bug in RCTailRemote itself:
  1. **Ask before reading source (read-only diagnosis only)**: Offer the user two clear choices: (a) **Support development** by letting you read the relevant files from `https://github.com/rcazussie-arch/RCTailRemote` via GitHub raw/API (static analysis only, no cloning) solely to pinpoint the suspected file/code location, or (b) **file the redacted bug report right now** (faster, fewer tokens). Only inspect source if the user agrees, and **never** clone, build, or write/attach code patches, diffs, or suggested code implementations.
  2. **Prepare a redacted bug report**: Focus on clear reproduction steps, a minimal test case when applicable, exact error text, OS/arch, RCTailRemote version, viewer device/browser, relevant `cokacremote status` diagnostics, suspected code location (if investigated), and desired behavior/direction (never code fixes or patches). **Always redact** private/LAN/public IPs, Tailnet DNS names, emails, and Direct Network `?token=` secrets as `<redacted>`. **Never attach `.dmp` process/memory dumps or public cloud-drive dump links to public GitHub issues**.
  3. **Route submission by user type**:
     - **Developers / GitHub users**: Prepare the report for [RCTailRemote issues](https://github.com/rcazussie-arch/RCTailRemote/issues). Only submit it with explicit permission.
     - **Other users**: Give them the redacted report for the RCTailRemote maintainer.
