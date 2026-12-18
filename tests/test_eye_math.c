/***************************************************************************//**
 *   @file   test_eye_math.c
 *   @brief  Unit tests for eyescan_info parsing, the eye BER math and the
 *           Aurora status helpers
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
 * Run without arguments for the unit tests. With
 * "--make-fake-sysfs <root>" it instead writes a fake sysfs tree (one Aurora
 * transceiver with a synthetic eye and its axi-aurora-status device) for the
 * headless end-to-end test.
 */

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "jesd_eye_math.h"

static int failures;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
		failures++; \
	} \
} while (0)

#define CHECK_NEAR(a, b, tol) do { \
	double __a = (a), __b = (b); \
	if (!(fabs(__a - __b) <= (tol))) { \
		fprintf(stderr, "%s:%d: CHECK_NEAR failed: %s = %g, expected %g +- %g\n", \
			__FILE__, __LINE__, #a, __a, __b, (double)(tol)); \
		failures++; \
	} \
} while (0)

/* Synthetic eye: dual-Dirac edges with Gaussian sigma in both directions */
#define SYN_HSIZE	65
#define SYN_VSIZE	255
#define SYN_CDRDW	40
#define SYN_PRESCALE	6
#define SYN_MU_L	(-0.30)
#define SYN_MU_R	0.30
#define SYN_SIGMA_H	0.03
#define SYN_MU_B	(-60.0)
#define SYN_MU_T	60.0
#define SYN_SIGMA_V	8.0

static double syn_ber(double u, double code)
{
	double ber = 0;

	ber += EYE_RHO_T * eye_ber_from_q((u - SYN_MU_L) / SYN_SIGMA_H);
	ber += EYE_RHO_T * eye_ber_from_q((SYN_MU_R - u) / SYN_SIGMA_H);
	ber += EYE_RHO_T * eye_ber_from_q((code - SYN_MU_B) / SYN_SIGMA_V);
	ber += EYE_RHO_T * eye_ber_from_q((SYN_MU_T - code) / SYN_SIGMA_V);

	return ber > 0.5 ? 0.5 : ber;
}

/* DFE words as the ES engine writes them; the counter saturates at 0xFFFF */
static unsigned long long *syn_eye(void)
{
	unsigned long long *raw = calloc(SYN_HSIZE * SYN_VSIZE, sizeof(*raw));
	double unit = (double)(SYN_CDRDW << (1 + SYN_PRESCALE));
	unsigned x, y;

	if (!raw)
		return NULL;

	for (y = 0; y < SYN_VSIZE; y++) {
		for (x = 0; x < SYN_HSIZE; x++) {
			double u = ((double)x - SYN_HSIZE / 2) / (SYN_HSIZE - 1);
			double code = (double)y - SYN_VSIZE / 2;
			double ber = syn_ber(u, code);
			double e = ber * unit * 0xFFFF;
			unsigned long long err, cnt = 0xFFFF;

			if (e > 0xFFFF) {
				err = 0xFFFF;
				cnt = (unsigned long long)ceil(0xFFFF / (ber * unit));
			} else {
				err = (unsigned long long)llround(e);
			}

			raw[y * SYN_HSIZE + x] = err | (cnt << 16) | (err << 32) | (cnt << 48);
		}
	}

	return raw;
}

static void syn_info(struct jesd204b_xcvr_eyescan_info *info)
{
	memset(info, 0, sizeof(*info));
	info->es_hsize = SYN_HSIZE;
	info->es_vsize = SYN_VSIZE;
	info->cdr_data_width = SYN_CDRDW;
	info->lpm = 0;
	info->num_lanes = 1;
	info->lane_rate = 10312500;
	info->xcvr_type = 8;
	info->ext_link_owner = 1;
	info->vs_range = 0;
}

