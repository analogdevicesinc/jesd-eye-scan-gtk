/***************************************************************************//**
 *   @file   jesd_eye_math.c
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

/*
 * BER extrapolation method (Q-scale / dual-Dirac)
 * ------------------------------------------------
 * The statistical eye scan measures the BER at every (horizontal, vertical)
 * offset, but only down to the floor set by the sample count (about 1e-7 at
 * prescale 0). Lower BER levels are extrapolated with the dual-Dirac model:
 * near each eye edge the jitter (or noise) is a Dirac pair convolved with a
 * Gaussian of sigma s, so the BER contributed by one edge at position p is
 *
 *	BER_edge(p) = rho_T * 0.5 * erfc(Q(p) / sqrt(2)),  Q(p) = (p - mu) / s
 *
 * with rho_T the transition density (0.5 for random NRZ data). On the
 * Q-scale, Q = sqrt(2) * erfcinv(2 * BER / rho_T), each edge is a straight
 * line in p. For every row (horizontal bathtub at that vertical offset) and
 * every column (vertical bathtub at that horizontal offset):
 *
 *  1. Take the measured points on each side of the eye centre that have at
 *     least one error and a BER <= 1e-3 (1e-2 if fewer than two points
 *     qualify). Points without errors are excluded: their BER is only an
 *     upper bound (1 / samples).
 *  2. Convert each BER to Q (BER / rho_T) and fit Q = a + b * p by least
 *     squares. The slope must point into the eye, otherwise the edge has no
 *     fit.
 *  3. The extrapolated BER of the row (column) at p is the sum of the two
 *     fitted edges.
 *
 * The extrapolated BER of a point is the larger of its row and column values,
 * and never less than its measured BER when that point has errors. Points
 * without any fit stay unknown, and contours are not drawn through them.
 * Contours at 1e-6, 1e-9 and 1e-12 are traced on log10 of this field with
 * marching squares. The horizontal bathtub is the row through vertical code 0,
 * and the eye width at a target BER is the distance between the two fitted
 * edges at that BER (likewise the height in codes on the centre column).
 */

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "jesd_eye_math.h"

#define EYE_SQRT2	1.41421356237309504880
#define EYE_SQRT2PI	2.50662827463100050242
#define EYE_BER_MIN	1e-300

const double eye_target_ber[EYE_NUM_TARGETS] = { 1e-6, 1e-9, 1e-12 };

int eyescan_info_parse(const char *buf, struct jesd204b_xcvr_eyescan_info *info)
{
	unsigned hsize, vsize, lpm, num_lanes, val;
	unsigned long long cdrdw;
	unsigned long lane_rate;
	const char *p;

	if (!buf || !info)
		return -EINVAL;

	if (sscanf(buf, "x%u,y%u CDRDW: %llu LPM: %u NL: %u LR: %lu",
		   &hsize, &vsize, &cdrdw, &lpm, &num_lanes, &lane_rate) != 6)
		return -EINVAL;

	info->es_hsize = hsize;
	info->es_vsize = vsize;
	info->cdr_data_width = cdrdw;
	info->lpm = lpm;
	info->num_lanes = num_lanes;
	info->lane_rate = lane_rate;
	info->xcvr_type = -1;
	info->ext_link_owner = -1;
	info->vs_range = -1;

	/* Optional fields. The leading space keeps " XT:" from matching "EXT:". */
	p = strstr(buf, " XT:");
	if (p && sscanf(p, " XT: %u", &val) == 1)
		info->xcvr_type = val;

	p = strstr(buf, " EXT:");
	if (p && sscanf(p, " EXT: %u", &val) == 1)
		info->ext_link_owner = val;

	p = strstr(buf, " VR:");
	if (p && sscanf(p, " VR: %u", &val) == 1)
		info->vs_range = val;

	return 0;
}

/* XCVR_TYPE values (HDL adi_xilinx_device_info_enc.tcl, Linux xilinx_transceiver.h) */
#define EYE_XT_GTHE3	5
#define EYE_XT_GTYE3	6
#define EYE_XT_GTHE4	8
#define EYE_XT_GTYE4	9

