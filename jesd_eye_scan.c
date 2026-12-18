/***************************************************************************//**
 *   @file   jesd_eye_scan_gtk.c
 *   @brief  JESD204 Eye Scan Visualization Utility
 *   @author Michael Hennerich (michael.hennerich@analog.com)
********************************************************************************
* Copyright (c) 2014-2026 Analog Devices, Inc. All rights reserved.
*
* SPDX-License-Identifier: LicenseRef-ADI-BSD-5-Clause
*
* An ADI specific BSD license, which can be found in the top level directory
* of this repository (LICENSE.txt), and also on-line at:
* https://github.com/analogdevicesinc/jesd-eye-scan-gtk/blob/main/LICENSE.txt
*******************************************************************************/

/* HOWTO Remote:
 *  sudo sshfs -o allow_other -o sync_read root@10.44.2.224:/ /home/dave/mnt
 *  jesd_eye_scan -p /home/dave/mnt
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <stdint.h>
#include <unistd.h>
#include <string.h>
#include <linux/types.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/dir.h>
#include <syslog.h>
#include <math.h>
#include <time.h>
#include <pthread.h>
#include <ctype.h>
#include <locale.h>
#include <limits.h>
#include <stddef.h>
#include <getopt.h>

#include <gtk/gtk.h>
#include <gtk/gtkx.h>

#include "jesd_common.h"
#include "jesd_eye_math.h"
#include "jesd_eye_scan.h"

/* Wrapper to suppress deprecation warnings for color setting */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
static void set_widget_color(GtkWidget *widget, GdkRGBA *color)
{
	gtk_widget_override_color(widget, GTK_STATE_FLAG_NORMAL, color);
}
#pragma GCC diagnostic pop

char basedir[PATH_MAX];
unsigned remote = 0;
guint timer;

GtkBuilder *builder;
GtkWidget *main_window;
GtkWidget *sock;
GtkWidget *finished_eyes;
GtkWidget *min_ber;
GtkWidget *max_ber;
GtkWidget *device_select;
GtkWidget *jesd_core_selection;
GtkWidget *xcvr_core_selection;
GtkWidget *lane[MAX_LANES];
GtkWidget *lane_status;
GtkNotebook *nbook;
GtkWidget *grid;

GtkWidget *progressbar1;

GtkWidget *tview;
GtkTextBuffer *buffer;
GtkTextIter start, end;
GtkTextIter iter;
GtkWidget *view;

GtkWidget *link_state;
GtkWidget *measured_link_clock;
GtkWidget *reported_link_clock;
GtkWidget *lane_rate;
GtkWidget *lane_rate_div;
GtkWidget *lmfc_rate;
GtkWidget *sync_state;
GtkWidget *link_status;
GtkWidget *sysref_captured;
GtkWidget *sysref_alignment_error;
GtkWidget *external_reset;
GtkWidget *measured_device_clock;
GtkWidget *reported_device_clock;
GtkWidget *desired_device_clock;

GdkRGBA color_red;
GdkRGBA color_green;
GdkRGBA color_orange;

pthread_t work;
GMutex *mutex;
unsigned work_run = 1;
unsigned is_first = 0;

enum {
	COLUMN = 0,
	COLUMN2,
	NUM_COLS
};

struct jesd204b_laneinfo lane_info[MAX_LANES];
struct jesd204b_xcvr_eyescan_info eyescan_info;
char jesd_devices[MAX_DEVICES][PATH_MAX];

/* Aurora link status devices, listed after the JESD204 cores */
struct jesd_aurora_dev aurora_devs[MAX_DEVICES];
int num_aurora_devs;
/* Status device paired with the selected transceiver, or -1 */
int eyescan_aurora_idx = -1;
GtkWidget *aurora_frame;
GtkWidget *aurora_value[AURORA_NUM_ATTRS];
GtkWidget *aurora_note;		/* "GTM: no fabric eye scan, see BER" etc. */
GtkWidget *aurora_gt_holder;	/* holds aurora_gt_grid */
GtkWidget *aurora_gt_grid;
const char *aurora_sysroot = "";
GtkWidget *jesd_status_frame;
GtkWidget *jesd_lane_frame;

unsigned long long get_lane_rate(unsigned lane)
{
	if (lane >= MAX_LANES) {
		fprintf(stderr, "Error: lane %u exceeds MAX_LANES (%d)\n", lane, MAX_LANES);
		return 0;
	}
	return lane_info[lane].fc * 1000ULL;
}

void text_view_delete(void)
{
	if (buffer != NULL) {
		gtk_text_buffer_get_start_iter(buffer, &start);
		gtk_text_buffer_get_end_iter(buffer, &end);
		gtk_text_buffer_delete(buffer, &start, &end);
		gtk_text_buffer_get_iter_at_offset(buffer, &iter, 0);
	}
}

#define JESD204_TREE_STORE_NEW_ROW_VAL(name, value)\
{\
	snprintf(temp, sizeof(temp), "%d", value);\
	gtk_tree_store_append(treestore, &child, &toplevel);\
	gtk_tree_store_set(treestore, &child, COLUMN,  name, COLUMN2, temp, -1);\
}\

#define JESD204_TREE_STORE_NEW_ROW_VALF(name, value)\
{\
	snprintf(temp, sizeof(temp), "%.3f", value);\
	gtk_tree_store_append(treestore, &child, &toplevel);\
	gtk_tree_store_set(treestore, &child, COLUMN,  name, COLUMN2, temp, -1);\
}\

#define JESD204_TREE_STORE_NEW_ROW_STRING(name, value)\
{\
	gtk_tree_store_append(treestore, &child, &toplevel);\
	gtk_tree_store_set(treestore, &child, COLUMN,  name, COLUMN2, value, -1);\
}\

static int create_and_fill_model(unsigned active_lanes, int encoder)
{
	GtkTreeStore *treestore;
	GtkTreeIter toplevel, child;
	char temp[256];
	unsigned lane = 0;

	if (encoder != JESD204_ENCODER_8B10B)
		return 0;

	treestore = gtk_tree_store_new(NUM_COLS, G_TYPE_STRING, G_TYPE_STRING);

	for (lane = 0; lane < active_lanes && lane < MAX_LANES; lane++) {
		snprintf(temp, sizeof(temp), "Lane %d", lane);
		gtk_tree_store_append(treestore, &toplevel, NULL);
		gtk_tree_store_set(treestore, &toplevel, COLUMN, temp, -1);

		unsigned long long lane_rate = get_lane_rate(lane);
		if (lane_rate == 0) {
			JESD204_TREE_STORE_NEW_ROW_STRING("Lane Rate (Gbps)", "N/A");
		} else {
			JESD204_TREE_STORE_NEW_ROW_VALF("Lane Rate (Gbps)",
							(double)lane_rate / 1000000000);
		}

		JESD204_TREE_STORE_NEW_ROW_VAL("Device ID (DID)",
					       lane_info[lane].did);
		JESD204_TREE_STORE_NEW_ROW_VAL("Bank ID (BID)",
					       lane_info[lane].bid);
		JESD204_TREE_STORE_NEW_ROW_VAL("Lane ID (LID)",
					       lane_info[lane].lid);

		JESD204_TREE_STORE_NEW_ROW_VAL("JESD204 Version",
					       lane_info[lane].jesdv);
		JESD204_TREE_STORE_NEW_ROW_VAL("JESD204 subclass version",
					       lane_info[lane].subclassv);

		JESD204_TREE_STORE_NEW_ROW_VAL("Number of Lanes per Device (L)",
					       lane_info[lane].l);
		JESD204_TREE_STORE_NEW_ROW_VAL("Octets per Frame (F)",
					       lane_info[lane].f);
		JESD204_TREE_STORE_NEW_ROW_VAL("Frames per Multiframe (K)",
					       lane_info[lane].k);
		JESD204_TREE_STORE_NEW_ROW_VAL("Converters per Device (M)",
					       lane_info[lane].m);
		JESD204_TREE_STORE_NEW_ROW_VAL("Converter Resolution (N)",
					       lane_info[lane].n);

		JESD204_TREE_STORE_NEW_ROW_VAL("Control Bits per Sample (CS)",
					       lane_info[lane].cs);
		JESD204_TREE_STORE_NEW_ROW_VAL
		("Samples per Converter per Frame Cycle (S)",
		 lane_info[lane].s);
		JESD204_TREE_STORE_NEW_ROW_VAL("Total Bits per Sample (N')",
					       lane_info[lane].nd);

		JESD204_TREE_STORE_NEW_ROW_VAL
		("Control Words per Frame Cycle per Link (CF)",
		 lane_info[lane].cf);
		JESD204_TREE_STORE_NEW_ROW_STRING("Scrambling (SCR)",
						  lane_info[lane].
						  scr ? "Enabled" : "Disabled");
		JESD204_TREE_STORE_NEW_ROW_STRING("High Density Format (HD)",
						  lane_info[lane].
						  hd ? "Enabled" : "Disabled");

		JESD204_TREE_STORE_NEW_ROW_VAL("Checksum (FCHK)",
					       lane_info[lane].fchk);
		JESD204_TREE_STORE_NEW_ROW_VAL("ADJCNT Adjustment step count",
					       lane_info[lane].adjcnt);
		JESD204_TREE_STORE_NEW_ROW_VAL("PHYADJ Adjustment request",
					       lane_info[lane].phyadj);
		JESD204_TREE_STORE_NEW_ROW_VAL("ADJDIR Adjustment direction",
					       lane_info[lane].adjdir);
	}

	gtk_tree_view_set_model(GTK_TREE_VIEW(view), GTK_TREE_MODEL(treestore));
	g_object_unref(GTK_TREE_MODEL(treestore));

	return 0;
}

