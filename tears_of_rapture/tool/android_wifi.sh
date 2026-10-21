#!/bin/bash
# Connects the Android phone to adb over Wi-Fi, so the app can be installed and
# debugged without a cable (like an iPhone over the network).
#   1. phone on USB once (USB debugging on) -> run this script
#   2. unplug: the phone stays in VS Code's device list as <ip>:5555
# After a phone reboot run it again with the cable. The phone and the Mac must be
# on the same Wi-Fi network.
#   ./tool/android_wifi.sh            -> switch the USB phone to Wi-Fi
#   ./tool/android_wifi.sh 192.168.0.x -> reconnect to a phone already in Wi-Fi mode
set -e
ADB="${ANDROID_HOME:-$HOME/Library/Android/sdk}/platform-tools/adb"
PORT=5555

if [ -n "$1" ]; then
  "$ADB" connect "$1:$PORT"
  "$ADB" devices -l
  exit 0
fi

SERIAL=$("$ADB" devices | awk 'NR>1 && $2=="device" && $1 !~ /:/ {print $1; exit}')
if [ -z "$SERIAL" ]; then
  echo "No phone on USB. Plug it in, allow USB debugging, run again." >&2
  exit 1
fi
IP=$("$ADB" -s "$SERIAL" shell ip -f inet addr show wlan0 | awk '/inet /{sub(/\/.*/,"",$2); print $2; exit}')
if [ -z "$IP" ]; then
  echo "The phone is not on Wi-Fi." >&2
  exit 1
fi
echo "phone $SERIAL at $IP"
"$ADB" -s "$SERIAL" tcpip $PORT
sleep 2
"$ADB" connect "$IP:$PORT"
"$ADB" devices -l
echo
echo "Done: you can unplug the cable. In VS Code pick the device $IP:$PORT."
echo "Next time (same phone boot): ./tool/android_wifi.sh $IP"
