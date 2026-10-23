#!/bin/bash
# Connects the Android phone to adb over Wi-Fi, so the app can be installed and
# debugged without a cable (like an iPhone over the network).
#   1. phone on USB once (USB debugging on) -> run this script
#   2. unplug: the phone stays in VS Code's device list as <ip>:5555
# After a phone reboot run it again with the cable. The phone and the Mac must be
# on the same Wi-Fi network.
#   ./tool/android_wifi.sh                  -> a paired phone found on the network (Android 11+
#                                              "Отладка по Wi-Fi"), else switch the USB phone
#   ./tool/android_wifi.sh 192.168.0.12:43509 -> address and port from the phone's
#                                              "Отладка по Wi-Fi" screen
#   ./tool/android_wifi.sh 192.168.0.x      -> a phone switched earlier with the cable (port 5555)
set -e
ADB="${ANDROID_HOME:-$HOME/Library/Android/sdk}/platform-tools/adb"
PORT=5555

if [ -n "$1" ]; then
  case "$1" in
    *:*) "$ADB" connect "$1" ;;
    *) "$ADB" connect "$1:$PORT" ;;
  esac
  "$ADB" devices -l
  exit 0
fi

# Android 11+: a phone paired once announces itself over mDNS; connect to it
FOUND=$("$ADB" mdns services 2>/dev/null | awk '/_adb-tls-connect/ {print $NF; exit}')
if [ -n "$FOUND" ]; then
  "$ADB" connect "$FOUND"
  "$ADB" devices -l
  echo
  echo "Done: in VS Code pick the phone ($FOUND)."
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
