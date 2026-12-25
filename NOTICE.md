# Notice

## RCTailRemote

RCTailRemote is based on TailRemote by Lewis Orton and the TailRemote contributors, via the CokacRemote fork (<https://github.com/kstost/cokactail>). RC modifications began in December 2026 and include Windows host reliability fixes, packaging changes, and the RCTailRemote name. The original and intermediate notices follow. This independent project is distributed under AGPL-3.0.

    RCTailRemote    Copyright (C) 2026 RCTailRemote Contributors (modifications)

RCTailRemote is not affiliated with or endorsed by the authors of TailRemote or
CokacRemote. The exact RC changes are the commits after `c3b677f` (CokacRemote 1.4.10)
in this repository.

## Origin

CokacRemote is a modified version of **TailRemote**
(<https://github.com/LewisOrton/tailremote>), created by Lewis Orton and the
TailRemote contributors and released under the GNU Affero General Public License,
version 3. The complete upstream commit history, with its authorship, is preserved
in this repository's version control history. The fork was taken from upstream
commit `fcf3144` (TailRemote v2.3.1).

    TailRemote      Copyright (C) Lewis Orton and TailRemote Contributors
    CokacRemote     Copyright (C) 2026 CokacRemote Contributors (modifications)

CokacRemote is not the official TailRemote, and is not affiliated with or endorsed
by its author. "TailRemote" is used here only to state where this work comes from.
TailRTC, TailHTTP and TailOpus are the names of upstream components that this fork
still contains.

## Modifications

This work was modified from TailRemote starting on **19 December 2026**. In summary:

- A remote password is required before any remote screen, input, clipboard or file
  access (`shared/auth/`, the three hosts, and the web viewer).
- Direct Network (LAN / VPN) mode is disabled and its tab is hidden.
- Automatic updates are disabled; the hosts contact no update server.
- Locale packs are served by the host instead of a content delivery network.
- The program was renamed (name, command, identifiers, icon) and its links point at
  the CokacRemote repository. RCTailRemote points them at its own repository.
- Upstream's marketing pages, translated READMEs, artwork, funding file and
  issue/pull-request automation were removed.

The exact changes are the commits after `fcf3144` in this repository, and are
summarized in [CHANGELOG.md](CHANGELOG.md).

This fork includes both macOS and Windows x64 hosts, combining CokacRemote v1.4.10 security features (mandatory Argon2id remote password, Tailscale-only mode, Tailscale interface socket binding, append-only audit AccessLog, zero auto-update) with upstream TailRemote v2.4.0 Windows stability and performance improvements.

## License

This program is free software: you can redistribute it and/or modify it under the
terms of the GNU Affero General Public License as published by the Free Software
Foundation, version 3 of the License.

This program is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS FOR A
PARTICULAR PURPOSE. See the GNU Affero General Public License for more details.

The full license text is in [LICENSE](LICENSE). Notices for third-party code are in
[THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).

## Source code

The corresponding source of RCTailRemote is <https://github.com/rcazussie-arch/RCTailRemote>.
Release packages are built from one commit, and the "Source code" link on the
connection screen of the web viewer opens that exact commit (`web/index.html`,
set by `macos/build.sh` and `windows/release.ps1` when a package is built).

Packages built before this notice (1.4.10-latency.4, 1.4.10-latency.5,
1.4.10-guide.1 and 1.4.10-roles.1) link to the CokacRemote repository instead,
which does not contain the RCTailRemote changes.

The source of CokacRemote, on which this version is based, is
<https://github.com/kstost/cokactail>. The optional macOS viewer app, CokacRemote Viewer, is a
separate program with its own repository and the same license:
<https://github.com/kstost/cokactail-viewer>.

Section 13 of the license applies to this program: if you run a modified version
and let others interact with it over a network, you must offer those users the
corresponding source of your version. If you modify RCTailRemote, point the
"Source code" link at the source of your own version.