static GtkWidget *create_view_and_model(unsigned active_lanes)
{
	GtkTreeViewColumn *col;
	GtkCellRenderer *renderer;

	view = gtk_tree_view_new();

	col = gtk_tree_view_column_new();
	gtk_tree_view_column_set_title(col, "Lane");
	gtk_tree_view_append_column(GTK_TREE_VIEW(view), col);

	renderer = gtk_cell_renderer_text_new();
	gtk_tree_view_column_pack_start(col, renderer, TRUE);
	gtk_tree_view_column_add_attribute(col, renderer, "text", COLUMN);

	col = gtk_tree_view_column_new();
	gtk_tree_view_column_set_title(col, "Value");
	gtk_tree_view_append_column(GTK_TREE_VIEW(view), col);

	renderer = gtk_cell_renderer_text_new();
	gtk_tree_view_column_pack_start(col, renderer, TRUE);
	gtk_tree_view_column_add_attribute(col, renderer, "text", COLUMN2);

	return view;
}

int get_devices(const char *path, const char *driver, const char *file,  GtkWidget *device_select)
{
	int dev_num, i;

	if (g_jesd_iio_ctx) {
		/* Check if this is looking for transceiver devices */
		if (strcmp(driver, XCVR_DRIVER_NAME) == 0 || strcmp(driver, XCVR_NEW_DRIVER_NAME) == 0) {
			dev_num = jesd_iio_find_xcvr_devices(g_jesd_iio_ctx, jesd_devices);
		} else {
			dev_num = jesd_iio_find_devices(g_jesd_iio_ctx, jesd_devices);
		}
	} else {
		dev_num = jesd_find_devices(path, driver, file, jesd_devices, 0);
	}

	for (i = 0; i < dev_num; i++)
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(device_select),
					       (const gchar *)jesd_devices[i]);

	gtk_combo_box_set_active(GTK_COMBO_BOX(device_select), 0);

	return dev_num;
}

int print_output_sys(void *err, const char *str, ...)
{
	va_list args;
	char buf[250];
	int len;

	memset(buf, 0, 250);
	va_start(args, str);
	len = vsnprintf(buf, sizeof(buf), str, args);
	va_end(args);

	if (err == stderr) {
		fputs(buf, stderr);
		if (buffer)
			gtk_text_buffer_insert_with_tags_by_name(buffer, &iter,
								 buf, -1, "red_bg",
								 "lmarg", "bold", NULL);
	} else if (err == stdout) {
		fputs(buf, stdout);
		if (buffer)
			gtk_text_buffer_insert_with_tags_by_name(buffer, &iter,
								 buf, -1, "bold",
								 "lmarg", NULL);
	}

	/* Fix warning: variable ‘len’ set but not used [-Wunused-but-set-variable] */
	return len;
}

int plot(struct jesd204b_xcvr_eyescan_info *info, char *file, unsigned lane,
	 unsigned p, char *file_png)
{
	static FILE *gp = NULL;
	struct eye_plot_opts opts;
	struct eye_summary s;
	struct eye_grid g;
	FILE *pFile;
	size_t ret, cnt;
	void *buf;
	int err, k;

	if (gp == NULL) {
		gp = popen("gnuplot", "w");
	}

	if (gp == NULL) {
		print_output_sys(stderr, "No Gnuplot found - Please install gnuplot-x11 !\n");
		return -1;
	}

	/* Check for integer overflow */
	if (info->es_hsize > 0 && info->es_vsize > UINT_MAX / info->es_hsize) {
		print_output_sys(stderr, "Error: eye scan dimensions too large\n");
		return -1;
	}

	cnt = (size_t)info->es_hsize * info->es_vsize;	/* X,Y */

	/* Check for malloc size overflow */
	if (cnt > 0 && eye_word_size(info) > SIZE_MAX / cnt) {
		print_output_sys(stderr, "Error: allocation size too large\n");
		return -1;
	}

	buf = malloc(cnt * eye_word_size(info));
	if (buf == NULL) {
		print_output_sys(stderr, "Error: Failed to allocate memory\n");
		return -ENOMEM;
	}

	pFile = fopen(file, "r");
	if (pFile == NULL) {
		print_output_sys(stderr, "%s:%d: open %s failed\n", __func__, __LINE__, file);
		free(buf);
		return -ENOENT;
	}
	ret = fread(buf, eye_word_size(info), cnt, pFile);
	fclose(pFile);

	if (ret != cnt) {
		print_output_sys(stderr, "%s:%d: read failed\n", __func__, __LINE__);
		free(buf);
		return -EINVAL;
	}

	err = eye_grid_init(&g, info, buf, p);
	free(buf);
	if (err) {
		print_output_sys(stderr, "%s:%d: eye decode failed\n", __func__, __LINE__);
		return err;
	}

	eye_grid_extrapolate(&g);
	eye_grid_summary(&g, &s);

	print_output_sys(stdout, "   H: %.3f (UI)\n", s.open_h_ui);
	if (eye_mv_per_code(info) > 0)
		print_output_sys(stdout, "   V: %d (CODES) %.1f (mV)\n", s.open_v_codes,
				 s.open_v_codes * eye_mv_per_code(info));
	else
		print_output_sys(stdout, "   V: %d (CODES)\n", s.open_v_codes);
	print_output_sys(stdout, "Extrapolated (dual-Dirac):\n");
	for (k = 0; k < EYE_NUM_TARGETS; k++) {
		if (isnan(s.width_ui[k]))
			print_output_sys(stdout, "   BER %.0e: H n/a", eye_target_ber[k]);
		else
			print_output_sys(stdout, "   BER %.0e: H %.3f (UI)", eye_target_ber[k],
					 s.width_ui[k]);
		if (isnan(s.height_codes[k]))
			print_output_sys(stdout, " V n/a\n");
		else
			print_output_sys(stdout, " V %.1f (CODES)\n", s.height_codes[k]);
	}

	/* Start from defaults, the pipe is kept open between plots */
	fprintf(gp, "reset\n");

	if (file_png == NULL) {
		/* This doesn't work for all versions of GTK/Gnuplot:
		 * https://stackoverflow.com/questions/41209199/cannot-embed-gnuplot-x11-window-into-gtk3-socket
		 */
		fprintf(gp, "set term x11 window \"%x\"\n",
			(unsigned int)gtk_socket_get_id(GTK_SOCKET(sock)));
		fprintf(gp, "set mouse nozoomcoordinates\n");
		fprintf(gp, "set autoscale\n");
	} else {
		fprintf(gp, "set term png size %d,%d\n", EYE_PNG_WIDTH, EYE_PNG_HEIGHT);
		fprintf(gp, "set output '%s'\n", file_png);
	}

	opts.title_prefix = eye_title_prefix(info);
	opts.lane = lane;
	opts.lane_rate_khz = info->lane_rate;
	opts.lpm = info->lpm;
	eye_gnuplot_emit(gp, &g, info, &opts);

	if (file_png)
		fprintf(gp, "unset output\n");
	fflush(gp);

	eye_grid_free(&g);

	return 0;
}

const char *eye_title_prefix(const struct jesd204b_xcvr_eyescan_info *info)
{
	return (info->ext_link_owner == 1 || eyescan_aurora_idx >= 0) ?
	       "Aurora" : "JESD204";
}

int write_sysfs(char *filename, char *basedir, char *val)
{
	return jesd_write_attr(basedir, filename, val);
}

