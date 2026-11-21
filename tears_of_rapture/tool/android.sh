#!/bin/zsh
# Android from the Run panel: runs on the first connected Android device, or builds an APK.
#   tool/android.sh run debug|profile|release   → flutter run on that device (r = hot reload, R = restart, q = quit)
#   tool/android.sh apk [debug|release]          → builds the APK and shows it in Finder
set -e
cd "${0:A:h}/.."
what=${1:-run}
mode=${2:-debug}
if [[ $what == apk ]]; then
  [[ $mode == run ]] && mode=release
  flutter build apk --$mode
  open -R "build/app/outputs/flutter-apk/app-$mode.apk"
  exit 0
fi
id=$(flutter devices --machine 2>/dev/null | python3 -c '
import json, sys
for d in json.load(sys.stdin):
    if d.get("targetPlatform", "").startswith("android"):
        print(d["id"]); break')
if [[ -z $id ]]; then
  echo "No Android device connected (plug it in with USB debugging on, or start an emulator)."
  exit 1
fi
echo "Android device: $id ($mode)"
flutter run -d "$id" --$mode
