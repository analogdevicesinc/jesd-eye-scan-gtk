/***************************************************************************//**
 *   @file   jesd_eye_headless.c
 *   @brief  Headless eye scan capture to CSV and PNG (no display needed)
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
 * jesd_eye_scan --uri ip:<host> --device <label> --lane N --prescale P --out <base>
 *
 * Starts a scan of one lane the same way the GUI does (write "prescale",
 * then the lane number to "enable"), waits until reading "enable" stops
 * returning -EBUSY, reads the eye and writes <base>.csv and <base>.png.
 * GTK is never initialised, so no display is needed. Any failure is
 * reported on stderr and makes the tool exit non-zero.
 */

#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <locale.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "jesd_common.h"
#include "jesd_eye_math.h"
#include "jesd_eye_scan.h"

/* libiio context timeout, so that one slow attribute read does not fail */
#define HEADLESS_IIO_TIMEOUT_MS	30000
#define HEADLESS_POLL_US	200000

static int path_join(char *dst, size_t len, const char *a, const char *b)
{
	size_t la = strlen(a), lb = strlen(b);

	if (la + 1 + lb + 1 > len)
		return -ENAMETOOLONG;

	memcpy(dst, a, la);
	dst[la] = '/';
	memcpy(dst + la + 1, b, lb + 1);

	return 0;
}

static int path_matches(const char *want, const char *item, const char *full)
{
	char label[128];
	const char *base;

	if (!strcmp(want, item))
		return 1;

	/* libiio: "iio:<label>" */
	if (!strncmp(item, "iio:", 4))
		return !strcmp(want, item + 4);

	/* sysfs: "<driver>/<platform device>", or the DT label */
	base = strrchr(item, '/');
	if (base && !strcmp(want, base + 1))
		return 1;

	if (!jesd_read_attr(full, "of_node/label", label, sizeof(label)) &&
	    !strcmp(want, label))
		return 1;

	return !jesd_read_attr(full, "label", label, sizeof(label)) &&
	       !strcmp(want, label);
}

static int resolve_device(const char *want, const char *basedir,
			  char *path, size_t len)
{
	static char devs[MAX_DEVICES][PATH_MAX];
	char full[PATH_MAX];
	int i, n;

	if (g_jesd_iio_ctx) {
		n = jesd_iio_find_xcvr_devices(g_jesd_iio_ctx, devs);
	} else {
		n = jesd_find_devices(basedir, XCVR_DRIVER_NAME, "eyescan_info", devs, 0);
		if (!n)
			n = jesd_find_devices(basedir, XCVR_NEW_DRIVER_NAME, "eyescan_info",
					      devs, 0);
	}

	if (!n) {
		fprintf(stderr, "No transceiver with eye scan support found\n");
		return -ENODEV;
	}

	for (i = 0; i < n; i++) {
		if (path_join(full, sizeof(full), basedir, devs[i]))
			continue;

		if ((!want && n == 1) || (want && path_matches(want, devs[i], full))) {
			if (snprintf(path, len, "%s", full) >= (int)len)
				return -ENAMETOOLONG;
			return 0;
		}
	}

	if (!want)
		fprintf(stderr, "Several transceivers found, select one with --device:\n");
	else
		fprintf(stderr, "Transceiver '%s' not found. Available:\n", want);
	for (i = 0; i < n; i++)
		fprintf(stderr, "  %s\n", !strncmp(devs[i], "iio:", 4) ? devs[i] + 4 : devs[i]);

	return -ENODEV;
}

/* Read "enable": the driver returns -EBUSY while the scan is running */
static int read_enable(const char *path)
{
	char buf[64];

	if (g_jesd_iio_ctx) {
		struct iio_device *dev = get_iio_device_from_path(path);

		if (!dev)
			return -ENODEV;

		return jesd_iio_read_attr(dev, JESD204B_LANE_ENABLE, buf, sizeof(buf));
	} else {
		char file[PATH_MAX];
		size_t n;
		FILE *f;
		int ret = 0;

		if (path_join(file, sizeof(file), path, JESD204B_LANE_ENABLE))
			return -ENAMETOOLONG;
		f = fopen(file, "r");
		if (!f)
			return -errno;

		errno = 0;
		n = fread(buf, 1, sizeof(buf) - 1, f);
		if (!n && ferror(f))
			ret = errno ? -errno : -EIO;
		fclose(f);

		return ret;
	}
}