static void test_parse(void)
{
	struct jesd204b_xcvr_eyescan_info info;

	memset(&info, 0xAA, sizeof(info));
	CHECK(eyescan_info_parse("x65,y255 CDRDW: 40 LPM: 0 NL: 4 LR: 10312500\n",
				 &info) == 0);
	CHECK(info.es_hsize == 65);
	CHECK(info.es_vsize == 255);
	CHECK(info.cdr_data_width == 40);
	CHECK(info.lpm == 0);
	CHECK(info.num_lanes == 4);
	CHECK(info.lane_rate == 10312500);
	CHECK(info.xcvr_type == -1);
	CHECK(info.ext_link_owner == -1);
	CHECK(info.vs_range == -1);
	CHECK(eye_mv_per_code(&info) == 0);

	CHECK(eyescan_info_parse("x33,y255 CDRDW: 40 LPM: 1 NL: 1 LR: 6250000 XT: 8 EXT: 1\n",
				 &info) == 0);
	CHECK(info.es_hsize == 33);
	CHECK(info.lpm == 1);
	CHECK(info.num_lanes == 1);
	CHECK(info.lane_rate == 6250000);
	CHECK(info.xcvr_type == 8);
	CHECK(info.ext_link_owner == 1);
	/* v1 form: no VR, so no vertical scale */
	CHECK(info.vs_range == -1);
	CHECK(eye_mv_per_code(&info) == 0);

	/* v2 form */
	CHECK(eyescan_info_parse("x65,y255 CDRDW: 40 LPM: 0 NL: 1 LR: 10312500 XT: 8 EXT: 1 VR: 2\n",
				 &info) == 0);
	CHECK(info.lane_rate == 10312500);
	CHECK(info.xcvr_type == 8);
	CHECK(info.ext_link_owner == 1);
	CHECK(info.vs_range == 2);

	CHECK(eyescan_info_parse("x65,y255 CDRDW: 40 LPM: 0 NL: 2 LR: 12500000 XT: 5 EXT: 0",
				 &info) == 0);
	CHECK(info.xcvr_type == 5);
	CHECK(info.ext_link_owner == 0);

	/* XT without EXT, and the reverse order, still parse field by field */
	CHECK(eyescan_info_parse("x65,y255 CDRDW: 40 LPM: 0 NL: 2 LR: 1 XT: 9\n", &info) == 0);
	CHECK(info.xcvr_type == 9);
	CHECK(info.ext_link_owner == -1);
	CHECK(eyescan_info_parse("x65,y255 CDRDW: 40 LPM: 0 NL: 2 LR: 1 EXT: 1 XT: 3\n", &info) == 0);
	CHECK(info.xcvr_type == 3);
	CHECK(info.ext_link_owner == 1);

	CHECK(eyescan_info_parse("x65,y255 CDRDW: 40 LPM: 0", &info) == -EINVAL);
}

static void test_mv_per_code(void)
{
	/* UG576 (GTH) and UG578 (GTY) RX_EYESCAN_VS_RANGE scale factors */
	static const struct {
		int xt, vr;
		double mv;
	} t[] = {
		{ 8, 0, 1.5 }, { 8, 1, 1.8 }, { 8, 2, 2.2 }, { 8, 3, 2.8 },	/* GTHE4 */
		{ 5, 0, 1.5 }, { 5, 3, 2.8 },					/* GTHE3 */
		{ 9, 0, 1.6 }, { 9, 1, 2.0 }, { 9, 2, 2.4 }, { 9, 3, 3.3 },	/* GTYE4 */
		{ 6, 3, 3.3 },							/* GTYE3 */
		{ 2, 0, 0 },	/* GTXE2: no range attribute, stays in codes */
		{ 13, 0, 0 },	/* GTME5: no fabric eye scan */
		{ -1, 0, 0 },	/* XT not reported */
		{ 8, -1, 0 },	/* VR not reported */
		{ 8, 4, 0 },	/* VR out of range */
	};
	struct jesd204b_xcvr_eyescan_info info;
	unsigned i;

	memset(&info, 0, sizeof(info));
	for (i = 0; i < ARRAY_SIZE(t); i++) {
		info.xcvr_type = t[i].xt;
		info.vs_range = t[i].vr;
		CHECK_NEAR(eye_mv_per_code(&info), t[i].mv, 1e-12);
	}

	CHECK(eyescan_info_parse("x65,y255 CDRDW: 40 LPM: 1 NL: 1 LR: 25781250 XT: 9 EXT: 1 VR: 3",
				 &info) == 0);
	CHECK_NEAR(eye_mv_per_code(&info), 3.3, 1e-12);
	CHECK(eyescan_info_parse("x65,y255 CDRDW: 40 LPM: 1 NL: 1 LR: 25781250 XT: 9 EXT: 1",
				 &info) == 0);
	CHECK(eye_mv_per_code(&info) == 0);
	CHECK(eyescan_info_parse("garbage", &info) == -EINVAL);
	CHECK(eyescan_info_parse("", &info) == -EINVAL);
}

