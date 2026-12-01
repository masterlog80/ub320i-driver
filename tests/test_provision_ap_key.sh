#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# Black-box tests for scripts/provision_ap_key.sh using a fake keyctl.

set -eu

repo_root=$(CDPATH= cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
mkdir -p "$tmp/bin"

cat > "$tmp/bin/id" <<'EOF'
#!/bin/sh
[ "$1" = "-u" ] || exit 2
printf '%s\n' "${FAKE_UID:-0}"
EOF

cat > "$tmp/bin/keyctl" <<'EOF'
#!/bin/sh
[ "$#" -eq 4 ] || exit 10
[ "$1" = "padd" ] || exit 11
[ "$2" = "logon" ] || exit 12
[ "$3" = "ub320i:ap-key" ] || exit 13
[ "$4" = "@s" ] || exit 14
: > "${FAKE_KEYCTL_CALLED:?}"
cat > "${FAKE_KEYCTL_CAPTURE:?}"
if [ "${FAKE_KEYCTL_FAIL:-0}" = "1" ]; then
    exit 42
fi
printf 'serial-must-not-leak\n'
EOF
chmod 755 "$tmp/bin/id" "$tmp/bin/keyctl"

dd if=/dev/zero of="$tmp/ap-key.bin" bs=16 count=1 2>/dev/null
chmod 600 "$tmp/ap-key.bin"

output=$(PATH="$tmp/bin:$PATH" \
    FAKE_UID=0 \
    FAKE_KEYCTL_CALLED="$tmp/keyctl-called" \
    FAKE_KEYCTL_CAPTURE="$tmp/keyctl-capture" \
    "$repo_root/scripts/provision_ap_key.sh" "$tmp/ap-key.bin")

[ -f "$tmp/keyctl-called" ]
[ "$(wc -c < "$tmp/keyctl-capture" | tr -d '[:space:]')" = "16" ]
case "$output" in
    *serial-must-not-leak*) exit 1 ;;
esac
case "$output" in
    *"AP key provisioned in the current session keyring."*) ;;
    *) exit 1 ;;
esac

# Non-root invocation must stop before keyctl.
rm -f "$tmp/keyctl-called" "$tmp/keyctl-capture"
if PATH="$tmp/bin:$PATH" FAKE_UID=1000 \
    FAKE_KEYCTL_CALLED="$tmp/keyctl-called" \
    FAKE_KEYCTL_CAPTURE="$tmp/keyctl-capture" \
    "$repo_root/scripts/provision_ap_key.sh" "$tmp/ap-key.bin" \
    >/dev/null 2>&1; then
    exit 1
fi
[ ! -e "$tmp/keyctl-called" ]

# Wrong-length files and missing arguments are rejected.
dd if=/dev/zero of="$tmp/short.bin" bs=15 count=1 2>/dev/null
if PATH="$tmp/bin:$PATH" FAKE_UID=0 \
    FAKE_KEYCTL_CALLED="$tmp/keyctl-called" \
    FAKE_KEYCTL_CAPTURE="$tmp/keyctl-capture" \
    "$repo_root/scripts/provision_ap_key.sh" "$tmp/short.bin" \
    >/dev/null 2>&1; then
    exit 1
fi
[ ! -e "$tmp/keyctl-called" ]

set +e
PATH="$tmp/bin:$PATH" FAKE_UID=0 \
    "$repo_root/scripts/provision_ap_key.sh" >/dev/null 2>&1
status=$?
set -e
[ "$status" -eq 2 ]

printf 'AP-key provisioning helper tests: PASS\n'
