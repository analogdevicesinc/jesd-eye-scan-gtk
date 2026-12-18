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
# VR: 0 on a GTHE4 (XT: 8) is 1.5 mV per code (UG576), so vertical_mv is filled
grep -q '^Vertical scale: 1.500 mV/code (XT 8, VR 0)' "$dir/log.txt"
grep -q '^-0.500000,-127,-190.500,' "$dir/eye.csv"
grep -q '^0.000000,0,0.000,' "$dir/eye.csv"

test "$(cat "$dir/root/sys/devices/platform/84a60000.axi-adxcvr/enable")" = "0"
test "$(cat "$dir/root/sys/devices/platform/84a60000.axi-adxcvr/prescale")" = "6"

# --mv-per-code overrides the derived scale
"$app" -p "$dir/root" --device axi-adxcvr-aurora-a --prescale 6 --mv-per-code 2 --out "$dir/ovr" > /dev/null
grep -q '^-0.500000,-127,-254.000,' "$dir/ovr.csv"

# Lane out of range must fail with a non-zero exit code
if "$app" -p "$dir/root" --device axi-adxcvr-aurora-a --lane 3 --out "$dir/bad"; then
	echo "lane 3 should have failed"
	exit 1
fi
test ! -e "$dir/bad.csv"

echo "headless capture OK"