static int wait_scan_done(const char *path, unsigned timeout_s)
{
	time_t start = time(NULL);
	int ret;

	while ((ret = read_enable(path)) == -EBUSY) {
		if (timeout_s && difftime(time(NULL), start) > timeout_s) {
			fprintf(stderr, "Eye scan did not finish within %u s\n", timeout_s);
			return -ETIMEDOUT;
		}
		usleep(HEADLESS_POLL_US);
	}

	/* Older drivers may not report -EBUSY; reading eye_data then blocks */
	if (ret < 0)
		fprintf(stderr, "Warning: reading %s/enable failed (%d), reading the eye anyway\n",
			path, ret);

	return 0;
}

static int write_png(const char *png, const struct eye_grid *g,
		     const struct jesd204b_xcvr_eyescan_info *info,
		     const struct eye_plot_opts *opts)
{
	struct stat st;
	FILE *gp;
	int status;

	if (strchr(png, '\'')) {
		fprintf(stderr, "Output name must not contain a single quote: %s\n", png);
		return -EINVAL;
	}

	unlink(png);

	gp = popen("gnuplot", "w");
	if (!gp) {
		fprintf(stderr, "Failed to start gnuplot: %s\n", strerror(errno));
		return -errno;
	}

	fprintf(gp, "set term png size %d,%d\n", EYE_PNG_WIDTH, EYE_PNG_HEIGHT);
	fprintf(gp, "set output '%s'\n", png);
	eye_gnuplot_emit(gp, g, info, opts);
	fprintf(gp, "unset output\n");
	fprintf(gp, "exit\n");

	status = pclose(gp);
	if (status == -1 || !WIFEXITED(status) || WEXITSTATUS(status)) {
		fprintf(stderr, "gnuplot failed (status 0x%x). Is gnuplot installed?\n", status);
		return -EIO;
	}

	if (stat(png, &st) || !st.st_size) {
		fprintf(stderr, "gnuplot did not write %s\n", png);
		return -EIO;
	}

	return 0;
}

static int write_csv(const char *csv, const struct eye_grid *g, double mv_per_code)
{
	FILE *f = fopen(csv, "w");
	int ret;

	if (!f) {
		fprintf(stderr, "Failed to create %s: %s\n", csv, strerror(errno));
		return -errno;
	}

	ret = eye_write_csv(f, g, mv_per_code);
	if (fclose(f) && !ret)
		ret = -errno;

	if (ret)
		fprintf(stderr, "Failed to write %s\n", csv);

	return ret;
}

static void print_gt_values(const char *name, const struct jesd_aurora_gt_value *v)
{
	int i;

	printf("  GT %s:", name);
	for (i = 0; i < AURORA_GT_NUM_ATTRS; i++)
		if (v[i].present)
			printf(" %s=%s", jesd_aurora_gt_attrs[i].attr, jesd_aurora_gt_text(&v[i]));
	printf("\n");
}

static void print_aurora_gt(const struct jesd_aurora_dev *dev)
{
	static struct jesd_aurora_gt_status gt;
	char name[16];
	int l;

	if (!jesd_aurora_read_gt(dev, &gt))
		return;

	if (gt.has_dev)
		print_gt_values("all lanes", gt.dev);
	for (l = 0; l < gt.num_lanes; l++) {
		snprintf(name, sizeof(name), "lane%d", l);
		print_gt_values(name, gt.lane[l]);
	}
}

static void print_aurora_status(const char *when, const struct jesd_aurora_dev *dev,
				struct jesd_aurora_status *st)
{
	char text[64];
	int i;

	if (jesd_aurora_read_status(dev, st)) {
		printf("Aurora status %s (%s): not readable\n", when, dev->name);
		return;
	}

