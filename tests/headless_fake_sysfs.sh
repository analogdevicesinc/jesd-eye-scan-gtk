#!/bin/sh
# Copyright (c) 2026 Analog Devices, Inc.
#
# SPDX-License-Identifier: LicenseRef-ADI-BSD-5-Clause
#
# Headless capture on a fake sysfs tree: one Aurora transceiver with a
# synthetic eye and its axi-aurora-status device. No display is used.
#
# usage: headless_fake_sysfs.sh <test_eye_math> <jesd_eye_scan> <work dir>

set -e

gen=$1
app=$2
dir=$3

rm -rf "$dir"
mkdir -p "$dir"
"$gen" --make-fake-sysfs "$dir/root"

env -u DISPLAY -u WAYLAND_DISPLAY "$app" -p "$dir/root" \
	--device axi-adxcvr-aurora-a --lane 0 --prescale 6 --out "$dir/eye" \
	> "$dir/log.txt"
cat "$dir/log.txt"

test -s "$dir/eye.png"
# 65 x 255 points plus the header
test "$(wc -l < "$dir/eye.csv")" -eq 16576
head -n 1 "$dir/eye.csv" | grep -qx \
	'horizontal_ui,vertical_code,vertical_mv,samples,errors,ber,ber_extrapolated'
grep -q '^Device: .*(Aurora, XT: 8, EXT: 1)' "$dir/log.txt"
grep -q '^Aurora status before scan (aurora-a): channel_up=1' "$dir/log.txt"
grep -q '^Extrapolated BER 1e-12: H 0.1' "$dir/log.txt"
test "$(cat "$dir/root/sys/devices/platform/84a60000.axi-adxcvr/enable")" = "0"
test "$(cat "$dir/root/sys/devices/platform/84a60000.axi-adxcvr/prescale")" = "6"

# Lane out of range must fail with a non-zero exit code
if "$app" -p "$dir/root" --device axi-adxcvr-aurora-a --lane 3 --out "$dir/bad"; then
	echo "lane 3 should have failed"
	exit 1
fi
test ! -e "$dir/bad.csv"

echo "headless capture OK"
