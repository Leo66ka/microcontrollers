#!/bin/zsh
# Live view of USB serial ports and Espressif devices (refresh every second)
while true; do
  out=$(
    echo "USB monitor  $(date +%H:%M:%S)   (Ctrl+C to stop)"
    echo "-----------------------------------------------"
    echo "Serial ports:"
    ports=(/dev/cu.usb*(N))
    if (( ${#ports} )); then printf '  %s\n' $ports; else echo "  (none)"; fi
    echo
    echo "Espressif USB devices:"
    ioreg -p IOUSB -l -w0 | awk '
      /"idProduct" =/ {pid=$NF}
      /"USB Product Name" =/ {sub(/.*= /,""); name=$0}
      /"idVendor" = 12346/ {
        mode = (pid==2) ? "ROM bootloader (ready to flash)" : (pid==16385 ? "TinyUSB app (MicroPython / IDF)" : "app")
        printf "  %-22s PID 0x%04x  %s\n", name, pid, mode; found=1
      }
      END { if (!found) print "  (none - board not visible)" }'
  )
  clear; print -r -- "$out"
  sleep 1
done