	printf("Aurora status %s (%s):", when, dev->name);
	for (i = 0; i < AURORA_NUM_ATTRS; i++) {
		jesd_aurora_format(st, i, text, sizeof(text));
		printf(" %s=%s", jesd_aurora_attrs[i].attr, text);
	}
	printf("\n");

	print_aurora_gt(dev);
}

static int capture(const struct eye_headless_opts *o, const char *basedir)
{
	struct jesd204b_xcvr_eyescan_info info;
	struct jesd_aurora_dev aurora[MAX_DEVICES];
	struct jesd_aurora_status before, after;
	struct eye_plot_opts popts;
	struct eye_summary s;
	struct eye_grid g;
	char file[PATH_MAX], val[32];
	int ret, k, num_aurora, aurora_idx = -1;
	unsigned timeout_s;
	double mv_per_code;
	void *raw;

	memset(&info, 0, sizeof(info));

	ret = resolve_device(o->device, basedir, info.gt_interface_path,
			     sizeof(info.gt_interface_path));
	if (ret)
		return ret;

	if (g_jesd_iio_ctx && !get_iio_device_from_path(info.gt_interface_path)) {
		fprintf(stderr, "No IIO device for %s\n", info.gt_interface_path);
		return -ENODEV;
	}

	ret = read_eyescan_info(info.gt_interface_path, &info);
	if (ret)
		return ret;

	if (info.num_lanes && (unsigned)o->lane >= info.num_lanes) {
		fprintf(stderr, "Lane %d out of range, %s has %u lane(s)\n",
			o->lane, info.gt_interface_path, info.num_lanes);
		return -EINVAL;
	}

	num_aurora = jesd_aurora_find_devices(o->sysroot, aurora);
	aurora_idx = jesd_aurora_find_for_xcvr(aurora, num_aurora, info.gt_interface_path);

	printf("Device: %s (%s, XT: %d, EXT: %d)\n", info.gt_interface_path,
	       (info.ext_link_owner == 1 || aurora_idx >= 0) ? "Aurora" : "JESD204",
	       info.xcvr_type, info.ext_link_owner);
	printf("Lane %d, prescale %d, %.4f Gbps, %s, BER floor %.2e\n", o->lane,
	       o->prescale, (double)info.lane_rate / 1000000, info.lpm ? "LPM" : "DFE",
	       eye_calc_ber(&info, 0xFFFF0000FFFF0000ULL, o->prescale));

	/* --mv-per-code overrides the scale derived from XT and VR */
	mv_per_code = o->mv_per_code > 0 ? o->mv_per_code : eye_mv_per_code(&info);
	if (o->mv_per_code > 0)
		printf("Vertical scale: %.3f mV/code (--mv-per-code)\n", mv_per_code);
	else if (mv_per_code > 0)
		printf("Vertical scale: %.3f mV/code (XT %d, VR %d)\n", mv_per_code,
		       info.xcvr_type, info.vs_range);
	else
		printf("Vertical scale: unknown, vertical_mv left empty\n");

	if (aurora_idx >= 0)
		print_aurora_status("before scan", &aurora[aurora_idx], &before);

	snprintf(val, sizeof(val), "%d", o->prescale);
	ret = jesd_write_attr(info.gt_interface_path, JESD204B_PRESCALE, val);
	if (ret < 0) {
		fprintf(stderr, "Failed to set prescale (%d)\n", ret);
		return ret;
	}

	snprintf(val, sizeof(val), "%d", o->lane);
	ret = jesd_write_attr(info.gt_interface_path, JESD204B_LANE_ENABLE, val);
	if (ret < 0) {
		fprintf(stderr, "Failed to start the eye scan (%d)\n", ret);
		return ret;
	}

	timeout_s = o->timeout_s;
	if (timeout_s == EYE_TIMEOUT_AUTO) {
		double t_max = eye_scan_time_max(&info, o->prescale);

		timeout_s = t_max > EYE_TIMEOUT_MIN_S ? (unsigned)ceil(t_max) : EYE_TIMEOUT_MIN_S;
		printf("Scan timeout: %u s\n", timeout_s);
	}

	ret = wait_scan_done(info.gt_interface_path, timeout_s);
	if (ret)
		return ret;

	ret = read_eye_buffer(&info, JESD204B_EYE_DATA, info.gt_interface_path, &raw);
	if (ret) {
		fprintf(stderr, "Failed to read the eye data (%d)\n", ret);
		return ret;
	}

	ret = eye_grid_init(&g, &info, raw, o->prescale);
	free(raw);
	if (ret)
		return ret;

	eye_grid_extrapolate(&g);
	eye_grid_summary(&g, &s);

	if (aurora_idx >= 0) {
		print_aurora_status("after scan", &aurora[aurora_idx], &after);
		if ((before.valid & after.valid & (1U << AURORA_LINK_DROPS)) &&
		    after.val[AURORA_LINK_DROPS] != before.val[AURORA_LINK_DROPS])
			printf("Warning: the link dropped %llu time(s) during the scan\n",
			       after.val[AURORA_LINK_DROPS] - before.val[AURORA_LINK_DROPS]);
	}

	printf("Error-free opening at the centre: H %.3f UI, V %d codes\n",
	       s.open_h_ui, s.open_v_codes);
	for (k = 0; k < EYE_NUM_TARGETS; k++) {
		printf("Extrapolated BER %.0e:", eye_target_ber[k]);
		if (isnan(s.width_ui[k]))
			printf(" H n/a");
		else
			printf(" H %.3f UI", s.width_ui[k]);
		if (isnan(s.height_codes[k]))
			printf(", V n/a");
		else
			printf(", V %.1f codes", s.height_codes[k]);
		if (!isnan(s.height_codes[k]) && mv_per_code > 0)
			printf(" (%.1f mV)", s.height_codes[k] * mv_per_code);
		printf("\n");
	}

	snprintf(file, sizeof(file), "%s.csv", o->out);
	ret = write_csv(file, &g, mv_per_code);
	if (!ret) {
		printf("Wrote %s\n", file);

		popts.title_prefix = (info.ext_link_owner == 1 || aurora_idx >= 0) ?
				     "Aurora" : "JESD204";
		popts.lane = o->lane;
		popts.lane_rate_khz = info.lane_rate;
		popts.lpm = info.lpm;

		snprintf(file, sizeof(file), "%s.png", o->out);
		ret = write_png(file, &g, &info, &popts);
		if (!ret)
			printf("Wrote %s\n", file);
	}

	eye_grid_free(&g);

	return ret;
}