int read_eye_buffer(struct jesd204b_xcvr_eyescan_info *info,
		    const char *filename, const char *basedir, void **out)
{
	FILE *sysfsfp = NULL;
	char temp[PATH_MAX];
	void *buf;
	char *hex_buf = NULL;
	size_t cnt, elem_size, ret = 0;

	*out = NULL;

	/* Check for integer overflow */
	if (info->es_hsize > 0 && info->es_vsize > UINT_MAX / info->es_hsize) {
		return -EINVAL;
	}

	cnt = (size_t)info->es_hsize * info->es_vsize;	/* X,Y */

	/* Check for malloc size overflow */
	elem_size = eye_word_size(info);
	if (cnt > 0 && elem_size > SIZE_MAX / cnt) {
		return -EINVAL;
	}

	buf = malloc(cnt * elem_size);

	if (buf == NULL) {
		return -ENOMEM;
	}

	/* Try libiio first if available */
	if (g_jesd_iio_ctx) {
		size_t chunk_size = 4095; /* 4096 - 1 for null terminator */
		size_t idx = 0;
		long long int eye_data_available;
		int err;

		/* For libiio, construct the full filename path for reading */
		struct iio_device *dev = get_iio_device_from_path(basedir);

		if (!dev) {
			print_output_sys(stderr, "%s: no IIO device for %s\n", __func__, basedir);
			free(buf);
			return -ENODEV;
		}

		/* Allocate buffer for hex string reads */
		hex_buf = malloc(chunk_size + 1);
		if (hex_buf == NULL) {
			free(buf);
			return -ENOMEM;
		}

		/* Wait for data to be available */
		do {
			sleep(1);
			err = jesd_iio_device_attr_read_longlong(dev, "eye_data_available", &eye_data_available);
			if (err < 0 && err != -EBUSY) {
				fprintf(stderr, "Failed to read eye_data_available: %d\n", err);
				goto error_cleanup;
			}
		} while (err == -EBUSY);

		/* Read data in chunks until we have all bytes */
		while (idx < cnt) {
			char *saveptr = NULL;
			char *token;
			size_t start = idx;

			memset(hex_buf, 0, chunk_size + 1);
			err = jesd_iio_device_attr_read(dev, "eye_data_partial", hex_buf, chunk_size + 1);
			if (err < 0) {
				print_output_sys(stderr, "%s:%d: read failed (%d)\n",
						 __func__, __LINE__, err);
				goto error_cleanup;
			}

			// Parse the comma-separated hex string
			token = strtok_r(hex_buf, ",", &saveptr);

			while (token && idx < cnt) {
				if (info->lpm) {
					((unsigned *)buf)[idx] = (unsigned)strtoul(token, NULL, 16);
				} else {
					((unsigned long long *)buf)[idx] = strtoull(token, NULL, 16);
				}
				token = strtok_r(NULL, ",", &saveptr);
				idx++;
			}

			if (idx == start) {
				/* No progress: the driver has no more data */
				err = -EIO;
				print_output_sys(stderr, "%s:%d: short eye data (%zu of %zu)\n",
						 __func__, __LINE__, idx, cnt);
				goto error_cleanup;
			}
		}
		ret = idx;
		free(hex_buf);
	} else {
		/* Use sysfs method */
		snprintf(temp, sizeof(temp), "%s/%s", basedir, filename);
		sysfsfp = fopen(temp, "r");

		if (sysfsfp == NULL) {
			int err = -errno;

			free(buf);
			return err;
		}

		ret = fread(buf, elem_size, cnt, sysfsfp);
		fclose(sysfsfp);
	}

	if (ret != cnt) {
		print_output_sys(stderr, "%s:%d: read failed ret %zu cnt %zu\n", __func__, __LINE__, ret, cnt);
		free(buf);
		return -EINVAL;
	}

	*out = buf;

	return 0;

error_cleanup:
	free(hex_buf);
	free(buf);
	return -EIO;
}

int get_eye_data(struct jesd204b_xcvr_eyescan_info *info, char *filename,
		 char *basedir, char *filename_out)
{
	size_t cnt = (size_t)info->es_hsize * info->es_vsize;
	FILE *pFile;
	void *buf;
	int ret;

	ret = read_eye_buffer(info, filename, basedir, &buf);
	if (ret)
		return ret;

	pFile = fopen(filename_out, "w");

	if (pFile == NULL) {
		ret = -errno;
		print_output_sys(stderr, "%s:%d: open failed\n", __func__, __LINE__);
		free(buf);
		return ret;
	}

	ret = fwrite(buf, eye_word_size(info), cnt, pFile) != cnt;
	fclose(pFile);
	free(buf);

	if (ret) {
		print_output_sys(stderr, "%s:%d: write failed\n", __func__, __LINE__);
		return -EINVAL;
	}

	return 0;
}

int get_eye(struct jesd204b_xcvr_eyescan_info *info, unsigned lane,
	    unsigned prescale)
{
	char temp[64];
	int ret;

	if (!work_run) {
		return 0;
	}

	snprintf(temp, sizeof(temp), "%d", prescale);

	write_sysfs(JESD204B_PRESCALE, info->gt_interface_path, temp);

	snprintf(temp, sizeof(temp), "%d", lane);
	write_sysfs(JESD204B_LANE_ENABLE, info->gt_interface_path, temp);

	snprintf(temp, sizeof(temp), "lane%d_p%d.eye", lane, prescale);
	ret = get_eye_data(info, JESD204B_EYE_DATA, info->gt_interface_path, temp);
	if (ret) {
		return ret;
	}

	snprintf(temp, sizeof(temp), "Lane %d : %.2e",
		 lane, eye_calc_ber(info, 0xFFFF0000FFFF0000, prescale));

	/* gdk_threads_enter() is deprecated */
	gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(finished_eyes),
				       (const gchar *)temp);

	if (!is_first) {
		gtk_combo_box_set_active(GTK_COMBO_BOX(finished_eyes), 0);
		is_first++;
	}

	/* gdk_threads_leave() is deprecated */

	return 0;
}

int read_eyescan_info(const char *basedir,
		      struct jesd204b_xcvr_eyescan_info *info)
{
	char buf[1024];
	int ret;

	/* Works for both sysfs paths and "iio:" devices */
	ret = jesd_read_attr(basedir, "eyescan_info", buf, sizeof(buf));
	if (ret == -ENODATA) {
		/*
		 * Since Linux commit ee9715959ae1 ("iio: jesd204: axi_adxcvr: Add
		 * access checks for eye_data and PRBS attributes") the driver
		 * hides eyescan_info until a lane has been written to "enable",
		 * which is never the case right after boot. Enable lane 0 once
		 * and read it again; the scan writes the requested lane later.
		 */
		write_sysfs(JESD204B_LANE_ENABLE, (char *)basedir, "0");
		ret = jesd_read_attr(basedir, "eyescan_info", buf, sizeof(buf));
	}
	if (ret < 0) {
		print_output_sys(stderr, "Failed to read eyescan_info of %s\n", basedir);
		print_output_sys(stderr, "Select axi-adxcvr-rx device!\n");
		return ret;
	}

	ret = eyescan_info_parse(buf, info);
	if (ret) {
		print_output_sys(stderr, "Failed to read full eyescan_info\n");
		return ret;
	}

	return 0;
}

void *worker(void *args)
{
	struct jesd204b_xcvr_eyescan_info *info = args;
	unsigned lane_en = 0, p = 0, pmin, pmax, l, i = 0;

	/* GTK3 no longer requires explicit thread locking */
	/* gdk_threads_enter() is deprecated */

	for (l = 0; l < MAX_LANES; l++) {
		lane_en |= gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(lane[l])) << l;
	}

	pmin = gtk_combo_box_get_active(GTK_COMBO_BOX(min_ber));
	pmax = gtk_combo_box_get_active(GTK_COMBO_BOX(max_ber));

	/* gdk_threads_leave() is deprecated */

	if (pmin > pmax) {
		p = pmin;
		pmin = pmax;
		pmax = p;
	}

	pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);

	for (p = pmin; p <= pmax; p++) {
		gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progressbar1),
					      (float)(i++) / ((pmax - pmin) ? (pmax - pmin) : 1));

		for (l = 0; l < MAX_LANES; l++)
			if (lane_en & (1 << l)) {
				get_eye(info, l, p);
			}
	}

	gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progressbar1), 1.0);

	return 0;
}

