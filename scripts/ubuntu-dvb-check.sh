#!/usr/bin/env bash
# Read-only inventory for Ubuntu/Linux DVB and USB tuner bring-up.
# Does not load/unload modules, claim interfaces, or send USB requests.
set -u
section() { printf '\n===== %s =====\n' "$1"; }
KVER="$(uname -r)"
section "OS"
cat /etc/os-release 2>/dev/null || true
printf '\nKernel: '; uname -a
section "Kernel media/DVB configuration"
CONFIG="/boot/config-$KVER"
if [ -r "$CONFIG" ]; then
  grep -E '^CONFIG_(MEDIA_SUPPORT|MEDIA_USB_SUPPORT|DVB_CORE|DVB_USB|DVB_USB_V2|RC_CORE)=' "$CONFIG" || true
elif [ -r /proc/config.gz ]; then
  zcat /proc/config.gz 2>/dev/null | grep -E '^CONFIG_(MEDIA_SUPPORT|MEDIA_USB_SUPPORT|DVB_CORE|DVB_USB|DVB_USB_V2|RC_CORE)=' || true
else
  echo "Kernel config not readable at $CONFIG or /proc/config.gz"
fi
section "Loaded media/DVB modules"
if command -v lsmod >/dev/null 2>&1; then
  lsmod | grep -Ei '^(dvb|media|rc_core)' || echo "No matching modules currently loaded"
else
  echo "lsmod not installed"
fi
section "Available DVB-related module files"
if [ -d "/lib/modules/$KVER" ]; then
  find "/lib/modules/$KVER" -type f \( -name '*dvb*usb*.ko*' -o -name 'dvb_core.ko*' -o -name 'rc_core.ko*' \) -print 2>/dev/null | sort
else
  echo "No module directory for running kernel"
fi
section "Module metadata (does not load modules)"
for module in dvb_core dvb_usb dvb_usb_v2; do
  if command -v modinfo >/dev/null 2>&1; then
    echo "-- $module"
    modinfo "$module" 2>&1 | sed -n '1,14p' || true
  fi
done
section "Kernel headers"
if [ -e "/lib/modules/$KVER/build" ]; then
  ls -ld "/lib/modules/$KVER/build"
else
  echo "No /lib/modules/$KVER/build symlink"
fi
dpkg-query -W -f='${Status} ${Version}\n' "linux-headers-$KVER" 2>/dev/null || true
section "USB devices"
if command -v lsusb >/dev/null 2>&1; then lsusb -nn; else echo "lsusb not installed (package: usbutils)"; fi
echo
if command -v lsusb >/dev/null 2>&1; then lsusb -t; fi
section "USB sysfs IDs"
if [ -d /sys/bus/usb/devices ]; then
  for dev in /sys/bus/usb/devices/*; do
    [ -r "$dev/idVendor" ] || continue
    printf '%s %s:%s' "${dev##*/}" "$(cat "$dev/idVendor")" "$(cat "$dev/idProduct")"
    [ -r "$dev/manufacturer" ] && printf ' manufacturer=%s' "$(cat "$dev/manufacturer")"
    [ -r "$dev/product" ] && printf ' product=%s' "$(cat "$dev/product")"
    printf '\n'
  done
fi
section "DVB class and device nodes"
if [ -d /sys/class/dvb ]; then ls -la /sys/class/dvb; else echo "/sys/class/dvb does not exist"; fi
if [ -d /dev/dvb ]; then find /dev/dvb -maxdepth 2 -printf '%M %u:%g %p\n' 2>/dev/null; else echo "/dev/dvb does not exist"; fi
section "Recent kernel messages mentioning USB/media/DVB"
if command -v journalctl >/dev/null 2>&1; then
  journalctl -k -b --no-pager 2>/dev/null | grep -Ei 'usb|dvb|media|firmware|1738|5211|1b80|b320' | tail -n 100 || true
else
  dmesg 2>/dev/null | grep -Ei 'usb|dvb|media|firmware|1738|5211|1b80|b320' | tail -n 100 || true
fi
section "End"
echo "Read-only inventory complete. No driver was loaded and no USB control/bulk request was sent."