double eye_mv_per_code(const struct jesd204b_xcvr_eyescan_info *info)
{
	/*
	 * RX_EYESCAN_VS_RANGE scale factor, "Sets scale factor for eye scan":
	 * - GTH (GTHE3, GTHE4): UG576 (v1.7.1), RX Margin Analysis attributes:
	 *   00: 1.5, 01: 1.8, 10: 2.2, 11: 2.8 mV/count
	 * - GTY (GTYE3, GTYE4): UG578 (v1.4), RX Margin Analysis attributes:
	 *   00: 1.6, 01: 2.0, 10: 2.4, 11: 3.3 mV/count
	 * Other transceivers (GTXE2 uses ES_VERT_OFFSET without a range) are
	 * left in codes.
	 */
	static const double gth_mv[4] = { 1.5, 1.8, 2.2, 2.8 };
	static const double gty_mv[4] = { 1.6, 2.0, 2.4, 3.3 };

	if (info->vs_range < 0 || info->vs_range > 3)
		return 0;

	switch (info->xcvr_type) {
	case EYE_XT_GTHE3:
	case EYE_XT_GTHE4:
		return gth_mv[info->vs_range];
	case EYE_XT_GTYE3:
	case EYE_XT_GTYE4:
		return gty_mv[info->vs_range];
	default:
		return 0;
	}
}

size_t eye_word_size(const struct jesd204b_xcvr_eyescan_info *info)
{
	return info->lpm ? 4 : 8;
}

void eye_decode_word(const struct jesd204b_xcvr_eyescan_info *info,
		     unsigned long long word, unsigned prescale,
		     unsigned long long *errors, unsigned long long *samples)
{
	unsigned long long unit = info->cdr_data_width << (1 + prescale);

	if (info->lpm) {
		*errors = word & 0xFFFF;
		*samples = unit * ((word >> 16) & 0xFFFF);
	} else {
		*errors = (word & 0xFFFF) + ((word >> 32) & 0xFFFF);
		*samples = unit * (((word >> 16) & 0xFFFF) +
				   ((word >> 48) & 0xFFFF));
	}
}

double eye_scan_time_max(const struct jesd204b_xcvr_eyescan_info *info,
			 unsigned prescale)
{
	double bits;

	if (!info->lane_rate || !info->es_hsize || !info->es_vsize)
		return 0;

	/* lane_rate is in kHz */
	bits = (double)(info->cdr_data_width << (1 + prescale)) * 0xFFFF;
	if (!info->lpm)
		bits *= 2;

	return (double)info->es_hsize * info->es_vsize * bits /
	       ((double)info->lane_rate * 1000);
}

double eye_calc_ber(const struct jesd204b_xcvr_eyescan_info *info,
		    unsigned long long smpl, unsigned prescale)
{
	unsigned long long err_ut0, err_ut1, cnt_ut0, cnt_ut1;
	double ber;

	if (info->lpm) {
		err_ut0 = smpl & 0xFFFF;
		cnt_ut0 = (smpl >> 16) & 0xFFFF;

		if ((err_ut0) == 0) {
			ber = 1 / (double)((info->cdr_data_width << (1 + prescale)) * cnt_ut0);
		} else {
			ber = err_ut0 / (double)((info->cdr_data_width << (1 + prescale)) * cnt_ut0);
		}

	} else {
		err_ut0 = smpl & 0xFFFF;
		err_ut1 = (smpl >> 32) & 0xFFFF;
		cnt_ut0 = (smpl >> 16) & 0xFFFF;
		cnt_ut1 = (smpl >> 48) & 0xFFFF;

		if ((err_ut0 + err_ut1) == 0)
			ber =
				1 / (double)((info->cdr_data_width << (1 + prescale)) *
					     (cnt_ut0 + cnt_ut1));
		else
			ber = (err_ut0 * cnt_ut1 + err_ut1 * cnt_ut0) /
			      (double)(2 * (info->cdr_data_width << (1 + prescale)) * cnt_ut0 * cnt_ut1);
	}

	return ber;
}

/*
 * Inverse of the standard normal CDF: P. J. Acklam's rational approximation
 * (relative error 1.15e-9), refined by one Halley step against erfc().
 */