void save_plot_pressed_cb(GtkButton *button, gpointer user_data)
{
	GtkWidget *dialog;
	char temp[PATH_MAX];
	unsigned lane, prescale = 0;  /* Initialize to avoid undefined behavior */
	gchar *item;
	double tmp, tmp2, places;
	unsigned int i;
	int found = 0;

	struct jesd204b_xcvr_eyescan_info *info = &eyescan_info;

	item = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(finished_eyes));

	if (item == NULL) {
		return;
	}

	if (sscanf(item, "Lane %d : %lf", &lane, &tmp) != 2) {
		print_output_sys(stderr, "Error: Invalid item format\n");
		g_free(item);
		return;
	}

	if (lane >= MAX_LANES) {
		print_output_sys(stderr, "Error: lane %u exceeds MAX_LANES (%d)\n", lane, MAX_LANES);
		g_free(item);
		return;
	}

	for (i = 0; i <= MAX_PRESCALE; i++) {
		tmp2 = eye_calc_ber(info, 0xFFFF0000FFFF0000, i);
		places = pow(10.0, round(abs(log10(tmp2))));
		tmp2 = (round(tmp2 * places * 1000.0)) / (places * 1000.0);

		if (tmp2 == tmp) {
			prescale = i;
			found = 1;
			break;
		}
	}

	if (!found) {
		print_output_sys(stderr, "Error: Could not find matching prescale value\n");
		g_free(item);
		return;
	}

	/* Create a new buffer for the file name since we can't modify 'item' */
	char eye_filename[PATH_MAX];
	snprintf(eye_filename, sizeof(eye_filename), "lane%d_p%d.eye", lane, prescale);
	snprintf(temp, sizeof(temp), "lane%d_%.2eBERT.png", lane, tmp);

	g_free(item);  /* Free the GTK allocated string */

	dialog = gtk_file_chooser_dialog_new("Save File",
					     NULL,
					     GTK_FILE_CHOOSER_ACTION_SAVE,
					     "_Cancel",
					     GTK_RESPONSE_CANCEL,
					     "_Save",
					     GTK_RESPONSE_ACCEPT, NULL);
	gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dialog),
						       TRUE);

	gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dialog), "./");
	gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dialog), temp);

	if (gtk_dialog_run(GTK_DIALOG(dialog)) == GTK_RESPONSE_ACCEPT) {
		char *filename;

		filename =
			gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dialog));
		plot(info, eye_filename, lane, prescale, filename);
		g_free(filename);

	}

	gtk_widget_destroy(dialog);
}

void show_pressed_cb(GtkButton *button, gpointer user_data)
{
	unsigned lane, prescale = 0;
	double tmp, tmp2, places;
	unsigned int i;

	gchar *item =
		gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT
						   (finished_eyes));

	if (item == NULL) {
		return;
	}

	struct jesd204b_xcvr_eyescan_info *info = &eyescan_info;

	text_view_delete();

	if (sscanf(item, "Lane %d : %lf", &lane, &tmp) != 2) {
		print_output_sys(stderr, "Error: Invalid item format\n");
		g_free(item);
		return;
	}

	if (lane >= MAX_LANES) {
		print_output_sys(stderr, "Error: lane %u exceeds MAX_LANES (%d)\n", lane, MAX_LANES);
		g_free(item);
		return;
	}

	for (i = 0; i <= MAX_PRESCALE; i++) {
		tmp2 = eye_calc_ber(info, 0xFFFF0000FFFF0000, i);
		places = pow(10.0, round(abs(log10(tmp2))));
		tmp2 = (round(tmp2 * places * 1000.0)) / (places * 1000.0);

		if (tmp2 == tmp) {
			prescale = i;
			break;
		}
	}

	/* Create a new buffer for the file name since we can't modify 'item' */
	char eye_filename[PATH_MAX];
	snprintf(eye_filename, sizeof(eye_filename), "lane%d_p%d.eye", lane, prescale);

	print_output_sys(stdout, "LANE%d P(%d) @ %.2f Gbps\n", lane, prescale,
			 (double)info->lane_rate / 1000000);
	print_output_sys(stdout, "Eye Center:\n  ERR: 0 BER: %.3e\n",
			 eye_calc_ber(info, 0xFFFF0000FFFF0000, prescale));

	plot(info, eye_filename, lane, prescale, NULL);
	g_free(item);  /* Use g_free for GTK allocated memory */
}

void start_pressed_cb(GtkButton *button, gpointer user_data)
{
	struct jesd204b_xcvr_eyescan_info *info = &eyescan_info;
	int ret;

	if (work) {
		ret = pthread_tryjoin_np(work, NULL);
		if (ret) {
			print_output_sys(stderr, "Wait until previous run terminates\n");
			return;
		}
	}

	ret = read_eyescan_info(info->gt_interface_path, info);

	if (ret) {
		return;
	}

	work_run = 1;
	gtk_list_store_clear(GTK_LIST_STORE
			     (gtk_combo_box_get_model
			      (GTK_COMBO_BOX(finished_eyes))));
	is_first = 0;
	pthread_create(&work, NULL, worker, info);
}

void terminate_pressed_cb(GtkButton *button, gpointer user_data)
{
	work_run = 0;
	if (work) {
		pthread_cancel(work);
	}
}

/* Select the entry with this text in a GtkComboBoxText */
static void combo_select_text(GtkWidget *combo, const char *text)
{
	GtkTreeModel *model = gtk_combo_box_get_model(GTK_COMBO_BOX(combo));
	GtkTreeIter it;
	gboolean valid;
	int i = 0;

	for (valid = gtk_tree_model_get_iter_first(model, &it); valid;
	     valid = gtk_tree_model_iter_next(model, &it), i++) {
		gchar *str = NULL;

		gtk_tree_model_get(model, &it, 0, &str, -1);
		if (str && !strcmp(str, text)) {
			g_free(str);
			gtk_combo_box_set_active(GTK_COMBO_BOX(combo), i);
			return;
		}
		g_free(str);
	}
}

/*
 * An xcvr is "Aurora" when eyescan_info reports EXT: 1 (monitor-only mode)
 * or when an axi-aurora-status device names it in xcvr_label. Show the paired
 * status device on the status page.
 */
static void aurora_pair_xcvr(struct jesd204b_xcvr_eyescan_info *info)
{
	char item[sizeof(AURORA_ITEM_PREFIX) + sizeof(aurora_devs[0].name)];

	eyescan_aurora_idx = jesd_aurora_find_for_xcvr(aurora_devs, num_aurora_devs,
						       info->gt_interface_path);

	if (info->ext_link_owner != 1 && eyescan_aurora_idx < 0)
		return;

	print_output_sys(stdout, "Aurora transceiver (XT: %d, external link owner: %s)\n",
			 info->xcvr_type, info->ext_link_owner == 1 ? "yes" :
			 info->ext_link_owner == 0 ? "no" : "not reported");

	if (eyescan_aurora_idx < 0) {
		print_output_sys(stdout, "No axi-aurora-status device names this transceiver\n");
		return;
	}

	print_output_sys(stdout, "Link status: %s (Status Information page)\n",
			 aurora_devs[eyescan_aurora_idx].name);
	snprintf(item, sizeof(item), AURORA_ITEM_PREFIX "%s",
		 aurora_devs[eyescan_aurora_idx].name);
	combo_select_text(jesd_core_selection, item);
}

void device_select_pressed_cb(GtkComboBoxText *combo_box, gpointer user_data)
{
	int i, ret;
	char temp[128];
	struct jesd204b_xcvr_eyescan_info *info = &eyescan_info;

	work_run = 0;

	gchar *item = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(combo_box));

	if (item == NULL) {
		return;
	}

	ret = snprintf(info->gt_interface_path, sizeof(info->gt_interface_path),
		       "%s/%s", basedir, item);

	if (ret < 0) {
		return;
	}

	gtk_list_store_clear(GTK_LIST_STORE(gtk_combo_box_get_model(GTK_COMBO_BOX(
									    finished_eyes))));
	text_view_delete();

	ret = read_eyescan_info(info->gt_interface_path, info);

	if (ret) {
		return;
	}

	aurora_pair_xcvr(info);

	gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(min_ber));
	gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(max_ber));

	/* Populate min/max BER combo boxes */
	for (i = 0; i <= MAX_PRESCALE; i++) {
		snprintf(temp, sizeof(temp), "%.2e",
			 eye_calc_ber(info, 0xFFFF0000FFFF0000, i));
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(min_ber),
					       (const gchar *)temp);
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(max_ber),
					       (const gchar *)temp);

		if (i == 0) {
			gtk_combo_box_set_active(GTK_COMBO_BOX(min_ber), 0);
			gtk_combo_box_set_active(GTK_COMBO_BOX(max_ber), 0);

		}
	}

	/* Hide lane enable check boxes */
	for (i = 0; i < MAX_LANES; i++) {
		if (i < info->num_lanes) {
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(lane[i]), TRUE);
			gtk_widget_show(lane[i]);
		} else {
			gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(lane[i]), FALSE);
			gtk_widget_hide(lane[i]);
		}
	}
}

GtkWidget *set_lable_text(GtkWidget *label, const char *text,
			  const char *expected, unsigned invert)
{
	GdkRGBA color;

	if (g_strcmp0(text, expected)) {
		color = (invert ? color_green : color_red);
	} else {
		color = (invert ? color_red : color_green);
	}

	if (label) {
		gtk_label_set_text(GTK_LABEL(label), text);
	} else {
		label = gtk_label_new(text);
	}

	if (expected != NULL) {
		set_widget_color(label, &color);
	}

	return label;
}

