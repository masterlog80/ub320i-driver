#!/bin/sh
# Guard: no personal identifiers or secrets in tracked files (the public repository had some in old history).
set -u
here=$(cd "$(dirname "$0")" && pwd)
cd "$here/.." || exit 1
git rev-parse --git-dir > /dev/null 2>&1 || { echo "UB320-i personal-data guard: SKIP (not a git checkout)"; exit 0; }

# Built from fragments so this file does not match itself.
u="lor""enzo"; s="sal""vetti"; k="kawa""saki"; h="DOCKER""-JAPAN"
patterns="$u|$s|$k|$h|192\.168\.10\.[0-9]+|/home/$u|/Users/[a-z]+/"
secrets='ghp_[A-Za-z0-9]{20,}|github_pat_[A-Za-z0-9_]{20,}|gho_[A-Za-z0-9]{20,}|-----BEGIN [A-Z ]*PRIVATE KEY|AKIA[0-9A-Z]{16}'

hits=$(git grep -I -n -i -E "$patterns" -- . ':!tests/test_no_personal_data.sh' ':!driver/Windows' ':!firmware' 2>/dev/null || true)
[ -z "$hits" ] || { printf 'FAIL: personal identifiers in tracked files:\n%s\n' "$hits" >&2; exit 1; }
hits=$(git grep -I -n -E "$secrets" -- . ':!tests/test_no_personal_data.sh' 2>/dev/null || true)
[ -z "$hits" ] || { printf 'FAIL: secret-looking strings in tracked files:\n%s\n' "$hits" >&2; exit 1; }

# the tracked capture must contain only the tuner's traffic (raw captures record keyboards and mice)
python3 - <<'PY' || exit 1
import struct, subprocess, sys
data = subprocess.run(["git", "show", "HEAD:capture/ub320i-full-session.pcapng"], capture_output=True).stdout
if not data:
    sys.exit(0)
pos, interrupt = 0, 0
while pos + 12 <= len(data):
    btype, blen = struct.unpack_from("<II", data, pos)
    if blen < 12:
        break
    if btype == 6:
        _i, _h, _l, cap, _o = struct.unpack_from("<IIIII", data, pos + 8)
        pkt = data[pos + 28:pos + 28 + cap]
        if len(pkt) >= 27 and pkt[22] == 1:          # USBPcap transfer type 1 = interrupt
            interrupt += 1
    pos += (blen + 3) & ~3
if interrupt > 64:
    print(f"FAIL: the capture holds {interrupt} interrupt transfers (keyboard/mouse traffic?); filter it first", file=sys.stderr)
    sys.exit(1)
PY
echo "UB320-i personal-data guard: PASS"
