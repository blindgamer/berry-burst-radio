#!/bin/bash
# Berry Burst Radio self-test: checks the station directory, streams, decoders, audio and radio sounds.
# It saves "Berry Burst Radio self-test.txt" next to Berry Burst Radio (or on the Desktop) and opens it.
cd "$(dirname "$0")" || exit 1
APP="$PWD/Berry Burst Radio.app/Contents/MacOS/Berry Burst Radio"
[ -x "$APP" ] || APP="/Applications/Berry Burst Radio.app/Contents/MacOS/Berry Burst Radio"
if [ ! -x "$APP" ]; then
  echo "Berry Burst Radio isn't in this folder or in Applications, so the self-test can't run."
  exit 1
fi
REPORT="$PWD/Berry Burst Radio self-test.txt"
{ : > "$REPORT"; } 2>/dev/null || REPORT="$HOME/Desktop/Berry Burst Radio self-test.txt"
echo "Berry Burst Radio self-test is running. It takes about a minute. Please wait..."
"$APP" --selftest > "$REPORT" 2>/dev/null
echo "Done. The report is saved as: $REPORT"
open -t "$REPORT"
