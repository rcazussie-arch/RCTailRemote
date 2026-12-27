#!/bin/bash
set -eu
cd "$(dirname "$0")"
cat Packaging/Connection-Guide.txt
./build.sh
app="$HOME/Applications/RCTailRemote.app"
mkdir -p "$HOME/Applications"
if [[ -e "$app" ]] && [[ "$(defaults read "$app/Contents/Info" CFBundleIdentifier)" != io.github.rcazussie-arch.rctailremote ]]; then
    echo "Another app occupies $app." >&2
    exit 1
fi
rsync -a --delete .build/RCTailRemote.app/ "$app/"
codesign --verify --deep --strict "$app"

cli_target="$app/Contents/MacOS/RCTailRemote"
if [[ -d /opt/homebrew/bin && -w /opt/homebrew/bin ]]; then
    ln -sf "$cli_target" /opt/homebrew/bin/rctailremote
    printf 'Installed RCTailRemote at %s (CLI: /opt/homebrew/bin/rctailremote)\n' "$app"
else
    mkdir -p "$HOME/.local/bin"
    ln -sf "$cli_target" "$HOME/.local/bin/rctailremote"
    printf 'Installed RCTailRemote at %s (CLI: %s/.local/bin/rctailremote)\n' "$app" "$HOME"
fi