void my_gtk_label_set_xalign(GtkLabel *label, float xalign)
{
	GValue val = G_VALUE_INIT;
	g_value_init(&val, G_TYPE_FLOAT);
	g_value_set_float(&val, xalign);
	g_object_set_property(G_OBJECT(label), "xalign", &val);
	g_value_unset(&val);
}

GtkWidget *set_per_lane_status(struct jesd204b_laneinfo *info, unsigned lanes, int encoder, const char *device_path)
{
	struct jesd204b_laneinfo *lane;
	GdkRGBA color;

	GtkWidget *label;
	char text[128];
	int i, j;
	int latency_min, latency, octets_per_multifame;
	struct jesd204b_laneinfo *tmp = info;
	int num_columns;
	const char **tab_labels;
	unsigned not_available = 0;

	/* Encoder-specific labels - similar to jesd_status */
	static const char *tab_labels_8b10b[] = {
		"Lane#",
		"Errors",
		"Latency \n(Multiframes/Octets)",
		"CGS State",
		"Initial Frame Sync",
		"Initial Lane \nAlignment Sequence",
	};

	static const char *tab_labels_64b66b[] = {
		"Lane#",
		"Errors",
		"Latency \n(Octets)",
		"Extended multiblock alignment",
	};

	if (encoder == JESD204_ENCODER_8B10B) {
		tab_labels = tab_labels_8b10b;
		num_columns = 6;
	} else {
		tab_labels = tab_labels_64b66b;
		num_columns = 4;
	}

	if (grid) {
		gtk_widget_destroy(GTK_WIDGET(grid));
		grid = NULL;
	}

	if (lanes == 0) {
		return NULL;
	}

	for (i = 0, latency_min = INT_MAX; i < lanes; i++) {
		lane = tmp++;
		octets_per_multifame = lane->k * lane->f;

		latency_min = MIN(latency_min, octets_per_multifame *
				  lane->lane_latency_multiframes +
				  lane->lane_latency_octets);
	}

	grid = gtk_grid_new();
	gtk_grid_set_column_spacing(GTK_GRID(grid), 20);
	gtk_grid_set_row_spacing(GTK_GRID(grid), 10);

	for (i = 0; i < lanes + 1; i++) {
		j = 0;

		if (i == 0) {
			for (j = 0; j < num_columns; j++) {
				label = set_lable_text(NULL, tab_labels[j], NULL, 0);
				my_gtk_label_set_xalign(GTK_LABEL(label), 0);
				gtk_grid_attach(GTK_GRID(grid), label, i, j, 1, 1);
			}
		} else {
			lane = info++;
			j = 0;

			/* Lane number - common for both encoders */
			g_snprintf(text, sizeof(text), "Lane %d", i - 1);
			label = set_lable_text(NULL, text, NULL, 0);
			gtk_grid_attach(GTK_GRID(grid), label, i, j++, 1, 1);

			/* Errors - common for both encoders */
			g_snprintf(text, sizeof(text), "%d", lane->lane_errors);
			label = set_lable_text(NULL, text, "0", 0);
			gtk_grid_attach(GTK_GRID(grid), label, i, j++, 1, 1);

			if (encoder == JESD204_ENCODER_8B10B) {
				/* 8B10B specific fields */
				octets_per_multifame = lane->k * lane->f;
				latency = octets_per_multifame * lane->lane_latency_multiframes +
					  lane->lane_latency_octets;

				if ((latency - latency_min) >= octets_per_multifame) {
					color = color_red;
				} else {
					if ((latency - latency_min) > (octets_per_multifame / 2)) {
						color = color_orange;
					} else {
						color = color_green;
					}
				}

				/* Latency */
				g_snprintf(text, sizeof(text), "%d / %d", lane->lane_latency_multiframes,
					   lane->lane_latency_octets);
				label = set_lable_text(NULL, text, NULL, 0);
				set_widget_color(label, &color);
				gtk_grid_attach(GTK_GRID(grid), label, i, j++, 1, 1);

				/* CGS State */
				label = set_lable_text(NULL, lane->cgs_state, "DATA", 0);
				gtk_grid_attach(GTK_GRID(grid), label, i, j++, 1, 1);

				/* Initial Frame Sync */
				label = set_lable_text(NULL, lane->init_frame_sync, "Yes", 0);
				gtk_grid_attach(GTK_GRID(grid), label, i, j++, 1, 1);

				/* Initial Lane Alignment Sequence */
				label = set_lable_text(NULL, lane->init_lane_align_seq, "Yes", 0);
				gtk_grid_attach(GTK_GRID(grid), label, i, j++, 1, 1);
			} else {
				/* 64B66B specific fields */
				color = color_green;
				if (lane->lane_latency_octets == 0 && lane->lane_latency_min == 0 && lane->lane_latency_max == 0) {
					not_available = 1;
				} else if (lane->lane_latency_octets < lane->lane_latency_min || lane->lane_latency_octets > lane->lane_latency_max) {
					color = color_red;
				}

				/* Latency */
				if (not_available) {
					g_snprintf(text, sizeof(text), "N/A");
				} else {
					g_snprintf(text, sizeof(text), "%d", lane->lane_latency_octets);
				}
				label = set_lable_text(NULL, text, NULL, 0);
				set_widget_color(label, &color);
				gtk_grid_attach(GTK_GRID(grid), label, i, j++, 1, 1);
				/* Extended multiblock alignment */
				label = set_lable_text(NULL, lane->ext_multiblock_align_state, "EMB_LOCK", 0);
				gtk_grid_attach(GTK_GRID(grid), label, i, j++, 1, 1);
			}
		}
	}

	gtk_container_add(GTK_CONTAINER(lane_status), grid);
	gtk_widget_show_all(grid);

	return grid;
}

int jesd_update_status(const char *path)
{
	struct jesd204b_jesd204_status info;
	float measured, reported, div40;
	GdkRGBA color;
	int encoder;

	jesd_read_jesd204_status(path, &info);
	encoder = jesd_read_encoding(path);

	set_lable_text(link_state, (char *) &info.link_state, "enabled", 0);
	set_lable_text(link_status, (char *)&info.link_status, "DATA", 0);
	set_lable_text(measured_link_clock, (char *)&info.measured_link_clock, NULL, 0);
	set_lable_text(reported_link_clock, (char *)&info.reported_link_clock, NULL, 0);
	set_lable_text(lane_rate, (char *)&info.lane_rate, NULL, 0);
	set_lable_text(lane_rate_div, (char *) &info.lane_rate_div, NULL, 0);
	set_lable_text(lmfc_rate, (char *) &info.lmfc_rate, NULL, 0);

	/* SYNC~ is only available for 8B10B encoder */
	if (encoder == JESD204_ENCODER_8B10B) {
		set_lable_text(sync_state, (char *)&info.sync_state, "deasserted", 0);
	} else {
		set_lable_text(sync_state, "N/A", "N/A", 0);
	}
	set_lable_text(sysref_captured, (char *)&info.sysref_captured, "No", 1);
	set_lable_text(sysref_alignment_error, (char *)&info.sysref_alignment_error,
		       "Yes", 1);

	/* Device clock fields */
	set_lable_text(measured_device_clock, (char *)&info.measured_device_clock, NULL, 0);
	set_lable_text(reported_device_clock, (char *)&info.reported_device_clock, NULL, 0);
	set_lable_text(desired_device_clock, (char *)&info.desired_device_clock, NULL, 0);

	if (sscanf((char *)&info.measured_link_clock, "%f", &measured) != 1)
		measured = 0.0f;
	if (sscanf((char *)&info.reported_link_clock, "%f", &reported) != 1)
		reported = 0.0f;
	if (sscanf((char *)&info.lane_rate_div, "%f", &div40) != 1)
		div40 = 0.0f;

	if (measured > (reported * (1 + PPM(CLOCK_ACCURACY))) ||
	    measured < (reported * (1 - PPM(CLOCK_ACCURACY)))) {
		color = color_red;
	} else {
		color = color_green;
	}

	set_widget_color(measured_link_clock, &color);

	if (reported > (div40 * (1 + PPM(CLOCK_ACCURACY))) ||
	    reported < (div40 * (1 - PPM(CLOCK_ACCURACY)))) {
		color = color_red;
	} else {
		color = color_green;
	}

	set_widget_color(lane_rate_div, &color);

	/* Device clock validation - similar to jesd_status.c */
	if (info.measured_device_clock[0] != 'N') {
		float measured_dev, reported_dev, desired_dev;
		if (sscanf((char *)&info.measured_device_clock, "%f", &measured_dev) != 1)
			measured_dev = 0.0f;
		if (sscanf((char *)&info.reported_device_clock, "%f", &reported_dev) != 1)
			reported_dev = 0.0f;
		if (sscanf((char *)&info.desired_device_clock, "%f", &desired_dev) != 1)
			desired_dev = 0.0f;

		if (measured_dev > (reported_dev * (1 + PPM(CLOCK_ACCURACY))) ||
		    measured_dev < (reported_dev * (1 - PPM(CLOCK_ACCURACY)))) {
			color = color_red;
		} else {
			color = color_green;
		}
		set_widget_color(measured_device_clock, &color);

		if (reported_dev > (desired_dev * (1 + PPM(CLOCK_ACCURACY))) ||
		    reported_dev < (desired_dev * (1 - PPM(CLOCK_ACCURACY)))) {
			color = color_red;
		} else {
			color = color_green;
		}
		set_widget_color(reported_device_clock, &color);
	}

	return encoder;
}

