#!/bin/sh
# NotProton runs this with "button", the app ID, the row ID and the button's index, 0 for the first.
# It also sets NOTPROTON_APPID, NOTPROTON_COMPATDATA, NOTPROTON_TOOL and NOTPROTON_TARGET.
echo "test.sh: $*, program: ${NOTPROTON_TARGET:-none}"
osascript -e 'display dialog "Hello World" with title "Test" buttons {"OK"} default button "OK"' > /dev/null
