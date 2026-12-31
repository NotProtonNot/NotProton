#!/bin/sh
# Requires a logged-in macOS GUI session. The fixture never orders a window on screen.
set -eu
watch=${1:-out/game-watch}
root=$(mktemp -d /tmp/np-game.XXXXXX)
trap 'rm -rf "$root"' EXIT
app="$root/NotProton Test.app/Contents"
mkdir -p "$app/MacOS" "$app/Resources/en.lproj"
printf '"CFBundleDisplayName" = "NotProton Test";\n' > "$app/Resources/en.lproj/InfoPlist.strings"
cat > "$app/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>NotProton Test</string>
  <key>CFBundleDisplayName</key><string>wine</string>
  <key>CFBundleDevelopmentRegion</key><string>en</string>
  <key>LSHasLocalizedDisplayName</key><true/>
  <key>CFBundleIdentifier</key><string>org.notproton.test.session</string>
  <key>CFBundleExecutable</key><string>Session</string>
  <key>CFBundleIconFile</key><string>game</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>NSPrincipalClass</key><string>WineApplication</string>
  <key>LSUIElement</key><true/>
</dict></plist>
PLIST
cp /System/Library/CoreServices/CoreTypes.bundle/Contents/Resources/GenericApplicationIcon.icns "$app/Resources/game.icns"
clang -fobjc-arc -framework AppKit -mmacosx-version-min=15.0 -Wall -Wextra -Werror \
    game-space/session.m game-space/tests/session-app.m -o "$app/MacOS/Session"
codesign -fs - "${app%/Contents}"
NOTPROTON_GAME_SESSION="$root" "$watch" "$app/MacOS/Session"
NOTPROTON_GAME_SESSION="$root" NP_TEST_WINE_MENU=1 "$watch" "$app/MacOS/Session"
NOTPROTON_GAME_SESSION="$root" NOTPROTON_SINGLE_GAME_ICON=0 NP_TEST_NO_SESSION=1 "$watch" "$app/MacOS/Session"