static void test_qscale(void)
{
	double b;

	CHECK_NEAR(eye_q_from_ber(1e-6), 4.753, 1e-3);
	CHECK_NEAR(eye_q_from_ber(1e-9), 5.998, 1e-3);
	CHECK_NEAR(eye_q_from_ber(1e-12), 7.034, 1e-3);
	CHECK_NEAR(eye_q_from_ber(0.5), 0.0, 1e-9);
	CHECK_NEAR(eye_q_from_ber(0.1), 1.2816, 1e-3);

	for (b = 1e-15; b < 0.4; b *= 7.3)
		CHECK_NEAR(eye_ber_from_q(eye_q_from_ber(b)) / b, 1.0, 1e-6);
}

static void test_decode(void)
{
	struct jesd204b_xcvr_eyescan_info info;
	unsigned long long err, smp, word;

	syn_info(&info);

	word = 3ULL | (100ULL << 16) | (5ULL << 32) | (200ULL << 48);
	eye_decode_word(&info, word, 2, &err, &smp);
	CHECK(err == 8);
	CHECK(smp == (40ULL << 3) * 300);
	/* Legacy formula: (e0 * c1 + e1 * c0) / (2 * unit * c0 * c1) */
	CHECK_NEAR(eye_calc_ber(&info, word, 2),
		   (3.0 * 200 + 5.0 * 100) / (2.0 * 320 * 100 * 200), 1e-15);

	word = 0xFFFF0000FFFF0000ULL;
	eye_decode_word(&info, word, 0, &err, &smp);
	CHECK(err == 0);
	CHECK(smp == 80ULL * 2 * 0xFFFF);
	CHECK_NEAR(eye_calc_ber(&info, word, 0), 1.0 / (80.0 * 2 * 0xFFFF), 1e-20);

	info.lpm = 1;
	word = 7ULL | (1000ULL << 16);
	eye_decode_word(&info, word, 1, &err, &smp);
	CHECK(err == 7);
	CHECK(smp == (40ULL << 2) * 1000);
	CHECK_NEAR(eye_calc_ber(&info, word, 1), 7.0 / (160.0 * 1000), 1e-15);
	CHECK(eye_word_size(&info) == 4);
	info.lpm = 0;
	CHECK(eye_word_size(&info) == 8);
}