int eye_headless_capture(const struct eye_headless_opts *o)
{
	char basedir[PATH_MAX];
	int ret;

	setlocale(LC_NUMERIC, "C");
	/* A missing or crashed gnuplot must not kill us with SIGPIPE */
	signal(SIGPIPE, SIG_IGN);

	if (o->lane < 0 || o->prescale < 0 || o->prescale > MAX_PRESCALE) {
		fprintf(stderr, "Invalid lane (%d) or prescale (%d, 0..%d)\n",
			o->lane, o->prescale, MAX_PRESCALE);
		return -EINVAL;
	}

	if (o->uri) {
		g_jesd_iio_ctx = jesd_iio_create_context(o->uri);
		if (!g_jesd_iio_ctx) {
			fprintf(stderr, "Failed to create IIO context for %s%s\n", o->uri,
#ifdef USE_LIBIIO
				""
#else
				" (built without libiio, use -DUSE_LIBIIO=ON)"
#endif
			       );
			return -ENODEV;
		}
#ifdef USE_LIBIIO
		if (iio_context_set_timeout(g_jesd_iio_ctx->ctx, HEADLESS_IIO_TIMEOUT_MS))
			fprintf(stderr, "Warning: could not set the IIO context timeout\n");
#endif
		snprintf(basedir, sizeof(basedir), "iio:context");
	} else {
		snprintf(basedir, sizeof(basedir), "%s/sys/bus/platform/drivers",
			 o->sysroot ? o->sysroot : "");
	}

	ret = capture(o, basedir);

	if (g_jesd_iio_ctx) {
		jesd_iio_destroy_context(g_jesd_iio_ctx);
		g_jesd_iio_ctx = NULL;
	}

	if (ret)
		fprintf(stderr, "Eye capture failed (%d)\n", ret);

	return ret;
}
