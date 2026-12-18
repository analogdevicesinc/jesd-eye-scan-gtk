/***************************************************************************//**
 *   @file   jesd_eye_scan.h
 *   @brief  Functions shared by the eye scan GUI and its headless mode
********************************************************************************
* Copyright (c) 2026 Analog Devices, Inc. All rights reserved.
*
* SPDX-License-Identifier: LicenseRef-ADI-BSD-5-Clause
*
* An ADI specific BSD license, which can be found in the top level directory
* of this repository (LICENSE.txt), and also on-line at:
* https://github.com/analogdevicesinc/jesd-eye-scan-gtk/blob/main/LICENSE.txt
*******************************************************************************/

#ifndef JESD_EYE_SCAN_H_
#define JESD_EYE_SCAN_H_

#include <limits.h>

#include "jesd_common.h"

#define EYE_PNG_WIDTH	1000
#define EYE_PNG_HEIGHT	1100

/* Print to stdout/stderr, and to the GUI log when the GUI is running */
int print_output_sys(void *err, const char *str, ...);

int read_eyescan_info(const char *basedir,
		      struct jesd204b_xcvr_eyescan_info *info);

/*
 * Read the eye of the last scan into a new buffer of es_hsize * es_vsize raw
 * words (sysfs eye_data, or eye_data_partial over libiio). Free with free().
 */
int read_eye_buffer(struct jesd204b_xcvr_eyescan_info *info,
		    const char *filename, const char *basedir, void **out);

/* "Aurora" for Aurora transceivers, "JESD204" otherwise */
const char *eye_title_prefix(const struct jesd204b_xcvr_eyescan_info *info);

/* Headless capture (jesd_eye_headless.c) */
struct eye_headless_opts {
	const char *uri;	/* libiio URI, or NULL for sysfs */
	const char *sysroot;	/* sysfs root prefix (-p), or NULL */
	const char *device;	/* transceiver label/name, NULL if only one */
	const char *out;	/* output base name: <out>.csv, <out>.png */
	int lane;
	int prescale;
	double mv_per_code;	/* vertical scale, <= 0 when unknown */
	unsigned timeout_s;	/* scan timeout, 0 for none, EYE_TIMEOUT_AUTO */
};

/*
 * Scale the timeout with the expected scan time: the larger of
 * EYE_TIMEOUT_MIN_S and eye_scan_time_max().
 */
#define EYE_TIMEOUT_AUTO	UINT_MAX
#define EYE_TIMEOUT_MIN_S	600

/* Returns 0 on success or a negative errno */
int eye_headless_capture(const struct eye_headless_opts *o);

#endif