static void test_synthetic_eye(void)
{
	struct jesd204b_xcvr_eyescan_info info;
	struct eye_grid g;
	struct eye_summary s;
	unsigned long long *raw = syn_eye();
	unsigned yc, k;

	syn_info(&info);
	CHECK(raw != NULL);
	if (!raw)
		return;

	CHECK(eye_grid_init(&g, &info, raw, SYN_PRESCALE) == 0);
	eye_grid_extrapolate(&g);

	yc = eye_grid_center_row(&g);
	CHECK(eye_grid_code(&g, yc) == 0);
	CHECK_NEAR(eye_grid_ui(&g, eye_grid_center_col(&g)), 0.0, 1e-12);
	CHECK_NEAR(eye_grid_ui(&g, 0), -0.5, 1e-12);
	CHECK_NEAR(eye_grid_ui(&g, SYN_HSIZE - 1), 0.5, 1e-12);

	/* The bathtub row must recover the model edges */
	CHECK(g.row_fit[yc * 2].valid);
	CHECK(g.row_fit[yc * 2 + 1].valid);
	CHECK(g.row_fit[yc * 2].npts >= 3);
	CHECK_NEAR(1.0 / g.row_fit[yc * 2].b, SYN_SIGMA_H, 0.003);
	CHECK_NEAR(-1.0 / g.row_fit[yc * 2 + 1].b, SYN_SIGMA_H, 0.003);

	eye_grid_summary(&g, &s);
	for (k = 0; k < EYE_NUM_TARGETS; k++) {
		double q = eye_q_from_ber(eye_target_ber[k] / EYE_RHO_T);
		double w = (SYN_MU_R - SYN_MU_L) - 2 * SYN_SIGMA_H * q;
		double h = (SYN_MU_T - SYN_MU_B) - 2 * SYN_SIGMA_V * q;

		CHECK_NEAR(eye_edge_pos(&g.row_fit[yc * 2], eye_target_ber[k]),
			   SYN_MU_L + SYN_SIGMA_H * q, 0.01);
		CHECK_NEAR(s.width_ui[k], w, 0.015);
		CHECK_NEAR(s.height_codes[k], h, 3.0);
	}
	/* Narrower at lower BER */
	CHECK(s.width_ui[0] > s.width_ui[1] && s.width_ui[1] > s.width_ui[2]);
	CHECK(s.open_h_ui > s.width_ui[2]);
	CHECK(s.open_v_codes > 0);

	/* Extrapolated field: tiny at the centre, consistent with the fit */
	CHECK(g.ext[yc * SYN_HSIZE + SYN_HSIZE / 2] < 1e-12);
	CHECK(g.ext[yc * SYN_HSIZE] >= g.ber[yc * SYN_HSIZE]);

	/* Contours: nested and crossing the centre row at the model edges */
	{
		struct eye_segment *seg[EYE_NUM_TARGETS];
		double maxx[EYE_NUM_TARGETS];
		int n[EYE_NUM_TARGETS], j;

		for (k = 0; k < EYE_NUM_TARGETS; k++) {
			double q = eye_q_from_ber(eye_target_ber[k] / EYE_RHO_T);
			double xr = SYN_MU_R - SYN_SIGMA_H * q;
			double best = 1e9;

			n[k] = eye_grid_contour(&g, eye_target_ber[k], &seg[k]);
			CHECK(n[k] > 10);
			maxx[k] = 0;
			for (j = 0; j < n[k]; j++) {
				maxx[k] = MAX(maxx[k], MAX(fabs(seg[k][j].x0), fabs(seg[k][j].x1)));
				if (seg[k][j].y0 == 0 && fabs(seg[k][j].x0 - xr) < fabs(best - xr))
					best = seg[k][j].x0;
				if (seg[k][j].y1 == 0 && fabs(seg[k][j].x1 - xr) < fabs(best - xr))
					best = seg[k][j].x1;
			}
			CHECK_NEAR(best, xr, 0.02);
			free(seg[k]);
		}
		CHECK(maxx[0] > maxx[1] && maxx[1] > maxx[2]);
	}

	/* CSV export */
	{
		FILE *f = tmpfile();
		char line[256];
		unsigned lines = 0, found = 0;

		CHECK(f != NULL);
		if (f) {
			CHECK(eye_write_csv(f, &g, 0) == 0);
			rewind(f);
			CHECK(fgets(line, sizeof(line), f) != NULL);
			CHECK(!strcmp(line, "horizontal_ui,vertical_code,vertical_mv,samples,errors,ber,ber_extrapolated\n"));
			while (fgets(line, sizeof(line), f)) {
				double u, ber;
				int code;
				unsigned long long smp, err;

				lines++;
				/* Centre point: "0.000000,0,,<samples>,0,<ber>,<ext>" */
				if (sscanf(line, "%lf,%d,,%llu,%llu,%lf,", &u, &code, &smp, &err, &ber) == 5 &&
				    code == 0 && fabs(u) < 1e-9) {
					found = 1;
					CHECK(err == 0);
					CHECK(smp == (unsigned long long)(SYN_CDRDW << (1 + SYN_PRESCALE)) * 2 * 0xFFFF);
					CHECK_NEAR(ber * smp, 1.0, 1e-3);
				}
			}
			CHECK(lines == SYN_HSIZE * SYN_VSIZE);
			CHECK(found);
			fclose(f);
		}

		f = tmpfile();
		CHECK(f != NULL);
		if (f) {
			CHECK(eye_write_csv(f, &g, 1.5) == 0);
			rewind(f);
			CHECK(fgets(line, sizeof(line), f) != NULL);
			CHECK(fgets(line, sizeof(line), f) != NULL);
			/* first row is code -127 */
			CHECK(!strncmp(line, "-0.500000,-127,-190.500,", 24));
			fclose(f);
		}
	}

	/* gnuplot script: both panels and the extrapolated contours */
	{
		FILE *f = tmpfile();
		struct eye_plot_opts o = { "Aurora", 0, info.lane_rate, info.lpm };
		char *buf;
		long len;

		CHECK(f != NULL);
		if (f) {
			eye_gnuplot_emit(f, &g, &info, &o);
			len = ftell(f);
			rewind(f);
			buf = calloc(1, len + 1);
			CHECK(buf && fread(buf, 1, len, f) == (size_t)len);
			if (buf) {
				CHECK(strstr(buf, "set multiplot") != NULL);
				CHECK(strstr(buf, "Aurora Lane0 @ 10.31 Gbps DFE") != NULL);
				CHECK(strstr(buf, "title 'BER 1e-06 (extrap.)'") != NULL);
				CHECK(strstr(buf, "title 'BER 1e-12 (extrap.)'") != NULL);
				CHECK(strstr(buf, "Horizontal bathtub") != NULL);
				CHECK(strstr(buf, "'dual-Dirac'") != NULL);
				CHECK(strstr(buf, "unset multiplot") != NULL);
			}
			free(buf);
			fclose(f);
		}
	}

	eye_grid_free(&g);
	free(raw);
}