static void aurora_show(gboolean show)
{
	if (show) {
		gtk_widget_hide(jesd_status_frame);
		gtk_widget_hide(jesd_lane_frame);
		gtk_widget_show(aurora_frame);
	} else {
		gtk_widget_hide(aurora_frame);
		gtk_widget_show(jesd_status_frame);
		gtk_widget_show(jesd_lane_frame);
	}
}

static GtkWidget *aurora_gt_label(const struct jesd_aurora_gt_value *v,
				   enum jesd_aurora_gt_attr attr)
{
	GtkWidget *label = gtk_label_new(jesd_aurora_gt_text(v));
	int ok = jesd_aurora_gt_value_ok(v, attr);

	my_gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_label_set_selectable(GTK_LABEL(label), TRUE);
	if (attr == AURORA_GT_EQ_CODES)
		gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
	if (ok >= 0)
		set_widget_color(label, ok ? &color_green : &color_red);
	else if (v->present && v->err)
		set_widget_color(label, &color_orange);

	return label;
}

/* Per-lane GT attributes: one row per attribute, one column per lane */
static void aurora_update_gt(const struct jesd_aurora_gt_status *gt, int has_gt)
{
	GtkWidget *label;
	char text[32];
	int l, i, col;

	if (aurora_gt_grid) {
		gtk_widget_destroy(aurora_gt_grid);
		aurora_gt_grid = NULL;
	}

	if (!has_gt)
		return;

	aurora_gt_grid = gtk_grid_new();
	gtk_grid_set_column_spacing(GTK_GRID(aurora_gt_grid), 20);
	gtk_grid_set_row_spacing(GTK_GRID(aurora_gt_grid), 4);

	label = gtk_label_new(NULL);
	gtk_label_set_markup(GTK_LABEL(label), "<b>GT</b>");
	my_gtk_label_set_xalign(GTK_LABEL(label), 0);
	gtk_grid_attach(GTK_GRID(aurora_gt_grid), label, 0, 0, 1, 1);

	col = 1;
	if (gt->has_dev) {
		label = gtk_label_new("All lanes");
		my_gtk_label_set_xalign(GTK_LABEL(label), 0);
		gtk_grid_attach(GTK_GRID(aurora_gt_grid), label, col++, 0, 1, 1);
	}
	for (l = 0; l < gt->num_lanes; l++) {
		g_snprintf(text, sizeof(text), "Lane %d", l);
		label = gtk_label_new(text);
		my_gtk_label_set_xalign(GTK_LABEL(label), 0);
		gtk_grid_attach(GTK_GRID(aurora_gt_grid), label, col + l, 0, 1, 1);
	}

	for (i = 0; i < AURORA_GT_NUM_ATTRS; i++) {
		int present = gt->dev[i].present;

		for (l = 0; l < gt->num_lanes; l++)
			present |= gt->lane[l][i].present;
		if (!present)
			continue;

		label = gtk_label_new(jesd_aurora_gt_attrs[i].label);
		my_gtk_label_set_xalign(GTK_LABEL(label), 0);
		gtk_grid_attach(GTK_GRID(aurora_gt_grid), label, 0, i + 1, 1, 1);

		col = 1;
		if (gt->has_dev)
			gtk_grid_attach(GTK_GRID(aurora_gt_grid),
					aurora_gt_label(&gt->dev[i], i), col++, i + 1, 1, 1);
		for (l = 0; l < gt->num_lanes; l++)
			gtk_grid_attach(GTK_GRID(aurora_gt_grid),
					aurora_gt_label(&gt->lane[l][i], i), col + l, i + 1, 1, 1);
	}

	gtk_container_add(GTK_CONTAINER(aurora_gt_holder), aurora_gt_grid);
	gtk_widget_show_all(aurora_gt_grid);
}

static void aurora_update_status(int idx)
{
	static struct jesd_aurora_gt_status gt;
	struct jesd_aurora_status st;
	const char *note;
	char text[64];
	int i, ok, has_gt;

	g_mutex_lock(mutex);
	jesd_aurora_read_status(&aurora_devs[idx], &st);
	has_gt = jesd_aurora_read_gt(&aurora_devs[idx], &gt);
	note = jesd_aurora_xcvr_note(&aurora_devs[idx], aurora_sysroot, has_gt);
	g_mutex_unlock(mutex);

	for (i = 0; i < AURORA_NUM_ATTRS; i++) {
		jesd_aurora_format(&st, i, text, sizeof(text));
		gtk_label_set_text(GTK_LABEL(aurora_value[i]), text);
		ok = jesd_aurora_value_ok(&st, i);
		/* NULL restores the theme colour for informational/N/A values */
		set_widget_color(aurora_value[i], ok < 0 ? NULL : ok ? &color_green : &color_red);
	}

	if (note) {
		gtk_label_set_text(GTK_LABEL(aurora_note), note);
		gtk_widget_show(aurora_note);
	} else {
		gtk_widget_hide(aurora_note);
	}

	aurora_update_gt(&gt, has_gt);
}

static int aurora_selected_idx(void)
{
	gchar *item = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(jesd_core_selection));
	int idx = jesd_aurora_find_item(aurora_devs, num_aurora_devs, item);

	g_free(item);

	return idx;
}

void aurora_clear_counters_cb(GtkButton *button, gpointer user_data)
{
	int idx = aurora_selected_idx();
	int ret;

	if (idx < 0)
		return;

	g_mutex_lock(mutex);
	ret = jesd_aurora_clear_counters(&aurora_devs[idx]);
	g_mutex_unlock(mutex);

	if (ret)
		print_output_sys(stderr, "Failed to clear the counters of %s (%d)\n",
				 aurora_devs[idx].name, ret);

	aurora_update_status(idx);
}

/* "Aurora Link Status" frame, shown in place of the JESD204 status */
static void aurora_create_frame(GtkBuilder *builder)
{
	GtkWidget *box4 = GTK_WIDGET(gtk_builder_get_object(builder, "box4"));
	GtkWidget *grid, *label, *align, *button, *vbox;
	int i;

	jesd_status_frame = GTK_WIDGET(gtk_builder_get_object(builder, "frame9"));
	jesd_lane_frame = GTK_WIDGET(gtk_builder_get_object(builder, "frame_lane_status"));

	aurora_frame = gtk_frame_new(NULL);
	label = gtk_label_new(NULL);
	gtk_label_set_markup(GTK_LABEL(label), "<b>Aurora Link Status</b>");
	gtk_frame_set_label_widget(GTK_FRAME(aurora_frame), label);
	gtk_frame_set_shadow_type(GTK_FRAME(aurora_frame), GTK_SHADOW_IN);
	gtk_widget_set_margin_start(aurora_frame, 5);
	gtk_widget_set_margin_end(aurora_frame, 5);
	gtk_widget_set_margin_top(aurora_frame, 5);
	gtk_widget_set_margin_bottom(aurora_frame, 5);

	grid = gtk_grid_new();
	gtk_grid_set_column_spacing(GTK_GRID(grid), 20);
	gtk_grid_set_row_spacing(GTK_GRID(grid), 4);
	gtk_widget_set_margin_start(grid, 12);

	for (i = 0; i < AURORA_NUM_ATTRS; i++) {
		label = gtk_label_new(jesd_aurora_attrs[i].label);
		my_gtk_label_set_xalign(GTK_LABEL(label), 0);
		gtk_grid_attach(GTK_GRID(grid), label, 0, i, 1, 1);

		aurora_value[i] = gtk_label_new("N/A");
		my_gtk_label_set_xalign(GTK_LABEL(aurora_value[i]), 0);
		gtk_grid_attach(GTK_GRID(grid), aurora_value[i], 1, i, 1, 1);
	}

	button = gtk_button_new_with_label("Clear counters");
	g_signal_connect(button, "clicked", G_CALLBACK(aurora_clear_counters_cb), NULL);
	align = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
	gtk_box_pack_start(GTK_BOX(align), button, FALSE, FALSE, 0);
	gtk_grid_attach(GTK_GRID(grid), align, 0, AURORA_NUM_ATTRS, 2, 1);

	vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
	gtk_widget_set_margin_bottom(vbox, 6);
	gtk_box_pack_start(GTK_BOX(vbox), grid, FALSE, FALSE, 0);

	aurora_note = gtk_label_new(NULL);
	my_gtk_label_set_xalign(GTK_LABEL(aurora_note), 0);
	gtk_widget_set_margin_start(aurora_note, 12);
	set_widget_color(aurora_note, &color_orange);
	gtk_widget_set_no_show_all(aurora_note, TRUE);
	gtk_box_pack_start(GTK_BOX(vbox), aurora_note, FALSE, FALSE, 0);

	aurora_gt_holder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
	gtk_widget_set_margin_start(aurora_gt_holder, 12);
	gtk_box_pack_start(GTK_BOX(vbox), aurora_gt_holder, FALSE, FALSE, 0);

	gtk_container_add(GTK_CONTAINER(aurora_frame), vbox);
	gtk_box_pack_start(GTK_BOX(box4), aurora_frame, FALSE, TRUE, 2);
	gtk_box_reorder_child(GTK_BOX(box4), aurora_frame, 1);

	gtk_widget_show_all(aurora_frame);
	gtk_widget_set_no_show_all(aurora_frame, TRUE);
	gtk_widget_hide(aurora_frame);
}