static double eye_norm_ppf(double p)
{
	static const double a[] = {
		-3.969683028665376e+01, 2.209460984245205e+02,
		-2.759285104469687e+02, 1.383577518672690e+02,
		-3.066479806614716e+01, 2.506628277459239e+00
	};
	static const double b[] = {
		-5.447609879822406e+01, 1.615858368580409e+02,
		-1.556989798598866e+02, 6.680131188771972e+01,
		-1.328068155288572e+01
	};
	static const double c[] = {
		-7.784894002430293e-03, -3.223964580411365e-01,
		-2.400758277161838e+00, -2.549732539343734e+00,
		4.374664141464968e+00, 2.938163982698783e+00
	};
	static const double d[] = {
		7.784695709041462e-03, 3.224671290700398e-01,
		2.445134137142996e+00, 3.754408661907416e+00
	};
	const double p_low = 0.02425;
	double q, r, x, e, u;

	if (p <= 0)
		return -INFINITY;
	if (p >= 1)
		return INFINITY;

	if (p < p_low) {
		q = sqrt(-2 * log(p));
		x = (((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
		    ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1);
	} else if (p <= 1 - p_low) {
		q = p - 0.5;
		r = q * q;
		x = (((((a[0] * r + a[1]) * r + a[2]) * r + a[3]) * r + a[4]) * r + a[5]) * q /
		    (((((b[0] * r + b[1]) * r + b[2]) * r + b[3]) * r + b[4]) * r + 1);
	} else {
		q = sqrt(-2 * log(1 - p));
		x = -(((((c[0] * q + c[1]) * q + c[2]) * q + c[3]) * q + c[4]) * q + c[5]) /
		    ((((d[0] * q + d[1]) * q + d[2]) * q + d[3]) * q + 1);
	}

	e = 0.5 * erfc(-x / EYE_SQRT2) - p;
	u = e * EYE_SQRT2PI * exp(x * x / 2);
	x = x - u / (1 + x * u / 2);

	return x;
}

double eye_q_from_ber(double ber)
{
	return -eye_norm_ppf(ber);
}

double eye_ber_from_q(double q)
{
	return 0.5 * erfc(q / EYE_SQRT2);
}

double eye_edge_ber(const struct eye_edge_fit *fit, double pos)
{
	if (!fit->valid)
		return 0;

	return EYE_RHO_T * eye_ber_from_q(fit->a + fit->b * pos);
}

double eye_edge_pos(const struct eye_edge_fit *fit, double ber)
{
	if (!fit->valid)
		return NAN;

	return (eye_q_from_ber(ber / EYE_RHO_T) - fit->a) / fit->b;
}

/*
 * Least-squares Q-scale fit of one edge. pos/ber/usable describe n points on
 * one side of the eye centre. sign is +1 when Q must grow with pos (left and
 * bottom edges) and -1 otherwise.
 */
static void eye_fit_edge(const double *pos, const double *ber,
			 const unsigned char *usable, unsigned n, int sign,
			 struct eye_edge_fit *f)
{
	static const double limit[] = { EYE_FIT_BER_MAX, EYE_FIT_BER_MAX_RELAXED };
	unsigned i, k, m;

	memset(f, 0, sizeof(*f));

	for (k = 0; k < ARRAY_SIZE(limit); k++) {
		double sx = 0, sy = 0, sxx = 0, sxy = 0, den, a, b, q;

		for (i = 0, m = 0; i < n; i++) {
			if (!usable[i] || ber[i] > limit[k])
				continue;

			q = eye_q_from_ber(ber[i] / EYE_RHO_T);
			sx += pos[i];
			sy += q;
			sxx += pos[i] * pos[i];
			sxy += pos[i] * q;
			m++;
		}

		if (m < 2)
			continue;

		den = m * sxx - sx * sx;
		if (fabs(den) < 1e-30)
			continue;

		b = (m * sxy - sx * sy) / den;
		a = (sy - b * sx) / m;

		if (b * sign <= 0)
			continue;

		f->valid = 1;
		f->a = a;
		f->b = b;
		f->npts = m;
		return;
	}
}

int eye_grid_init(struct eye_grid *g,
		  const struct jesd204b_xcvr_eyescan_info *info,
		  const void *raw, unsigned prescale)
{
	size_t i, cnt;

	memset(g, 0, sizeof(*g));

	if (!info->es_hsize || !info->es_vsize || !raw)
		return -EINVAL;

	if (info->es_vsize > UINT_MAX / info->es_hsize)
		return -EINVAL;

	g->hsize = info->es_hsize;
	g->vsize = info->es_vsize;
	g->prescale = prescale;
	cnt = (size_t)g->hsize * g->vsize;

	g->errors = calloc(cnt, sizeof(*g->errors));
	g->samples = calloc(cnt, sizeof(*g->samples));
	g->ber = calloc(cnt, sizeof(*g->ber));
	g->ext = calloc(cnt, sizeof(*g->ext));
	g->row_fit = calloc((size_t)g->vsize * 2, sizeof(*g->row_fit));
	g->col_fit = calloc((size_t)g->hsize * 2, sizeof(*g->col_fit));

	if (!g->errors || !g->samples || !g->ber || !g->ext ||
	    !g->row_fit || !g->col_fit) {
		eye_grid_free(g);
		return -ENOMEM;
	}

	for (i = 0; i < cnt; i++) {
		unsigned long long word = info->lpm ?
					  ((const unsigned *)raw)[i] :
					  ((const unsigned long long *)raw)[i];

		eye_decode_word(info, word, prescale, &g->errors[i], &g->samples[i]);
		g->ber[i] = eye_calc_ber(info, word, prescale);
		g->ext[i] = NAN;
	}

	return 0;
}

void eye_grid_free(struct eye_grid *g)
{
	free(g->errors);
	free(g->samples);
	free(g->ber);
	free(g->ext);
	free(g->row_fit);
	free(g->col_fit);
	memset(g, 0, sizeof(*g));
}

double eye_grid_ui(const struct eye_grid *g, unsigned x)
{
	/* Same mapping as the historical plot: column hsize / 2 is 0 UI */
	if (g->hsize < 2)
		return 0;

	return ((double)x - (double)(g->hsize / 2)) / (double)(g->hsize - 1);
}

int eye_grid_code(const struct eye_grid *g, unsigned y)
{
	return (int)y - (int)(g->vsize / 2);
}

unsigned eye_grid_center_row(const struct eye_grid *g)
{
	return g->vsize / 2;
}

unsigned eye_grid_center_col(const struct eye_grid *g)
{
	return g->hsize / 2;
}

static int eye_point_usable(const struct eye_grid *g, size_t i)
{
	return g->errors[i] > 0 && g->samples[i] > 0 && g->ber[i] < EYE_RHO_T;
}

static double eye_pair_ber(const struct eye_edge_fit *pair, double pos, int *valid)
{
	*valid = pair[0].valid || pair[1].valid;

	return eye_edge_ber(&pair[0], pos) + eye_edge_ber(&pair[1], pos);
}

void eye_grid_extrapolate(struct eye_grid *g)
{
	unsigned n = MAX(g->hsize, g->vsize);
	unsigned x, y, xc, yc, k;
	unsigned char *usable;
	double *pos, *ber;

	pos = calloc(n, sizeof(*pos));
	ber = calloc(n, sizeof(*ber));
	usable = calloc(n, sizeof(*usable));
	if (!pos || !ber || !usable)
		goto out;

	xc = eye_grid_center_col(g);
	yc = eye_grid_center_row(g);

	/* Horizontal bathtub of every row: left edge x < xc, right edge x > xc */
	for (y = 0; y < g->vsize; y++) {
		for (x = 0, k = 0; x < xc; x++, k++) {
			size_t i = (size_t)y * g->hsize + x;

			pos[k] = eye_grid_ui(g, x);
			ber[k] = g->ber[i];
			usable[k] = eye_point_usable(g, i);
		}
		eye_fit_edge(pos, ber, usable, k, 1, &g->row_fit[y * 2]);

		for (x = xc + 1, k = 0; x < g->hsize; x++, k++) {
			size_t i = (size_t)y * g->hsize + x;

			pos[k] = eye_grid_ui(g, x);
			ber[k] = g->ber[i];
			usable[k] = eye_point_usable(g, i);
		}
		eye_fit_edge(pos, ber, usable, k, -1, &g->row_fit[y * 2 + 1]);
	}

	/* Vertical bathtub of every column: bottom y < yc, top y > yc */
	for (x = 0; x < g->hsize; x++) {
		for (y = 0, k = 0; y < yc; y++, k++) {
			size_t i = (size_t)y * g->hsize + x;

			pos[k] = eye_grid_code(g, y);
			ber[k] = g->ber[i];
			usable[k] = eye_point_usable(g, i);
		}
		eye_fit_edge(pos, ber, usable, k, 1, &g->col_fit[x * 2]);

		for (y = yc + 1, k = 0; y < g->vsize; y++, k++) {
			size_t i = (size_t)y * g->hsize + x;

			pos[k] = eye_grid_code(g, y);
			ber[k] = g->ber[i];
			usable[k] = eye_point_usable(g, i);
		}
		eye_fit_edge(pos, ber, usable, k, -1, &g->col_fit[x * 2 + 1]);
	}

	for (y = 0; y < g->vsize; y++) {
		for (x = 0; x < g->hsize; x++) {
			size_t i = (size_t)y * g->hsize + x;
			int row_ok, col_ok;
			double r, c, e = NAN;

			r = eye_pair_ber(&g->row_fit[y * 2], eye_grid_ui(g, x), &row_ok);
			c = eye_pair_ber(&g->col_fit[x * 2], eye_grid_code(g, y), &col_ok);

			if (row_ok)
				e = r;
			if (col_ok)
				e = isnan(e) ? c : MAX(e, c);
			if (g->errors[i] > 0 && g->samples[i] > 0)
				e = isnan(e) ? g->ber[i] : MAX(e, g->ber[i]);
			if (!isnan(e))
				e = MAX(e, EYE_BER_MIN);

			g->ext[i] = e;
		}
	}

out:
	free(pos);
	free(ber);
	free(usable);
}

static double eye_opening(const struct eye_edge_fit *pair, double ber)
{
	double lo = eye_edge_pos(&pair[0], ber);
	double hi = eye_edge_pos(&pair[1], ber);

	if (isnan(lo) || isnan(hi))
		return NAN;

	return MAX(hi - lo, 0.0);
}

void eye_grid_summary(const struct eye_grid *g, struct eye_summary *s)
{
	int xmin = -1, xmax = -1, ymin = -1, ymax = -1;
	unsigned x, y, k;

	memset(s, 0, sizeof(*s));

	/* Error-free opening, same rows/columns as the historical analysis */
	y = (g->vsize + 1) / 2;
	if (y >= g->vsize)
		y = g->vsize - 1;
	for (x = 0; x < g->hsize; x++) {
		if (!g->errors[(size_t)y * g->hsize + x]) {
			if (xmin == -1)
				xmin = x;
			xmax = x;
		}
	}

	x = (g->hsize + 1) / 2;
	if (x >= g->hsize)
		x = g->hsize - 1;
	for (y = 0; y < g->vsize; y++) {
		if (!g->errors[(size_t)y * g->hsize + x]) {
			if (ymin == -1)
				ymin = y;
			ymax = y;
		}
	}

	if (xmin >= 0)
		s->open_h_ui = (double)(xmax - xmin) / (double)g->hsize;
	if (ymin >= 0)
		s->open_v_codes = ymax - ymin;

	for (k = 0; k < EYE_NUM_TARGETS; k++) {
		s->width_ui[k] = eye_opening(&g->row_fit[eye_grid_center_row(g) * 2],
					     eye_target_ber[k]);
		s->height_codes[k] = eye_opening(&g->col_fit[eye_grid_center_col(g) * 2],
						 eye_target_ber[k]);
	}
}

struct eye_seg_buf {
	struct eye_segment *seg;
	size_t num;
	size_t cap;
};

static int eye_seg_add(struct eye_seg_buf *b, double x0, double y0,
		       double x1, double y1)
{
	if (b->num == b->cap) {
		size_t cap = b->cap ? b->cap * 2 : 64;
		struct eye_segment *n = realloc(b->seg, cap * sizeof(*n));

		if (!n)
			return -ENOMEM;
		b->seg = n;
		b->cap = cap;
	}

	b->seg[b->num].x0 = x0;
	b->seg[b->num].y0 = y0;
	b->seg[b->num].x1 = x1;
	b->seg[b->num].y1 = y1;
	b->num++;

	return 0;
}

int eye_grid_contour(const struct eye_grid *g, double ber,
		     struct eye_segment **segs)
{
	/* Segment endpoints (cell edges) for each marching squares case */
	static const signed char table[16][4] = {
		{ -1, -1, -1, -1 }, { 3, 0, -1, -1 }, { 0, 1, -1, -1 }, { 3, 1, -1, -1 },
		{ 1, 2, -1, -1 },   { -2, -2, -2, -2 }, { 0, 2, -1, -1 }, { 3, 2, -1, -1 },
		{ 2, 3, -1, -1 },   { 0, 2, -1, -1 }, { -2, -2, -2, -2 }, { 1, 2, -1, -1 },
		{ 1, 3, -1, -1 },   { 0, 1, -1, -1 }, { 3, 0, -1, -1 },  { -1, -1, -1, -1 },
	};
	struct eye_seg_buf b = { 0 };
	double t = log10(ber);
	unsigned x, y;

	*segs = NULL;

	if (g->hsize < 2 || g->vsize < 2)
		return 0;

	for (y = 0; y + 1 < g->vsize; y++) {
		for (x = 0; x + 1 < g->hsize; x++) {
			/* corners: 0 (x,y) 1 (x+1,y) 2 (x+1,y+1) 3 (x,y+1) */
			double v[4], px[4], py[4], ex[4], ey[4];
			signed char e[4];
			int c, j, idx = 0;

			v[0] = g->ext[(size_t)y * g->hsize + x];
			v[1] = g->ext[(size_t)y * g->hsize + x + 1];
			v[2] = g->ext[(size_t)(y + 1) * g->hsize + x + 1];
			v[3] = g->ext[(size_t)(y + 1) * g->hsize + x];

			if (isnan(v[0]) || isnan(v[1]) || isnan(v[2]) || isnan(v[3]))
				continue;

			for (c = 0; c < 4; c++) {
				v[c] = log10(v[c]);
				if (v[c] > t)
					idx |= 1 << c;
			}

			if (idx == 0 || idx == 15)
				continue;

			px[0] = eye_grid_ui(g, x);
			py[0] = eye_grid_code(g, y);
			px[1] = eye_grid_ui(g, x + 1);
			py[1] = py[0];
			px[2] = px[1];
			py[2] = eye_grid_code(g, y + 1);
			px[3] = px[0];
			py[3] = py[2];

			/* edge k runs from corner k to corner (k + 1) % 4 */
			for (c = 0; c < 4; c++) {
				int d = (c + 1) % 4;
				double f = (v[d] != v[c]) ? (t - v[c]) / (v[d] - v[c]) : 0.5;

				ex[c] = px[c] + f * (px[d] - px[c]);
				ey[c] = py[c] + f * (py[d] - py[c]);
			}

			memcpy(e, table[idx], sizeof(e));
			if (e[0] == -2) {
				/* Saddle: decide with the cell centre value */
				int centre_high = (v[0] + v[1] + v[2] + v[3]) / 4 > t;

				if ((idx == 5) == centre_high) {
					/* high corners joined: cut off the low ones */
					e[0] = 0; e[1] = 1; e[2] = 2; e[3] = 3;
				} else {
					e[0] = 3; e[1] = 0; e[2] = 1; e[3] = 2;
				}
			}

			for (j = 0; j < 4 && e[j] >= 0; j += 2) {
				if (eye_seg_add(&b, ex[e[j]], ey[e[j]],
						ex[e[j + 1]], ey[e[j + 1]])) {
					free(b.seg);
					return -ENOMEM;
				}
			}
		}
	}

	*segs = b.seg;

	return (int)b.num;
}

int eye_write_csv(FILE *f, const struct eye_grid *g, double mv_per_code)
{
	unsigned x, y;

	fprintf(f, "horizontal_ui,vertical_code,vertical_mv,samples,errors,ber,ber_extrapolated\n");

	for (y = 0; y < g->vsize; y++) {
		for (x = 0; x < g->hsize; x++) {
			size_t i = (size_t)y * g->hsize + x;
			int code = eye_grid_code(g, y);

			fprintf(f, "%.6f,%d,", eye_grid_ui(g, x), code);
			if (mv_per_code > 0)
				fprintf(f, "%.3f", code * mv_per_code);
			fprintf(f, ",%llu,%llu,", g->samples[i], g->errors[i]);
			if (g->samples[i])
				fprintf(f, "%.6e", g->ber[i]);
			fprintf(f, ",");
			if (!isnan(g->ext[i]))
				fprintf(f, "%.6e", g->ext[i]);
			fprintf(f, "\n");
		}
	}

	return ferror(f) ? -EIO : 0;
}

static const char *const eye_target_color[EYE_NUM_TARGETS] = {
	"#00ff00", "#00ffff", "#ff00ff"
};

void eye_gnuplot_emit(FILE *gp, const struct eye_grid *g,
		      const struct jesd204b_xcvr_eyescan_info *info,
		      const struct eye_plot_opts *opts)
{
	struct eye_segment *segs[EYE_NUM_TARGETS];
	int nsegs[EYE_NUM_TARGETS];
	const struct eye_edge_fit *bt = &g->row_fit[eye_grid_center_row(g) * 2];
	unsigned yc = eye_grid_center_row(g);
	double max_ber = eye_calc_ber(info, 0xFFFF0000FFFF0000ULL, g->prescale);
	struct eye_summary s;
	unsigned x, k, n;
	size_t i, cnt = (size_t)g->hsize * g->vsize;

	eye_grid_summary(g, &s);

	for (k = 0; k < EYE_NUM_TARGETS; k++) {
		nsegs[k] = eye_grid_contour(g, eye_target_ber[k], &segs[k]);
		if (nsegs[k] < 0)
			nsegs[k] = 0;
	}

	fprintf(gp, "set decimalsign locale\n");
	fprintf(gp, "set multiplot\n");

	/* Statistical eye with measured and extrapolated contours */
	fprintf(gp, "set origin 0,0.3\n");
	fprintf(gp, "set size 1,0.7\n");
	fprintf(gp, "set view map\n");
	fprintf(gp, "unset label\n");
	fprintf(gp, "set ylabel 'Vertical Offset (CODES)'\n");
	fprintf(gp, "set xlabel 'Horizontal Offset (UI)'\n");
	fprintf(gp, "set palette rgbformulae 7,5,15\n");
	fprintf(gp, "set title '%s Lane%u @ %.2f Gbps %s (Max BER %.1e)'\n",
		opts->title_prefix ? opts->title_prefix : "JESD204", opts->lane,
		(double)opts->lane_rate_khz / 1000000, opts->lpm ? "LPM" : "DFE",
		max_ber);
	fprintf(gp,
		"set label 'Xilinx 2D Statistical Eye Scan' at graph 0.0,1.08 left front\n");
	fprintf(gp, "set grid xtics ytics front lc rgb 'grey'\n");
	fprintf(gp, "set cblabel 'BER 10E'\n");
	/* One row in the empty band above the scan area, clear of the eye */
	fprintf(gp, "set key inside center top horizontal maxrows 1 width -2 samplen 2\n");
	fprintf(gp,
		"set arrow from -0.175,0 to 0,22.5 nohead front lw 1 lc rgb \'white\'\n");
	fprintf(gp,
		"set arrow from 0,22.5 to 0.175,0 nohead front lw 1 lc rgb \'white\'\n");
	fprintf(gp,
		"set arrow from 0.175,0 to 0,-22.5 nohead front lw 1 lc rgb \'white\'\n");
	fprintf(gp,
		"set arrow from 0,-22.5 to -0.175,0 nohead front lw 1 lc rgb \'white\'\n");
	fprintf(gp, "set label 'MASK' at 0,0 center front tc rgb 'white'\n");
	fprintf(gp, "set label 'Eye-Opening:' at -0.48,-90 front\n");
	fprintf(gp, "set label 'H: %.3f (UI)' at -0.48,-105 front\n", s.open_h_ui);
	if (eye_mv_per_code(info) > 0)
		fprintf(gp, "set label 'V: %d (CODES) %.1f (mV)' at -0.48,-120 front\n",
			s.open_v_codes, s.open_v_codes * eye_mv_per_code(info));
	else
		fprintf(gp, "set label 'V: %d (CODES)' at -0.48,-120 front\n", s.open_v_codes);

	fprintf(gp, "splot '-' using 2:1:(log10($3)) with pm3d notitle");
	for (k = 0; k < EYE_NUM_TARGETS; k++) {
		if (!nsegs[k])
			continue;
		fprintf(gp, ", '-' using 1:2:3 with lines nocontours lw 2 dt %u lc rgb '%s' title 'BER %.0e (extrap.)'",
			k + 1, eye_target_color[k], eye_target_ber[k]);
	}
	fprintf(gp, "\n");

	for (i = 0; i < cnt; i++) {
		if (i % g->hsize == 0)
			fprintf(gp, "\n");

		fprintf(gp, "%f %f %e\n",
			((float)(i / g->hsize) - (g->vsize / 2)),
			((float)(i % g->hsize) - (g->hsize / 2)) / (g->hsize - 1),
			g->ber[i]);
	}
	fprintf(gp, "e\n");

	for (k = 0; k < EYE_NUM_TARGETS; k++) {
		int j;

		if (!nsegs[k])
			continue;

		/*
		 * One scan with a NaN point after each segment: gnuplot breaks the
		 * line there. Blank lines would make splot treat the segments as a
		 * grid (cross-hatched, and warned about by "set contour").
		 */
		for (j = 0; j < nsegs[k]; j++)
			fprintf(gp, "%f %f %f\n%f %f %f\nNaN NaN NaN\n",
				segs[k][j].x0, segs[k][j].y0, log10(eye_target_ber[k]),
				segs[k][j].x1, segs[k][j].y1, log10(eye_target_ber[k]));
		fprintf(gp, "e\n");
		free(segs[k]);
	}

	/* Horizontal bathtub through vertical code 0 */
	fprintf(gp, "set origin 0,0\n");
	fprintf(gp, "set size 1,0.3\n");
	fprintf(gp, "unset contour\n");
	fprintf(gp, "unset label\n");
	fprintf(gp, "unset arrow\n");
	fprintf(gp, "set title 'Horizontal bathtub at vertical offset 0 (dual-Dirac extrapolation)'\n");
	fprintf(gp, "set xlabel 'Horizontal Offset (UI)'\n");
	fprintf(gp, "set ylabel 'BER'\n");
	fprintf(gp, "set logscale y\n");
	fprintf(gp, "set format y '1e%%L'\n");
	fprintf(gp, "set xrange [-0.5:0.5]\n");
	fprintf(gp, "set yrange [1e-15:1]\n");
	fprintf(gp, "set ytics 1e-15,1000,1\n");
	/* Drop the eye panel key layout before setting the bathtub key */
	fprintf(gp, "set key default\n");
	fprintf(gp, "set key outside right top vertical\n");

	for (k = 0; k < EYE_NUM_TARGETS; k++) {
		if (isnan(s.width_ui[k]))
			fprintf(gp, "set label 'W(%.0e): n/a' at graph 0.02,%.2f front\n",
				eye_target_ber[k], 0.30 - 0.12 * k);
		else
			fprintf(gp, "set label 'W(%.0e): %.3f UI' at graph 0.02,%.2f front\n",
				eye_target_ber[k], s.width_ui[k], 0.30 - 0.12 * k);
	}

	fprintf(gp, "plot '-' using 1:2 with points pt 7 ps 0.6 lc rgb 'blue' title 'measured'");
	fprintf(gp, ", '-' using 1:2 with points pt 6 ps 0.6 lc rgb 'grey' title 'no errors (<1/N)'");
	if (bt[0].valid || bt[1].valid)
		fprintf(gp, ", '-' using 1:2 with lines lw 2 lc rgb 'red' title 'dual-Dirac'");
	for (k = 0; k < EYE_NUM_TARGETS; k++)
		fprintf(gp, ", %e with lines dt 2 lc rgb 'black' notitle", eye_target_ber[k]);
	fprintf(gp, "\n");

	/* Each data block gets at least one point so gnuplot never sees it empty */
	for (x = 0, n = 0; x < g->hsize; x++) {
		i = (size_t)yc * g->hsize + x;
		if (g->errors[i] && g->samples[i]) {
			fprintf(gp, "%f %e\n", eye_grid_ui(g, x), g->ber[i]);
			n++;
		}
	}
	if (!n)
		fprintf(gp, "0 NaN\n");
	fprintf(gp, "e\n");

	for (x = 0, n = 0; x < g->hsize; x++) {
		i = (size_t)yc * g->hsize + x;
		if (!g->errors[i] && g->samples[i]) {
			fprintf(gp, "%f %e\n", eye_grid_ui(g, x), g->ber[i]);
			n++;
		}
	}
	if (!n)
		fprintf(gp, "0 NaN\n");
	fprintf(gp, "e\n");

	if (bt[0].valid || bt[1].valid) {
		for (n = 0; n <= 400; n++) {
			double u = -0.5 + n / 400.0;
			double e = eye_edge_ber(&bt[0], u) + eye_edge_ber(&bt[1], u);

			if (e >= 1e-15)
				fprintf(gp, "%f %e\n", u, e);
			else
				fprintf(gp, "\n");
		}
		fprintf(gp, "e\n");
	}

	fprintf(gp, "unset multiplot\n");
	fflush(gp);
}