static void test_closed_eye(void)
{
	struct jesd204b_xcvr_eyescan_info info;
	unsigned long long *raw = calloc(SYN_HSIZE * SYN_VSIZE, sizeof(*raw));
	struct eye_segment *seg;
	struct eye_summary s;
	struct eye_grid g;
	unsigned i;

	syn_info(&info);
	CHECK(raw != NULL);
	if (!raw)
		return;

	/* BER 0.5 everywhere: nothing to fit, no contour, no crash */
	for (i = 0; i < SYN_HSIZE * SYN_VSIZE; i++)
		raw[i] = 0xFFFFULL | (1ULL << 16) | (0xFFFFULL << 32) | (1ULL << 48);

	CHECK(eye_grid_init(&g, &info, raw, 0) == 0);
	eye_grid_extrapolate(&g);
	eye_grid_summary(&g, &s);
	CHECK(isnan(s.width_ui[2]));
	CHECK(s.open_h_ui == 0);
	CHECK(eye_grid_contour(&g, 1e-12, &seg) == 0);
	free(seg);
	eye_grid_free(&g);

	/* Counter value 0 must not divide by zero in the CSV */
	memset(raw, 0, SYN_HSIZE * SYN_VSIZE * sizeof(*raw));
	CHECK(eye_grid_init(&g, &info, raw, 0) == 0);
	eye_grid_extrapolate(&g);
	{
		FILE *f = tmpfile();

		CHECK(f && eye_write_csv(f, &g, 0) == 0);
		if (f)
			fclose(f);
	}
	eye_grid_free(&g);
	free(raw);
}

static void test_aurora(void)
{
	struct jesd_aurora_dev devs[2];
	struct jesd_aurora_status st;
	char buf[32];

	memset(devs, 0, sizeof(devs));
	strcpy(devs[0].name, "aurora-a");
	strcpy(devs[0].xcvr_label, "axi-adxcvr-aurora-a");
	strcpy(devs[1].name, "aurora-b");
	strcpy(devs[1].xcvr_label, "axi-adxcvr-aurora-b");

	/* libiio paths as the GUI and headless mode build them */
	CHECK(jesd_aurora_find_for_xcvr(devs, 2, "iio:context/iio:axi-adxcvr-aurora-b") == 1);
	CHECK(jesd_aurora_find_for_xcvr(devs, 2, "iio:axi-adxcvr-aurora-a") == 0);
	CHECK(jesd_aurora_find_for_xcvr(devs, 2, "iio:context/iio:axi-adxcvr-rx") == -1);
	/* sysfs: platform device name (DT label is covered by the headless test) */
	CHECK(jesd_aurora_find_for_xcvr(devs, 2, "/nonexistent/axi_adxcvr/axi-adxcvr-aurora-b") == 1);
	CHECK(jesd_aurora_find_for_xcvr(devs, 2, "/nonexistent/axi_adxcvr/84a60000.axi-adxcvr") == -1);

	CHECK(jesd_aurora_find_item(devs, 2, AURORA_ITEM_PREFIX "aurora-b") == 1);
	CHECK(jesd_aurora_find_item(devs, 2, "iio:axi-jesd204-rx") == -1);
	CHECK(jesd_aurora_find_item(devs, 2, NULL) == -1);

	memset(&st, 0, sizeof(st));
	st.valid = (1U << AURORA_NUM_ATTRS) - 1;
	st.val[AURORA_CHANNEL_UP] = 1;
	st.val[AURORA_SOFT_ERRORS] = 2;
	st.val[AURORA_NUM_LANES] = 2;
	st.val[AURORA_LANE_UP_MASK] = 1;
	st.val[AURORA_PAYLOAD_WORDS] = 18446744073709551615ULL;
	CHECK(jesd_aurora_value_ok(&st, AURORA_CHANNEL_UP) == 1);
	CHECK(jesd_aurora_value_ok(&st, AURORA_SOFT_ERRORS) == 0);
	CHECK(jesd_aurora_value_ok(&st, AURORA_HARD_ERRORS) == 1);
	CHECK(jesd_aurora_value_ok(&st, AURORA_MMCM_LOCKED) == 0);
	CHECK(jesd_aurora_value_ok(&st, AURORA_LANE_UP_MASK) == 0);
	st.val[AURORA_LANE_UP_MASK] = 3;
	CHECK(jesd_aurora_value_ok(&st, AURORA_LANE_UP_MASK) == 1);
	CHECK(jesd_aurora_value_ok(&st, AURORA_PAYLOAD_WORDS) == -1);
	jesd_aurora_format(&st, AURORA_LANE_UP_MASK, buf, sizeof(buf));
	CHECK(!strcmp(buf, "0x3"));
	jesd_aurora_format(&st, AURORA_PAYLOAD_WORDS, buf, sizeof(buf));
	CHECK(!strcmp(buf, "18446744073709551615"));
	st.valid &= ~(1U << AURORA_LINK_DROPS);
	jesd_aurora_format(&st, AURORA_LINK_DROPS, buf, sizeof(buf));
	CHECK(!strcmp(buf, "N/A"));
	CHECK(jesd_aurora_value_ok(&st, AURORA_LINK_DROPS) == -1);
}