static int update_status(GtkComboBoxText *combo_box, int *encoder)
{
	int cnt = 0, idx;
	char *path;

	gchar *item = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(combo_box));

	if (item == NULL) {
		return cnt;
	}

	idx = jesd_aurora_find_item(aurora_devs, num_aurora_devs, item);
	if (idx >= 0) {
		g_free(item);
		if (grid) {
			gtk_widget_destroy(GTK_WIDGET(grid));
			grid = NULL;
		}
		aurora_show(TRUE);
		aurora_update_status(idx);
		return 0;
	}
	aurora_show(FALSE);

	g_mutex_lock(mutex);
	if (g_jesd_iio_ctx) {
		path = strdup(item);
		*encoder = jesd_update_status(path);
		cnt = jesd_read_all_laneinfo(path, lane_info);
		grid = set_per_lane_status(lane_info, cnt, *encoder, path);
		free(path);
	} else {
		path = get_full_device_path(basedir, item);
		if (!path) {
			g_free(item);
			g_mutex_unlock(mutex);
			return 0;
		}
		*encoder = jesd_update_status(path);
		cnt = jesd_read_all_laneinfo(path, lane_info);
		grid = set_per_lane_status(lane_info, cnt, *encoder, path);
		free(path);
	}
	g_mutex_unlock(mutex);

	return cnt;
}

static gboolean update_page(void)
{
	int encoder;
	gint page = gtk_notebook_get_current_page(nbook);

	if (page == 0) {
		update_status(GTK_COMBO_BOX_TEXT(jesd_core_selection), &encoder);
	}

	return TRUE;
}

void jesd_core_selection_cb(GtkComboBoxText *combo_box, gpointer user_data)
{
	int encoder = JESD204_ENCODER_8B10B, cnt;

	cnt = update_status(combo_box, &encoder);
	create_and_fill_model(cnt, encoder);
}

static void usage(const char *prog)
{
	fprintf(stderr,
		"Usage: %s [-p PATH | -u URI]\n"
		"       %s [-p PATH | --uri URI] [--device LABEL] [--lane N] [--prescale P]\n"
		"            [--mv-per-code MV] [--timeout S] --out BASE\n"
		"\n"
		"  -p, --path PATH     sysfs root prefix (e.g. an sshfs mount)\n"
		"  -u, --uri URI       libiio context URI (e.g. ip:192.168.2.1)\n"
		"\n"
		"Headless capture (no display needed), enabled by --out:\n"
		"  --device LABEL      transceiver label or name (optional with one)\n"
		"  --lane N            lane to scan (default 0)\n"
		"  --prescale P        prescale 0..%d (default 0)\n"
		"  --mv-per-code MV    vertical scale for the vertical_mv CSV column\n"
		"  --timeout S         scan timeout in seconds (default: the longer of\n"
		"                      600 s and the full-count scan time, 0: none)\n"
		"  --out BASE          write BASE.csv and BASE.png\n",
		prog, prog, MAX_PRESCALE);
}

static int parse_int(const char *arg, const char *name, long min, long max, long *val)
{
	char *end;

	errno = 0;
	*val = strtol(arg, &end, 0);
	if (errno || end == arg || *end || *val < min || *val > max) {
		fprintf(stderr, "Invalid %s: %s\n", name, arg);
		return -EINVAL;
	}

	return 0;
}

enum {
	OPT_DEVICE = 1000,
	OPT_LANE,
	OPT_PRESCALE,
	OPT_OUT,
	OPT_MV_PER_CODE,
	OPT_TIMEOUT,
};

