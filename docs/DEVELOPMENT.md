# Development, Packaging & Testing

This document covers building RCTailRemote from source, signing/notarizing macOS releases, and running end-to-end tests.

---

## Build from Source

### macOS
Requires Xcode Command Line Tools (Swift 5.10+) on Apple Silicon (macOS 13.0+):

```sh
./macos/install.sh
open ~/Applications/RCTailRemote.app
```

The Mac app displays RCTailRemote. The installer uses `~/Applications/RCTailRemote.app`, the bundle ID `io.github.rcazussie-arch.rctailremote` and the CLI name `rctailremote`. The first start of an installed app moves settings over from `CokacRemote.app` (up to 1.4.13) and puts that app in the Trash. The CLI link goes in `/opt/homebrew/bin` when writable or `~/.local/bin` otherwise.

Settings are persisted in `~/Library/Application Support/RCTailRemote/settings.json`.

### Slim WebRTC Source Build (macOS Benchmark / Receiver Harness Only)
The production build uses the in-tree C `tailrtc/` engine. If you want to run the macOS head-to-head `MediaTransport` benchmark against libwebrtc M158 as a reference receiver:

```sh
# macOS: build slim WebRTC.xcframework for the reference receiver / benchmark harness
./scripts/webrtc/build-macos.sh
COKACREMOTE_WEBRTC_LOCAL_PATH=/path/to/WebRTC.xcframework swift test --package-path macos
```

---

## Releasing (macOS)

A release is a signed, notarized DMG built from a commit and tagged. It needs a `Developer ID Application` certificate in the keychain and an Apple ID with an app-specific password for notarization.

```sh
# 1. Raise the version (both keys) in macos/Packaging/Info.plist and commit.
# 2. On a Mac, in a clean checkout of that commit:
scripts/make-dmg.sh
```

`scripts/make-dmg.sh` checks that the tree is committed and the version is new, finds the certificate, sets up the notarization profile the first time (it asks for the Apple ID and stores the credentials in the keychain; the choice is remembered in the git-ignored `scripts/signing.env`), runs the tests, then builds, signs, notarizes and staples through `macos/release.sh`. It verifies that the license files are inside the app, writes `SHA256SUMS.txt` and release notes to `macos/dist/`, and tags the commit `cokacremote-v<version>`.

The release script prints manual publication steps for `rcazussie-arch/RCTailRemote`. It prefers the `rctailremote` remote when present and falls back to `origin`. Verify the selected remote before pushing. The DMG and ZIP use the RCTailRemote name and contain `CokacRemote.app`. Because the program is under AGPL-3.0, publish the tag together with the binary: the tag is the binary's source.

Options: `SKIP_TESTS=1`, `ALLOW_SAME_VERSION=1` (rebuild an already tagged version from its commit), `ALLOW_DIRTY=1` (trial build with uncommitted changes, never tagged), `NO_TAG=1`.

---

## End-to-End Tests

With a virtual display active on macOS, run the visual input fixture on the host:

```sh
swift tests/e2e/input-fixture.swift
```

On the viewer machine (Chrome + Node.js 22+):

```sh
HEADED=1 node tests/e2e/viewer.mjs "$HOST_URL/display/virtual" --fixture
```
