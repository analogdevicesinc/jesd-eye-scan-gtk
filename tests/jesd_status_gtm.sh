#!/bin/sh
# Copyright (c) 2026 Analog Devices, Inc.
#
# SPDX-License-Identifier: LicenseRef-ADI-BSD-5-Clause
#
# jesd_status on a fake sysfs tree with a GTM Aurora status device (GT
# attributes, no transceiver). Runs it in a pseudo terminal for a few
# seconds and checks the rendered screen.
#
# usage: jesd_status_gtm.sh <test_eye_math> <jesd_status> <work dir>

set -e

gen=$1
app=$2
dir=$3

rm -rf "$dir"
mkdir -p "$dir"
"$gen" --make-fake-sysfs "$dir/root"

# 'd' moves from aurora-a (first) to aurora-gtm; timeout ends the tool
(sleep 1; printf d; sleep 2) | TERM=xterm timeout 4 \
	script -qec "stty cols 160 rows 50; $app -p $dir/root" /dev/null \
	> "$dir/screen.raw" 2>&1 || true

# Strip the terminal control sequences
sed 's/\x1b\[[0-9;?]*[a-zA-Z]//g; s/\x1b[()][AB0]//g' "$dir/screen.raw" > "$dir/screen.txt"

for want in "aurora:aurora-gtm" "(AURORA STATUS)" "(GT STATUS)" \
	    "GTM: no fabric eye scan, see BER" "GT PRBS errors" "1.377000e-13" \
	    "12345678901234" "0x0012 0x0034 0x0056"; do
	if ! grep -aqF -- "$want" "$dir/screen.txt"; then
		echo "missing on screen: $want"
		exit 1
	fi
done

echo "jesd_status GTM rendering OK"