int main(int argc, char *argv[])
{
	static const struct option long_opts[] = {
		{ "path",	 required_argument, NULL, 'p' },
		{ "uri",	 required_argument, NULL, 'u' },
		{ "device",	 required_argument, NULL, OPT_DEVICE },
		{ "lane",	 required_argument, NULL, OPT_LANE },
		{ "prescale",	 required_argument, NULL, OPT_PRESCALE },
		{ "out",	 required_argument, NULL, OPT_OUT },
		{ "mv-per-code", required_argument, NULL, OPT_MV_PER_CODE },
		{ "timeout",	 required_argument, NULL, OPT_TIMEOUT },
		{ "help",	 no_argument,	    NULL, 'h' },
		{ NULL, 0, NULL, 0 }
	};
	struct eye_headless_opts headless = {
		.lane = 0,
		.prescale = 0,
		.mv_per_code = 0,
		.timeout_s = EYE_TIMEOUT_AUTO,
	};
	int headless_opt = 0;
	long val;
	GtkWidget *box2;
	GtkWidget *box3;
	GtkWidget *view;
	GtkImage *logo;
	struct stat buf;
	int ret, c, i, cnt = 0;
	char *path = NULL;
	char *uri = NULL;
	opterr = 0;

	while ((c = getopt_long(argc, argv, "p:u:h", long_opts, NULL)) != -1)
		switch (c) {
		case 'p':
			path = optarg;
			remote = 1;
			break;
		case 'u':
			uri = optarg;
			remote = 1;
			break;
		case OPT_DEVICE:
			headless.device = optarg;
			headless_opt = 1;
			break;
		case OPT_LANE:
			if (parse_int(optarg, "lane", 0, MAX_LANES - 1, &val))
				return EXIT_FAILURE;
			headless.lane = val;
			headless_opt = 1;
			break;
		case OPT_PRESCALE:
			if (parse_int(optarg, "prescale", 0, MAX_PRESCALE, &val))
				return EXIT_FAILURE;
			headless.prescale = val;
			headless_opt = 1;
			break;
		case OPT_OUT:
			headless.out = optarg;
			break;
		case OPT_MV_PER_CODE:
			headless.mv_per_code = strtod(optarg, NULL);
			headless_opt = 1;
			break;
		case OPT_TIMEOUT:
			if (parse_int(optarg, "timeout", 0, INT_MAX, &val))
				return EXIT_FAILURE;
			headless.timeout_s = val;
			headless_opt = 1;
			break;
		case 'h':
			usage(argv[0]);
			return 0;
		case '?':
			if (optopt == 0) {
				fprintf(stderr, "Unknown or incomplete option `%s'.\n",
					argv[optind - 1]);
				usage(argv[0]);
			} else if (optopt == 'u' || optopt == 'p' || optopt >= OPT_DEVICE) {
				fprintf(stderr, "Option %s requires an argument.\n",
					argv[optind - 1]);
			} else if (isprint(optopt))
				fprintf(stderr, "Unknown option `-%c'.\n%s [-p PATH] [-d DEVICEINDEX]\n",
					optopt, argv[0]);
			else
				fprintf(stderr,
					"Unknown option character `\\x%x'.\n",
					optopt);

			return 1;

		default:
			abort();
		}

	if (!path || !remote) {
		path = "";
	}

	if (headless.out) {
		/* Headless capture: no GTK, no display */
		headless.uri = uri;
		headless.sysroot = path;
		return eye_headless_capture(&headless) ? EXIT_FAILURE : EXIT_SUCCESS;
	} else if (headless_opt) {
		fprintf(stderr, "--device, --lane, --prescale, --mv-per-code and --timeout need --out\n");
		usage(argv[0]);
		return EXIT_FAILURE;
	}

	if (uri) {
		/* Use libiio */
		g_jesd_iio_ctx = jesd_iio_create_context(uri);
		if (!g_jesd_iio_ctx) {
			fprintf(stderr, "Failed to create IIO context\n");
			return EXIT_FAILURE;
		}
		strcpy(basedir, "iio:context");
	} else {
		ret = snprintf(basedir, sizeof(basedir), "%s/sys/bus/platform/drivers", path);
		if (ret < 0) {
			return EXIT_FAILURE;
		}
	}


	setlocale(LC_NUMERIC, "C");
	mutex = g_new(GMutex, 1);
	g_mutex_init(mutex);

	/* init threads */
	/* gdk_threads_init() is deprecated in GTK3 */
	/* Thread safety is handled automatically */

	gtk_init(&argc, &argv);

	builder = gtk_builder_new();

	if (!gtk_builder_add_from_file(builder, "./jesd.glade", NULL)) {
		if (!gtk_builder_add_from_file(builder, "/usr/local/share/jesd-eye-scan-gtk/jesd.glade", NULL)) {
			if (!gtk_builder_add_from_file(builder, "/usr/share/jesd-eye-scan-gtk/jesd.glade", NULL)) {
				fprintf(stderr, "Error: Could not load jesd.glade\n");
				return EXIT_FAILURE;
			}
		}
	}

	main_window = GTK_WIDGET(gtk_builder_get_object(builder, "window1"));

	nbook = GTK_NOTEBOOK(gtk_builder_get_object(builder, "notebook1"));


	for (i = 0; i < MAX_LANES; i++) {
		char text[32];
		g_snprintf(text, sizeof(text), "checkbutton%d", i + 1);
		lane[i] = GTK_WIDGET(gtk_builder_get_object(builder, text));
	}

	gdk_rgba_parse(&color_red, "red");
	gdk_rgba_parse(&color_green, "green");
	gdk_rgba_parse(&color_orange, "orange");

	link_state = GTK_WIDGET(gtk_builder_get_object(builder, "link_state"));
	measured_link_clock = GTK_WIDGET(gtk_builder_get_object(builder,
								"measured_link_clock"));
	reported_link_clock = GTK_WIDGET(gtk_builder_get_object(builder,
								"reported_link_clock"));
	lane_rate = GTK_WIDGET(gtk_builder_get_object(builder, "lane_rate"));
	lane_rate_div = GTK_WIDGET(gtk_builder_get_object(builder, "lane_rate_div"));
	lmfc_rate = GTK_WIDGET(gtk_builder_get_object(builder, "lmfc_rate"));
	sync_state = GTK_WIDGET(gtk_builder_get_object(builder, "sync_state"));
	link_status = GTK_WIDGET(gtk_builder_get_object(builder, "link_status"));
	sysref_captured = GTK_WIDGET(gtk_builder_get_object(builder,
							    "sysref_captured"));
	sysref_alignment_error = GTK_WIDGET(gtk_builder_get_object(builder,
								   "sysref_alignment_error"));
	measured_device_clock = GTK_WIDGET(gtk_builder_get_object(builder,
								  "measured_device_clock"));
	reported_device_clock = GTK_WIDGET(gtk_builder_get_object(builder,
								  "reported_device_clock"));
	desired_device_clock = GTK_WIDGET(gtk_builder_get_object(builder,
								 "desired_device_clock"));

	tview = GTK_WIDGET(gtk_builder_get_object(builder, "textview1"));

	buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tview));
	gtk_text_buffer_get_iter_at_offset(buffer, &iter, 0);
	gtk_text_buffer_create_tag(buffer, "lmarg", "left_margin", 5, NULL);
	gtk_text_buffer_create_tag(buffer, "blue_fg", "foreground", "blue",
				   NULL);
	gtk_text_buffer_create_tag(buffer, "red_bg", "background", "red", NULL);
	gtk_text_buffer_create_tag(buffer, "italic", "style",
				   PANGO_STYLE_ITALIC, NULL);
	gtk_text_buffer_create_tag(buffer, "bold", "weight", PANGO_WEIGHT_BOLD,
				   NULL);

	progressbar1 =
		GTK_WIDGET(gtk_builder_get_object(builder, "progressbar1"));

	box2 = GTK_WIDGET(gtk_builder_get_object(builder, "box2"));
	sock = gtk_socket_new();
	gtk_widget_set_hexpand(sock, TRUE);
	gtk_widget_set_halign(sock, GTK_ALIGN_FILL);
	gtk_widget_set_vexpand(sock, TRUE);
	gtk_widget_set_valign(sock, GTK_ALIGN_FILL);
	gtk_widget_show(sock);
	gtk_container_add(GTK_CONTAINER(box2), sock);
	gtk_widget_set_size_request(GTK_WIDGET(sock), 480, 360);

	box3 = GTK_WIDGET(gtk_builder_get_object(builder, "jesd_info"));
	view = create_view_and_model(cnt);
	gtk_container_add(GTK_CONTAINER(box3), view);

	finished_eyes =
		GTK_WIDGET(gtk_builder_get_object(builder, "comboboxtext1"));
	gtk_combo_box_text_remove(GTK_COMBO_BOX_TEXT(finished_eyes), 0);

	min_ber = GTK_WIDGET(gtk_builder_get_object(builder, "comboboxtext2"));
	gtk_combo_box_text_remove(GTK_COMBO_BOX_TEXT(min_ber), 0);

	max_ber = GTK_WIDGET(gtk_builder_get_object(builder, "comboboxtext3"));
	gtk_combo_box_text_remove(GTK_COMBO_BOX_TEXT(max_ber), 0);

	device_select = GTK_WIDGET(gtk_builder_get_object(builder,
							  "comboboxtext_device_select"));
	gtk_combo_box_text_remove(GTK_COMBO_BOX_TEXT(device_select), 0);

	jesd_core_selection = GTK_WIDGET(gtk_builder_get_object(builder,
								"jesd_core_selection"));
	gtk_combo_box_text_remove(GTK_COMBO_BOX_TEXT(jesd_core_selection), 0);

	lane_status = GTK_WIDGET(gtk_builder_get_object(builder, "lane_status"));

	gtk_builder_connect_signals(builder, NULL);

	g_signal_connect(G_OBJECT(main_window), "destroy",
			 G_CALLBACK(gtk_main_quit), NULL);

	aurora_create_frame(builder);
	aurora_sysroot = path;
	num_aurora_devs = jesd_aurora_find_devices(path, aurora_devs);

	get_devices(basedir, JESD204_RX_DRIVER_NAME, "status", jesd_core_selection);
	if (!g_jesd_iio_ctx) {
		get_devices(basedir, JESD204_TX_DRIVER_NAME, "status", jesd_core_selection);
	}

	/* Aurora status devices go after the JESD204 cores */
	for (i = 0; i < num_aurora_devs; i++) {
		char item[sizeof(AURORA_ITEM_PREFIX) + sizeof(aurora_devs[0].name)];

		if (snprintf(item, sizeof(item), AURORA_ITEM_PREFIX "%s",
			     aurora_devs[i].name) >= (int)sizeof(item))
			continue;
		gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(jesd_core_selection), item);
	}
	if (gtk_combo_box_get_active(GTK_COMBO_BOX(jesd_core_selection)) < 0)
		gtk_combo_box_set_active(GTK_COMBO_BOX(jesd_core_selection), 0);

	/* Transceivers last: selecting one pairs it with its Aurora status */
	if (!get_devices(basedir, XCVR_DRIVER_NAME, "eyescan_info", device_select)) {
		get_devices(basedir, XCVR_NEW_DRIVER_NAME, "eyescan_info", device_select);
	}

	logo = GTK_IMAGE(gtk_builder_get_object(builder, "logo"));

	if (!stat("./icons/ADIlogo.png", &buf)) {
		g_object_set(logo, "file", "./icons/ADIlogo.png", NULL);
	} else if (!stat("/usr/local/share/jesd-eye-scan-gtk/ADIlogo.png", &buf)) {
		g_object_set(logo, "file", "/usr/local/share/jesd-eye-scan-gtk/ADIlogo.png", NULL);
	} else {
		g_object_set(logo, "file", "/usr/share/jesd-eye-scan-gtk/ADIlogo.png", NULL);
	}

	gtk_widget_show_all(main_window);

	timer = g_timeout_add(1000, (GSourceFunc) update_page, NULL);

	/* enter the GTK main loop */
	gtk_main();
	/* gdk_threads_leave() is deprecated */

	if (g_jesd_iio_ctx)
		jesd_iio_destroy_context(g_jesd_iio_ctx);

	return 0;
}
