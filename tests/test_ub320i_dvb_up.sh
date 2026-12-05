#!/bin/sh
# Tests for scripts/ub320i-dvb-up using a fake driver sysfs directory.
set -u

here=$(cd "$(dirname "$0")" && pwd)
script=$here/../scripts/ub320i-dvb-up
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

# Source without running main; make every sleep a no-op.
UB320I_SOURCE_ONLY=1 UB320I_CONF=/nonexistent UB320I_NAP=true
export UB320I_SOURCE_ONLY UB320I_CONF UB320I_NAP
# shellcheck disable=SC1090
. "$script"

DRIVER_DIR=$tmp/drv
DEV=$DRIVER_DIR/2-1:1.0
ACTIONS=$tmp/actions
KEY_FILE=$tmp/key.bin
PROVISION=$tmp/fake-provision
log() { :; }

cat > "$PROVISION" <<'EOS'
#!/bin/sh
printf 'provision %s\n' "$1" >> "$ACTIONS_FILE"
[ "${FAIL_PROVISION:-0}" = 1 ] && exit 1
exit 0
EOS
chmod +x "$PROVISION"
ACTIONS_FILE=$ACTIONS
export ACTIONS_FILE FAIL_PROVISION=0

set_state() { # ap_key session startup dvb
    mkdir -p "$DEV"
    printf 'device_type=0x11\nconfig=ready\nap_key=%s\nsession=%s\nstartup=%s\nrequest_0x12=enabled\ndvb=%s\n' \
        "$1" "$2" "$3" "$4" > "$DEV/state"
}
set_field() {
    sed "s/^$1=.*/$1=$2/" "$DEV/state" > "$DEV/state.new" && mv "$DEV/state.new" "$DEV/state"
}
REGISTER_FAIL=0
# Fake driver semantics for the sysfs writes.
write_attr() {
    printf '%s %s\n' "$2" "$3" >> "$ACTIONS"
    case "$2 $3" in
    "ap_key load") set_field ap_key provisioned ;;
    "session prepare") set_field session prepared ;;
    "dvb_control register")
        if [ "$REGISTER_FAIL" != 1 ]; then
            set_field dvb registered
            set_field session owned-by-dvb
        fi ;;
    esac
    return 0
}
reset() { : > "$ACTIONS"; }
actions() { tr '\n' ';' < "$ACTIONS"; }

[ "${UB320I_GENERATE_KEY:-unset}" = unset ] && [ "$GENERATE_KEY" = 1 ] || fail "key generation must be the default"

# --- find_dev / state_get --------------------------------------------------
find_dev > /dev/null && fail "find_dev found a device that does not exist"
set_state not-provisioned not-prepared complete available
[ "$(find_dev)" = "$DEV" ] || fail "find_dev should return the interface directory"
[ "$(state_get "$DEV" startup)" = complete ] || fail "state_get startup"
[ -z "$(state_get "$DEV" nonexistent)" ] || fail "state_get of a missing field should be empty"

# --- ensure_module / module loading ------------------------------------------
LOADS=0
load_module() { LOADS=$((LOADS + 1)); [ "${LOAD_FAIL:-0}" != 1 ]; }
MODPROBE_ERR=$tmp/modprobe.err

rm -rf "$DRIVER_DIR"; LOADS=0
ensure_module || fail "ensure_module should succeed when modprobe succeeds"
[ "$LOADS" = 1 ] || fail "ensure_module should load the module when the driver dir is missing"
mkdir -p "$DRIVER_DIR"; LOADS=0
ensure_module || fail "ensure_module with the driver present"
[ "$LOADS" = 0 ] || fail "ensure_module must not modprobe when the driver is already present"
rm -rf "$DRIVER_DIR"; LOAD_FAIL=1; LOADS=0
ensure_module && fail "ensure_module should report a modprobe failure"
LOAD_FAIL=0

# wait_for_startup retries the load every 10 s while the driver dir is missing
rm -rf "$DRIVER_DIR"; LOADS=0; WAIT_SECONDS=25
wait_for_startup && fail "wait_for_startup should time out without a device"
[ "$LOADS" = 3 ] || fail "expected module-load attempts at 0, 10 and 20 s, got $LOADS"

# --- wait_for_startup --------------------------------------------------------
WAIT_SECONDS=2
set_state not-provisioned not-prepared not-complete available
wait_for_startup && fail "wait_for_startup should time out while startup is incomplete"
set_state not-provisioned not-prepared complete available
wait_for_startup || fail "wait_for_startup should succeed once startup is complete"
[ "$dev" = "$DEV" ] || fail "wait_for_startup should set dev"
rm -rf "$DEV"
wait_for_startup && fail "wait_for_startup should fail when there is no device"

# --- bring_up ------------------------------------------------------------------
reset; set_state provisioned prepared complete registered
bring_up "$DEV" || fail "bring_up on an already-registered device"
[ -z "$(actions)" ] || fail "an already-registered device must not be touched: $(actions)"

reset; set_state not-provisioned not-prepared complete available
bring_up "$DEV" || fail "full bring-up failed"
[ "$(actions)" = "provision $KEY_FILE;ap_key load;session prepare;dvb_control register;" ] \
    || fail "wrong bring-up order: $(actions)"
[ "$(state_get "$DEV" dvb)" = registered ] || fail "dvb should be registered"

reset; set_state provisioned prepared complete available
bring_up "$DEV" || fail "partial bring-up failed"
[ "$(actions)" = "dvb_control register;" ] || fail "only register expected: $(actions)"

reset; set_state not-provisioned not-prepared complete available
FAIL_PROVISION=1; export FAIL_PROVISION
bring_up "$DEV" && fail "bring_up should fail when key provisioning fails"
[ "$(actions)" = "provision $KEY_FILE;" ] || fail "nothing may follow a failed provision: $(actions)"
FAIL_PROVISION=0; export FAIL_PROVISION

reset; set_state provisioned prepared complete available
REGISTER_FAIL=1
bring_up "$DEV" && fail "bring_up should fail when registration never completes"
[ "$(actions)" = "dvb_control register;dvb_control register;dvb_control register;" ] \
    || fail "expected exactly three register attempts: $(actions)"
REGISTER_FAIL=0

# --- ensure_key_file -------------------------------------------------------------
rm -f "$KEY_FILE"; GENERATE_KEY=0
ensure_key_file && fail "a missing key must be an error when generation is disabled"

GENERATE_KEY=1
KEY_FILE=$tmp/sub/ub320i/ap-key.bin
ensure_key_file || fail "key generation failed"
[ "$(wc -c < "$KEY_FILE" | tr -d '[:space:]')" = 16 ] || fail "generated key must be 16 bytes"
mode=$(ls -l "$KEY_FILE" | cut -c1-10)
[ "$mode" = "-rw-------" ] || fail "generated key must be mode 600, got $mode"
dirmode=$(ls -ld "$(dirname "$KEY_FILE")" | cut -c1-10)
[ "$dirmode" = "drwx------" ] || fail "key directory must be mode 700, got $dirmode"
first=$(od -An -tx1 "$KEY_FILE")
ensure_key_file || fail "an existing valid key must be accepted"
[ "$(od -An -tx1 "$KEY_FILE")" = "$first" ] || fail "an existing key must not be regenerated"

printf 'short' > "$KEY_FILE"
ensure_key_file && fail "a key of the wrong size must be rejected"

echo "UB320-i DVB bring-up script tests: PASS"