static int write_file(const char *dir, const char *name, const void *data, size_t len)
{
	char path[PATH_MAX];
	FILE *f;
	size_t n;

	snprintf(path, sizeof(path), "%s/%s", dir, name);
	f = fopen(path, "w");
	if (!f) {
		perror(path);
		return -1;
	}
	n = fwrite(data, 1, len, f);
	fclose(f);

	return n == len ? 0 : -1;
}

#define WRITE_STR(dir, name, str) write_file(dir, name, str, strlen(str))

static int mkdirs(const char *path)
{
	char tmp[PATH_MAX], *p;

	snprintf(tmp, sizeof(tmp), "%s", path);
	for (p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = 0;
			mkdir(tmp, 0755);
			*p = '/';
		}
	}

	return (mkdir(tmp, 0755) && errno != EEXIST) ? -1 : 0;
}

static int make_fake_sysfs(const char *root)
{
	char dev[PATH_MAX / 2], drv[PATH_MAX / 2], iio[PATH_MAX / 2];
	char link[PATH_MAX], tmp[PATH_MAX];
	unsigned long long *raw = syn_eye();
	int ret = 0, lane;

	if (!raw)
		return 1;

	snprintf(dev, sizeof(dev), "%s/sys/devices/platform/84a60000.axi-adxcvr", root);
	snprintf(drv, sizeof(drv), "%s/sys/bus/platform/drivers/axi_adxcvr", root);
	snprintf(link, sizeof(link), "%s/84a60000.axi-adxcvr", drv);
	snprintf(tmp, sizeof(tmp), "%s/of_node", dev);
	ret |= mkdirs(tmp);
	ret |= mkdirs(drv);
	unlink(link);
	/* relative, like the real sysfs driver links */
	ret |= symlink("../../../../devices/platform/84a60000.axi-adxcvr", link);

	ret |= WRITE_STR(dev, "eyescan_info",
			 "x65,y255 CDRDW: 40 LPM: 0 NL: 1 LR: 10312500 XT: 8 EXT: 1 VR: 0\n");
	ret |= WRITE_STR(dev, "enable", "-1\n");
	ret |= WRITE_STR(dev, "prescale", "0\n");
	ret |= write_file(dev, "eye_data", raw, SYN_HSIZE * SYN_VSIZE * sizeof(*raw));
	/* DT label property: NUL terminated */
	ret |= write_file(tmp, "label", "axi-adxcvr-aurora-a", sizeof("axi-adxcvr-aurora-a"));

	snprintf(iio, sizeof(iio), "%s/sys/bus/iio/devices/iio:device3", root);
	ret |= mkdirs(iio);
	ret |= WRITE_STR(iio, "name", "axi-aurora-status\n");
	ret |= WRITE_STR(iio, "label", "aurora-a\n");
	ret |= WRITE_STR(iio, "xcvr_label", "axi-adxcvr-aurora-a\n");
	ret |= WRITE_STR(iio, "channel_up", "1\n");
	ret |= WRITE_STR(iio, "lane_up_mask", "1\n");
	ret |= WRITE_STR(iio, "gt_pll_lock", "1\n");
	ret |= WRITE_STR(iio, "mmcm_locked", "1\n");
	ret |= WRITE_STR(iio, "soft_errors", "0\n");
	ret |= WRITE_STR(iio, "hard_errors", "0\n");
	ret |= WRITE_STR(iio, "link_drops", "0\n");
	ret |= WRITE_STR(iio, "payload_errors", "3\n");
	ret |= WRITE_STR(iio, "payload_words", "123456789012\n");
	ret |= WRITE_STR(iio, "payload_locked", "1\n");
	ret |= WRITE_STR(iio, "num_lanes", "1\n");
	ret |= WRITE_STR(iio, "payload_enable", "1\n");
	ret |= WRITE_STR(iio, "clear_counters", "");

	/*
	 * A GTM link (Versal): status device with GT quad attributes and no
	 * transceiver, so no xcvr_label and no eye scan.
	 */
	snprintf(iio, sizeof(iio), "%s/sys/bus/iio/devices/iio:device4", root);
	ret |= mkdirs(iio);
	ret |= WRITE_STR(iio, "name", "axi-aurora-status\n");
	ret |= WRITE_STR(iio, "label", "aurora-gtm\n");
	ret |= WRITE_STR(iio, "channel_up", "1\n");
	ret |= WRITE_STR(iio, "lane_up_mask", "15\n");
	ret |= WRITE_STR(iio, "num_lanes", "4\n");
	ret |= WRITE_STR(iio, "soft_errors", "0\n");
	for (lane = 0; lane < 4; lane++) {
		char attr[64], val[64];

#define WRITE_LANE(name, fmt, ...) do { \
		snprintf(attr, sizeof(attr), "lane%d_" name, lane); \
		snprintf(val, sizeof(val), fmt "\n", __VA_ARGS__); \
		ret |= WRITE_STR(iio, attr, val); \
	} while (0)

		WRITE_LANE("gt_prbs_locked", "%d", lane != 3);
		WRITE_LANE("gt_prbs_errors", "%d", lane == 2 ? 17 : 0);
		WRITE_LANE("gt_prbs_cycles", "%llu", 12345678901234ULL);
		WRITE_LANE("gt_prbs_ber", "%e", lane == 2 ? 1.377e-13 : 0.0);
		WRITE_LANE("gt_loopback", "%d", 0);
		WRITE_LANE("gt_prbs_select", "%d", 5);
		WRITE_LANE("gt_eq_codes", "%s", "0x0012 0x0034 0x0056");
#undef WRITE_LANE
	}

	free(raw);

	return ret ? 1 : 0;
}

