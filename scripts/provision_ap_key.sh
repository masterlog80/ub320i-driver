#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Provision the UB320-i AP key into the current process session keyring.
# The key is read from stdin by keyctl; it is never placed in argv or echoed.

set -eu

usage()
{
    printf 'Usage: %s AP_KEY_FILE\n' "$0" >&2
    printf 'AP_KEY_FILE must contain exactly 16 raw bytes.\n' >&2
}

if [ "$#" -ne 1 ]; then
    usage
    exit 2
fi

if [ "$(id -u)" -ne 0 ]; then
    printf 'Run this script from a root shell so the key is provisioned in the same keyring context used for the driver sysfs write.\n' >&2
    exit 1
fi

key_file=$1
if [ ! -f "$key_file" ] || [ ! -r "$key_file" ]; then
    printf 'AP key file is not a readable regular file.\n' >&2
    exit 1
fi

size=$(wc -c < "$key_file" | tr -d '[:space:]')
if [ "$size" != 16 ]; then
    printf 'AP key file must be exactly 16 bytes (found %s).\n' "$size" >&2
    exit 1
fi

if ! command -v keyctl >/dev/null 2>&1; then
    printf 'keyctl is required (install the keyutils package).\n' >&2
    exit 1
fi

# padd reads binary key data from stdin. Suppress its key serial output.
keyctl padd logon ub320i:ap-key @s < "$key_file" >/dev/null
printf 'AP key provisioned in the current session keyring. Key bytes were not displayed.\n'
printf 'Keep this root session active while writing "load" to the device ap_key sysfs attribute.\n'
