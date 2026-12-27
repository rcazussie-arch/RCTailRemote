# Security Policy

## Security Model

RCTailRemote is designed around peer-to-peer, end-to-end encrypted remote access:

- **Tailscale mode (default)**: All signaling and media run directly over your private Tailscale WireGuard tailnet via Tailscale Serve HTTPS (`7443`) and WebRTC DTLS/SRTP, with no third-party relay servers and no RCTailRemote account.
- **Nothing listens on any other network**: the web and control service listens on the loopback address only and is reached through Tailscale Serve, whose requests are checked to come from the Tailscale process. The media socket of each session is tied to the Tailscale network interface (`IP_BOUND_IF` on macOS; `IP_UNICAST_IF`/`IPV6_UNICAST_IF` plus `WSARecvMsg` `IP_PKTINFO`/`IPV6_PKTINFO` ingress verification on Windows), so packets arriving on Wi-Fi, Ethernet or another VPN are dropped even if their source IP is forged. If the socket cannot be tied to that interface, the session is refused rather than opened on all interfaces. Requests arriving through Tailscale Funnel are refused.
- **Remote password**: Every remote connection must enter a host password before it can view the screen, send input, use the clipboard, or transfer files. Set it on the host from the footer of the RCTailRemote hub window, from the menu bar, or with `cokacremote password`; until one is set, remote access is refused.
  - The host stores only an Argon2id verifier (64 MiB, 3 passes), never the password, in `settings.json`. Passwords are 8 to 1024 bytes.
  - A successful login issues a random 256-bit session token that lives only in the page's memory, is bound to the caller's tailnet address, expires after 2 minutes without contact or 12 hours in total, and is revoked on logout. Reloading the page or opening another tab asks for the password again.
  - Changing the password closes every remote session. Five wrong passwords from one address start an increasing wait (up to 64 seconds); 25 across all addresses apply the wait to everyone.
  - Without a password, tailnet peers can still read `GET /api/device` (device name, type, LAN interface addresses used for Wake-on-LAN) use `/api/control-state` (which only reports or ends the caller's own sessions), and `POST /api/wake` (which makes this host send a Wake-on-LAN packet on its own LAN). Other RCTailRemote hosts need these for peer discovery, reverse control, and relayed wake. The static web UI files are also served without a password.
  - **Direct Mode is disabled**, because it would carry the password over plain HTTP. The description below applies to upstream TailRemote builds only.
- **Direct Mode (LAN / VPN)**: Serves the web UI, authentication, and signaling over plain HTTP (no built-in TLS) using a host-generated access token, per-IP rate limiting, and `HttpOnly`/`SameSite` session cookies, with WebRTC DTLS/SRTP for media and data. Because HTTP authentication and WebRTC signaling are unencrypted, an active or passive attacker on an untrusted LAN can intercept the access token or session cookie, or perform a man-in-the-middle attack on signaling SDP (including DTLS fingerprints). Use Direct Mode only on a trusted private LAN or inside an encrypted VPN/mesh tunnel, and never expose the Direct Mode port to the public internet or untrusted networks.
- **Nothing runs as root**: the host is an ordinary app of the logged-in user. Versions up to 1.4.8 could install a root daemon (Remote Unlock) and a root copy of the host for the login window; this version removes both when it starts, and says so if it could not. Their old log, if any, stays in `/Library/Logs/CokacRemote` (delete it with `sudo rm -r /Library/Logs/CokacRemote`).

## Access Log (macOS & Windows)

Read access records with `cokacremote log [N]` (`rctailremote log [N]` on Windows) or **Open Access Log** in the Windows tray. The macOS host writes to `~/Library/Logs/CokacRemote/access.log`. Windows stores desktop logs in `%LOCALAPPDATA%\RCTailRemote\Logs\access.log` and service logs in `%ProgramData%\RCTailRemote\Logs\access.log`. The Windows service exposes recent records only through a local request authenticated with the host management key. If the service cannot be reached, its log viewer reports an error.

- **Recorded**: the host starting; each sign-in that worked (`login-ok`) or failed (`login-failed`); attempts refused while too many wrong passwords are being counted (`login-blocked`) or because no password is set (`login-refused`); sign-outs; password changes; connections that passed the password check but could not be started (`session-failed`, with the reason); and each remote session starting and ending, with its length and, when it was closed because the sign-in ended, the reason. Each line has the local time and the other device's tailnet address, and for sessions its Tailscale name.
- **Never recorded**: passwords (right or wrong), session tokens, anything shown on the screen or typed, clipboard contents, and file names.
- **Storage**: macOS uses a `0600` file inside a `0700` directory. Windows uses file access controls for the host account, SYSTEM and administrators. At about 1 MB the host rotates the file to a timestamped name such as `access.log.20261220-213005-123`. Archives stay on the host until removed. The log command reads across rotations.
- **Repeated attempts are counted, not listed**: a sign-in attempt that fails or is refused can be made without limit by any device on the tailnet, so only the first from an address is written at once; while they continue, one line a minute gives their number (`login-blocked peer=... repeated=412 within=60s`). Otherwise such attempts could make the log grow without limit. Sign-ins that worked, sign-outs and sessions are always written one by one.
- **Limits**: someone with access to your user account on the host can read, edit or delete the file, so it is evidence against remote intruders, not against a compromised host. Requests that never try to sign in, such as a peer listing this device, are not recorded.

## Platform Coverage

RCTailRemote supports both **macOS** (Apple Silicon) and **Windows** (x64). On Windows, the host runs as an ordinary logged-in user process by default; an opt-in **Remote unlock** Windows Service is available only when explicitly enabled to allow remote interaction with UAC prompts and the Windows Lock Screen.

## Releases, Updates & Privacy

- RCTailRemote has no update feed. Check [RCTailRemote releases](https://github.com/rcazussie-arch/RCTailRemote/releases) manually. Windows packages marked `local-test` are self-signed test builds. The macOS release script requires a Developer ID signature and notarization.
- RCTailRemote collects zero telemetry, analytics, or user data. All video, audio, and input stays peer-to-peer on your own network.

## Reporting a Vulnerability

Please do not report security vulnerabilities through public issues. Use **[GitHub Private Vulnerability Reporting](https://github.com/rcazussie-arch/RCTailRemote/security/advisories/new)** on this repository, and include a clear description, the impact, and steps to reproduce. Do not attach memory dumps to public issues; they can contain clipboard contents or session data.

If the problem also exists in upstream TailRemote, please report it there as well: `https://github.com/LewisOrton/tailremote/security`.

## Security Acknowledgments (upstream TailRemote)

Thanks to the following community members for responsibly reporting security improvements:

- **v2.3.0**: @ATTILA-KRB, @BenjaminJornet, @gavinmcfall, @imateusdev, @Laertees, @Liam-G, @sancri430-dev, @stilwellj1983, @sudoBrandino