/* Aurora status and GT attributes read back from the fake sysfs tree */
static void test_aurora_sysfs(void)
{
	static struct jesd_aurora_gt_status gt;
	struct jesd_aurora_dev devs[MAX_DEVICES];
	struct jesd_aurora_gt_value v;
	struct jesd_aurora_status st;
	const char *root = "fake_sysfs_unit";
	int n, a = -1, m = -1, i;

	CHECK(make_fake_sysfs(root) == 0);
	n = jesd_aurora_find_devices(root, devs);
	CHECK(n == 2);
	for (i = 0; i < n; i++) {
		if (!strcmp(devs[i].name, "aurora-a"))
			a = i;
		if (!strcmp(devs[i].name, "aurora-gtm"))
			m = i;
	}
	CHECK(a >= 0 && m >= 0);
	if (a < 0 || m < 0)
		return;

	/* GTH link: paired with its transceiver, no GT attributes */
	CHECK(!strcmp(devs[a].xcvr_label, "axi-adxcvr-aurora-a"));
	CHECK(jesd_aurora_has_xcvr(&devs[a], root) == 1);
	CHECK(jesd_aurora_read_gt(&devs[a], &gt) == 0);
	CHECK(jesd_aurora_xcvr_note(&devs[a], root, 0) == NULL);
	CHECK(jesd_aurora_read_status(&devs[a], &st) == 0);
	CHECK(st.val[AURORA_PAYLOAD_WORDS] == 123456789012ULL);

	/* GTM link: no transceiver, per-lane GT attributes */
	CHECK(devs[m].xcvr_label[0] == '\0');
	CHECK(jesd_aurora_has_xcvr(&devs[m], root) == 0);
	CHECK(jesd_aurora_read_gt(&devs[m], &gt) == 1);
	CHECK(!strcmp(jesd_aurora_xcvr_note(&devs[m], root, 1), AURORA_GTM_NOTE));
	CHECK(!strcmp(AURORA_GTM_NOTE, "GTM: no fabric eye scan, see BER"));
	CHECK(gt.num_lanes == 4);
	CHECK(gt.has_dev == 0);
	for (i = 0; i < AURORA_GT_NUM_ATTRS; i++)
		CHECK(gt.lane[0][i].present && !gt.lane[0][i].err);
	CHECK(!strcmp(jesd_aurora_gt_text(&gt.lane[2][AURORA_GT_PRBS_ERRORS]), "17"));
	CHECK(!strcmp(jesd_aurora_gt_text(&gt.lane[2][AURORA_GT_PRBS_BER]), "1.377000e-13"));
	CHECK(!strcmp(jesd_aurora_gt_text(&gt.lane[1][AURORA_GT_PRBS_CYCLES]), "12345678901234"));
	CHECK(!strcmp(jesd_aurora_gt_text(&gt.lane[0][AURORA_GT_EQ_CODES]), "0x0012 0x0034 0x0056"));
	CHECK(jesd_aurora_gt_value_ok(&gt.lane[2][AURORA_GT_PRBS_ERRORS], AURORA_GT_PRBS_ERRORS) == 0);
	CHECK(jesd_aurora_gt_value_ok(&gt.lane[1][AURORA_GT_PRBS_ERRORS], AURORA_GT_PRBS_ERRORS) == 1);
	CHECK(jesd_aurora_gt_value_ok(&gt.lane[3][AURORA_GT_PRBS_LOCKED], AURORA_GT_PRBS_LOCKED) == 0);
	CHECK(jesd_aurora_gt_value_ok(&gt.lane[0][AURORA_GT_PRBS_LOCKED], AURORA_GT_PRBS_LOCKED) == 1);
	CHECK(jesd_aurora_gt_value_ok(&gt.lane[0][AURORA_GT_PRBS_BER], AURORA_GT_PRBS_BER) == -1);
	CHECK(!gt.lane[4][0].present);

	/* Status device without xcvr and without GT attributes */
	CHECK(!strcmp(jesd_aurora_xcvr_note(&devs[m], root, 0), "No eye scan transceiver paired"));

	/* Read errors from the driver */
	memset(&v, 0, sizeof(v));
	CHECK(!strcmp(jesd_aurora_gt_text(&v), "-"));
	v.present = 1;
	v.err = -EAGAIN;
	CHECK(!strcmp(jesd_aurora_gt_text(&v), "settling"));
	CHECK(jesd_aurora_gt_value_ok(&v, AURORA_GT_PRBS_LOCKED) == -1);
	v.err = -EOPNOTSUPP;
	CHECK(!strcmp(jesd_aurora_gt_text(&v), "n/a"));
	v.err = -EIO;
	CHECK(!strcmp(jesd_aurora_gt_text(&v), "error -5"));
}

