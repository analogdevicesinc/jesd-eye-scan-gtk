/***************************************************************************//**
 *   @file   jesd_eye_math.h
 *   @brief  Eye scan data decoding, BER extrapolation and export helpers
********************************************************************************
* Copyright (c) 2026 Analog Devices, Inc. All rights reserved.
*
* SPDX-License-Identifier: LicenseRef-ADI-BSD-5-Clause
*
* An ADI specific BSD license, which can be found in the top level directory
* of this repository (LICENSE.txt), and also on-line at:
* https://github.com/analogdevicesinc/jesd-eye-scan-gtk/blob/main/LICENSE.txt
*******************************************************************************/

#ifndef JESD_EYE_MATH_H_
#define JESD_EYE_MATH_H_

#include <limits.h>
#include <stdio.h>

#include "jesd_common.h"

/*
 * Nothing in this file depends on GTK, libiio or a display, so the same code
 * serves the GUI, the headless capture mode and the unit tests.
 */

/* Transition density assumed by the dual-Dirac model (random NRZ data). */
#define EYE_RHO_T		0.5
/* Measured points with a BER above this are not used for the Q-scale fit. */
#define EYE_FIT_BER_MAX		1e-3
/* Fallback window when fewer than two points fall inside EYE_FIT_BER_MAX. */
#define EYE_FIT_BER_MAX_RELAXED	1e-2
#define EYE_NUM_TARGETS		3

/* BER levels of the extrapolated contours: 1e-6, 1e-9 and 1e-12. */
extern const double eye_target_ber[EYE_NUM_TARGETS];

/*
 * Parse an eyescan_info string. All forms are accepted:
 *   "x%d,y%d CDRDW: %llu LPM: %d NL: %d LR: %lu"
 *   "x%d,y%d CDRDW: %llu LPM: %d NL: %d LR: %lu XT: %u EXT: %u"
 *   "x%d,y%d CDRDW: %llu LPM: %d NL: %d LR: %lu XT: %u EXT: %u VR: %u"
 * xcvr_type, ext_link_owner and vs_range are set to -1 when absent.
 * gt_interface_path is left untouched. Returns 0 or -EINVAL.
 */
int eyescan_info_parse(const char *buf, struct jesd204b_xcvr_eyescan_info *info);

/*
 * Vertical scale in mV per ES code, from the transceiver type (XT) and the
 * programmed RX_EYESCAN_VS_RANGE (VR). Returns 0 when either is not reported
 * or not known, so the vertical axis stays in codes.
 */
double eye_mv_per_code(const struct jesd204b_xcvr_eyescan_info *info);

/* Size in bytes of one raw eye_data word (4 in LPM mode, 8 in DFE mode). */
size_t eye_word_size(const struct jesd204b_xcvr_eyescan_info *info);

/*
 * Split one raw eye_data word into error and sample (bit) counts.
 * LPM word: [15:0] errors, [31:16] sample count.
 * DFE word: [15:0] errors UT0, [31:16] count UT0, [47:32] errors UT1,
 *           [63:48] count UT1.
 * Each count unit is CDRDW << (1 + prescale) bits.
 */
void eye_decode_word(const struct jesd204b_xcvr_eyescan_info *info,
		     unsigned long long word, unsigned prescale,
		     unsigned long long *errors, unsigned long long *samples);

/*
 * Upper bound of the scan time in seconds: every point at the full sample
 * count (0xFFFF), both UT signs in DFE mode. 0 when the lane rate or the
 * grid size is unknown.
 */
double eye_scan_time_max(const struct jesd204b_xcvr_eyescan_info *info,
			 unsigned prescale);

/*
 * BER of one raw word, as shown by the eye plot. When there are no errors the
 * result is 1/samples, an upper bound rather than a measurement.
 */
double eye_calc_ber(const struct jesd204b_xcvr_eyescan_info *info,
		    unsigned long long word, unsigned prescale);

/* Q-scale: q such that ber = 0.5 * erfc(q / sqrt(2)) (Gaussian tail). */
double eye_q_from_ber(double ber);
double eye_ber_from_q(double q);

/* Straight line Q(pos) = a + b * pos fitted to one edge of the eye. */
struct eye_edge_fit {
	int valid;
	double a;
	double b;
	unsigned npts;
};

/* BER contributed by one fitted edge at position pos (dual-Dirac model). */
double eye_edge_ber(const struct eye_edge_fit *fit, double pos);
/* Position where the fitted edge reaches ber, or NAN without a fit. */
double eye_edge_pos(const struct eye_edge_fit *fit, double ber);

struct eye_grid {
	unsigned hsize;			/* columns (horizontal offsets) */
	unsigned vsize;			/* rows (vertical offsets) */
	unsigned prescale;
	unsigned long long *errors;	/* hsize * vsize, row major */
	unsigned long long *samples;
	double *ber;			/* eye_calc_ber() of each point */
	double *ext;			/* extrapolated BER, NAN if unknown */
	struct eye_edge_fit *row_fit;	/* vsize * 2: [0] left, [1] right */
	struct eye_edge_fit *col_fit;	/* hsize * 2: [0] bottom, [1] top */
};

/* Build a grid from the raw eye_data buffer (hsize * vsize words). */
int eye_grid_init(struct eye_grid *g,
		  const struct jesd204b_xcvr_eyescan_info *info,
		  const void *raw, unsigned prescale);
void eye_grid_free(struct eye_grid *g);

/* Horizontal offset of column x in UI, vertical offset of row y in codes. */
double eye_grid_ui(const struct eye_grid *g, unsigned x);
int eye_grid_code(const struct eye_grid *g, unsigned y);
/* Row of vertical code 0 and column of horizontal offset 0. */
unsigned eye_grid_center_row(const struct eye_grid *g);
unsigned eye_grid_center_col(const struct eye_grid *g);

/* Fit every row and column and fill g->ext. See jesd_eye_math.c. */
void eye_grid_extrapolate(struct eye_grid *g);

struct eye_summary {
	/* Error-free opening through the centre (measured, not extrapolated) */
	double open_h_ui;
	int open_v_codes;
	/* Extrapolated opening at eye_target_ber[], NAN when not available */
	double width_ui[EYE_NUM_TARGETS];
	double height_codes[EYE_NUM_TARGETS];
};

void eye_grid_summary(const struct eye_grid *g, struct eye_summary *s);

struct eye_segment {
	double x0, y0, x1, y1;		/* UI, codes */
};

/*
 * Iso-BER contour of the extrapolated field (marching squares on
 * log10(g->ext)). Cells with an unknown corner are skipped. The caller frees
 * *segs. Returns the number of segments or a negative errno.
 */
int eye_grid_contour(const struct eye_grid *g, double ber,
		     struct eye_segment **segs);

/*
 * CSV export: one line per scan point with
 * horizontal_ui,vertical_code,vertical_mv,samples,errors,ber,ber_extrapolated
 * vertical_mv is left empty when mv_per_code <= 0 (scale unknown).
 */
int eye_write_csv(FILE *f, const struct eye_grid *g, double mv_per_code);

struct eye_plot_opts {
	const char *title_prefix;	/* "JESD204" or "Aurora" */
	unsigned lane;
	unsigned long lane_rate_khz;
	int lpm;
};

/*
 * Write a gnuplot script (terminal already set up by the caller) that draws
 * the statistical eye with measured and extrapolated BER contours, and below
 * it the horizontal bathtub through the vertical centre.
 */
void eye_gnuplot_emit(FILE *gp, const struct eye_grid *g,
		      const struct jesd204b_xcvr_eyescan_info *info,
		      const struct eye_plot_opts *opts);

#endif
