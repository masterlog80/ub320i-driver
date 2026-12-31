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

# ---- the userspace driver as a service ----
tmp2=$(mktemp -d)
trap 'rm -rf "$tmp" "$tmp2"' EXIT
make -s -C "$root" install-userspace DESTDIR="$tmp2" > "$tmp2/install.log" 2>&1 \
    || { cat "$tmp2/install.log"; fail "install-userspace failed"; }
for f in userspace/ub320i_daemon.py userspace/ub320i/daemon.py userspace/ub320i/protocol.py \
         userspace/ub320i/ts.py userspace/ub320i/hub.py userspace/ub320i/device.py \
         userspace/ub320i/__init__.py load_firmware.py firmware/ub320i.fw; do
    [ -f "$tmp2/opt/ub320i/$f" ] || fail "install-userspace missed /opt/ub320i/$f"
done
[ -f "$tmp2/etc/systemd/system/ub320i-tuner.service" ] || fail "missing the tuner unit"
[ -f "$tmp2/etc/default/ub320i-tuner" ] || fail "missing /etc/default/ub320i-tuner"
# the installed tree is self-contained: it starts without the repository
(cd / && python3 "$tmp2/opt/ub320i/userspace/ub320i_daemon.py" --help) 2>&1 | grep -q -- --http-port \
    || fail "the installed daemon does not start"
# the firmware loader is found where the daemon looks for it (two levels above the package)
[ -f "$tmp2/opt/ub320i/userspace/ub320i/device.py" ] && [ -f "$tmp2/opt/ub320i/load_firmware.py" ] \
    || fail "layout does not match device.REPO_ROOT"
echo "UB320I_TUNER_ARGS=\"--http-port 9999\"" > "$tmp2/etc/default/ub320i-tuner"
make -s -C "$root" install-userspace DESTDIR="$tmp2" > /dev/null 2>&1 || fail "userspace re-install failed"
grep -q 9999 "$tmp2/etc/default/ub320i-tuner" || fail "re-install overwrote the tuner settings"
make -s -C "$root" uninstall-userspace DESTDIR="$tmp2" > /dev/null 2>&1 || fail "uninstall-userspace failed"
left=$(cd "$tmp2" && find . -type f ! -name install.log | sort)
[ "$left" = "./etc/default/ub320i-tuner" ] || fail "uninstall-userspace left behind: $left"

# ---- both units are valid for systemd itself (when systemd-analyze is available) ----
# Verified inside a staged install (--root) so ExecStart paths resolve; the two kinds of
# message below are properties of the bare test root, not of the units.
if command -v systemd-analyze > /dev/null 2>&1; then
    tmp3=$(mktemp -d)
    trap 'rm -rf "$tmp" "$tmp2" "$tmp3"' EXIT
    make -s -C "$root" install-service-files install-userspace DESTDIR="$tmp3" > /dev/null 2>&1 \
        || fail "staged install for unit verification failed"
    noise='sysinit.target not found|Command /usr/bin/python3 is not executable'
    for unit in ub320i-dvb ub320i-tuner; do
        out=$(systemd-analyze verify --root="$tmp3" "/etc/systemd/system/$unit.service" 2>&1 \
              | grep -v -E "$noise" || true)
        [ -z "$out" ] || fail "systemd-analyze rejects $unit.service: $out"
    done
    # the verifier is not vacuous: a unit with invalid values is reported
    sed 's/^Type=simple/Type=bogus/; s/^Restart=always/Restart=sometimes/' \
        "$tmp3/etc/systemd/system/ub320i-tuner.service" > "$tmp3/etc/systemd/system/broken.service"
    out=$(systemd-analyze verify --root="$tmp3" /etc/systemd/system/broken.service 2>&1 \
          | grep -v -E "$noise" || true)
    echo "$out" | grep -q "Failed to parse service" || fail "systemd-analyze did not flag a broken unit"
fi

echo "UB320-i staged install/uninstall layout tests: PASS"