static void test_scan_time(void)
{
	struct jesd204b_xcvr_eyescan_info info;

	memset(&info, 0, sizeof(info));
	CHECK(eye_scan_time_max(&info, 6) == 0);

	/* ZCU102 Aurora: 65 x 255 points, 32-bit RX, DFE */
	info.es_hsize = 65;
	info.es_vsize = 255;
	info.cdr_data_width = 32;
	info.lane_rate = 10312500;
	CHECK_NEAR(eye_scan_time_max(&info, 6), 862.9, 0.1);

	/* Half the rate takes twice as long, one prescale step doubles it */
	info.lane_rate = 6250000;
	CHECK_NEAR(eye_scan_time_max(&info, 6), 1423.8, 0.1);
	CHECK_NEAR(eye_scan_time_max(&info, 7), 2 * 1423.8, 0.2);

	/* LPM scans one UT sign */
	info.lpm = 1;
	CHECK_NEAR(eye_scan_time_max(&info, 6), 711.9, 0.1);
}

int main(int argc, char *argv[])
{
	if (argc == 3 && !strcmp(argv[1], "--make-fake-sysfs"))
		return make_fake_sysfs(argv[2]);

	test_parse();
	test_mv_per_code();
	test_qscale();
	test_scan_time();
	test_decode();
	test_synthetic_eye();
	test_closed_eye();
	test_aurora();
	test_aurora_sysfs();

	if (failures) {
		fprintf(stderr, "%d check(s) failed\n", failures);
		return 1;
	}

	printf("All eye math tests passed\n");

	return 0;
}
