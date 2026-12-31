#!/bin/sh
# Staged install/uninstall of everything except the kernel module (which needs kernel headers).
set -u
here=$(cd "$(dirname "$0")" && pwd)
root=$here/..
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

make -s -C "$root" install-service-files DESTDIR="$tmp" > "$tmp/install.log" 2>&1 \
    || { cat "$tmp/install.log"; fail "install-service-files failed"; }

check() { # check PATH MODE
    [ -f "$tmp$1" ] || fail "missing $1"
    got=$(stat -c %a "$tmp$1")
    [ "$got" = "$2" ] || fail "$1 has mode $got, expected $2"
}
check /usr/local/bin/ub320i_capture 755
check /usr/local/bin/ub320i_dvr_probe 755
check /usr/local/sbin/ub320i-dvb-up 755
check /usr/local/lib/ub320i/provision_ap_key.sh 755
check /etc/systemd/system/ub320i-dvb.service 644
check /etc/udev/rules.d/91-ub320i-dvb.rules 644
check /etc/modprobe.d/ub320i.conf 644
check /etc/default/ub320i 644
[ "$(stat -c %a "$tmp/etc/ub320i")" = 700 ] || fail "/etc/ub320i must be mode 700 (it holds the key)"

# the installed tools are real executables
"$tmp/usr/local/bin/ub320i_capture" 2>&1 | grep -q usage || fail "ub320i_capture does not run"

# a re-install must keep edited settings
echo "UB320I_WAIT=123" >> "$tmp/etc/default/ub320i"
make -s -C "$root" install-service-files DESTDIR="$tmp" > /dev/null 2>&1 || fail "re-install failed"
grep -q "UB320I_WAIT=123" "$tmp/etc/default/ub320i" || fail "re-install overwrote /etc/default/ub320i"

# uninstall removes everything except the settings (and the key directory)
make -s -C "$root" uninstall-service-files DESTDIR="$tmp" > /dev/null 2>&1 || fail "uninstall failed"
left=$(cd "$tmp" && find . -type f ! -name install.log | sort)
[ "$left" = "./etc/default/ub320i" ] || fail "uninstall left behind: $left"
[ -d "$tmp/etc/ub320i" ] || fail "uninstall must keep /etc/ub320i (the key)"
[ ! -d "$tmp/usr/local/lib/ub320i" ] || fail "uninstall should remove the empty lib directory"

# uninstall twice is harmless
make -s -C "$root" uninstall-service-files DESTDIR="$tmp" > /dev/null 2>&1 || fail "second uninstall failed"

echo "UB320-i staged install/uninstall layout tests: PASS"
