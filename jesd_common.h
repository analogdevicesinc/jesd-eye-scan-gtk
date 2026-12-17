/***************************************************************************//**
*   @file   jesd_common.h
*   @brief  JESD204 Status Information Utility
*   @author Michael Hennerich (michael.hennerich@analog.com)
********************************************************************************
* Copyright (c) 2019-2026 Analog Devices, Inc. All rights reserved.
*
* SPDX-License-Identifier: LicenseRef-ADI-BSD-5-Clause
*
* An ADI specific BSD license, which can be found in the top level directory
* of this repository (LICENSE.txt), and also on-line at:
* https://github.com/analogdevicesinc/jesd-eye-scan-gtk/blob/main/LICENSE.txt
*******************************************************************************/

#ifndef JESD_COMMON_H_
#define JESD_COMMON_H_

/* Always include libiio headers when available, but gracefully degrade */
#ifdef USE_LIBIIO
#include <iio.h>
#else
/* Stub definitions when libiio is not available */
struct iio_context;
struct iio_device;
#endif

#define JESD204B_LANE_ENABLE	"enable"
#define JESD204B_PRESCALE	"prescale"
#define JESD204B_EYE_DATA	"eye_data"

#define MAX_LANES		32
#define MAX_DEVICES		8
#define MAX_PRESCALE		31
#define MAX_SYSFS_STRING_SIZE	32

#define PPM(x)			((x) / 1000000.0)
#define CLOCK_ACCURACY		200

#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))

/* Use GLib's MAX/MIN macros if available, otherwise define our own */
#ifndef MAX
#define MAX(a,b) (((a)>(b))?(a):(b))
#endif
#ifndef MIN
#define MIN(a,b) (((a)<(b))?(a):(b))
#endif

#define JESD204_ENCODER_8B10B   0
#define JESD204_ENCODER_64B66B  1

#define JESD204_RX_DRIVER_NAME	"axi-jesd204-rx"
#define JESD204_TX_DRIVER_NAME	"axi-jesd204-tx"
#define XCVR_DRIVER_NAME	"axi_adxcvr"
#define XCVR_NEW_DRIVER_NAME	"axi_adxcvr_drv"
/* IIO name of the Aurora link status/monitor peripheral */
#define AURORA_STATUS_DRIVER_NAME	"axi-aurora-status"
/* Prefix of Aurora status entries in the device lists of the tools */
#define AURORA_ITEM_PREFIX	"aurora:"

struct jesd204b_laneinfo {
	unsigned did;		/* DID Device ID */
	unsigned bid;		/* BID Bank ID */
	unsigned lid;		/* LID Lane ID */
	unsigned l;		/* Number of Lanes per Device */
	unsigned scr;		/* SCR Scrambling Enabled */
	unsigned f;		/* Octets per Frame */
	unsigned k;		/* Frames per Multiframe */
	unsigned m;		/* Converters per Device */
	unsigned n;		/* Converter Resolution */
	unsigned cs;		/* Control Bits per Sample */
	unsigned s;		/* Samples per Converter per Frame Cycle */
	unsigned nd;		/* Total Bits per Sample */
	unsigned hd;		/* High Density Format */
	unsigned fchk;		/* Checksum */
	unsigned cf;		/* Control Words per Frame Cycle per Link */
	unsigned adjcnt;	/* ADJCNT Adjustment step count */
	unsigned phyadj;	/* PHYADJ Adjustment request */
	unsigned adjdir;	/* ADJDIR Adjustment direction */
	unsigned jesdv;		/* JESD204 Version */
	unsigned subclassv;	/* JESD204 subclass version */

	unsigned long fc;

	unsigned lane_errors;
	unsigned lane_latency_multiframes;
	unsigned lane_latency_octets;
	unsigned lane_latency_min; /* 204C modes only */
	unsigned lane_latency_max; /* 204C modes only */

	char cgs_state[MAX_SYSFS_STRING_SIZE];
	char init_frame_sync[MAX_SYSFS_STRING_SIZE];
	char init_lane_align_seq[MAX_SYSFS_STRING_SIZE];
	char ext_multiblock_align_state[MAX_SYSFS_STRING_SIZE];
};

struct jesd204b_xcvr_eyescan_info {

	unsigned es_hsize;
	unsigned es_vsize;
	unsigned long long cdr_data_width;
	unsigned num_lanes;
	unsigned lpm;
	unsigned long lane_rate;
	int xcvr_type;		/* XT: field, -1 when not reported */
	int ext_link_owner;	/* EXT: field, -1 when not reported */
	int vs_range;		/* VR: field (RX_EYESCAN_VS_RANGE), -1 when not reported */
	char gt_interface_path[PATH_MAX];
};

struct jesd204b_jesd204_status {

	char link_state[MAX_SYSFS_STRING_SIZE];
	char measured_link_clock[MAX_SYSFS_STRING_SIZE];
	char reported_link_clock[MAX_SYSFS_STRING_SIZE];
	char measured_device_clock[MAX_SYSFS_STRING_SIZE];
	char reported_device_clock[MAX_SYSFS_STRING_SIZE];
	char desired_device_clock[MAX_SYSFS_STRING_SIZE];
	char lane_rate[MAX_SYSFS_STRING_SIZE];
	char lane_rate_div[MAX_SYSFS_STRING_SIZE];
	char lmfc_rate[MAX_SYSFS_STRING_SIZE];
	char sync_state[MAX_SYSFS_STRING_SIZE];
	char link_status[MAX_SYSFS_STRING_SIZE];
	char sysref_captured[MAX_SYSFS_STRING_SIZE];
	char sysref_alignment_error[MAX_SYSFS_STRING_SIZE];
	char external_reset[MAX_SYSFS_STRING_SIZE];
};

char *get_full_device_path(const char *basedir, const char *device);
int jesd_find_devices(const char *basedir, const char *driver, const char *file_exists,
		      char devices[MAX_DEVICES][PATH_MAX], int start);
int read_laneinfo(const char *basedir, unsigned lane,
		  struct jesd204b_laneinfo *info);
int read_all_laneinfo(const char *path,
		      struct jesd204b_laneinfo lane_info[MAX_LANES]);
int read_jesd204_status(const char *basedir,
			struct jesd204b_jesd204_status *info);
int read_encoding(const char *basedir);

/* libiio-based structures - always available */
struct jesd_iio_context {
	struct iio_context *ctx;
	struct iio_device *jesd_devices[MAX_DEVICES];  /* All JESD204 devices */
	int num_jesd_devices;
	struct iio_device *xcvr_devices[MAX_DEVICES];  /* All transceiver devices */
	int num_xcvr_devices;
	struct iio_device *aurora_devices[MAX_DEVICES];  /* axi-aurora-status devices */
	int num_aurora_devices;
	char *uri;  /* NULL for local context */
};

/* Unified API - always available, implemented differently based on USE_LIBIIO */
struct jesd_iio_context *jesd_iio_create_context(const char *uri);
void jesd_iio_destroy_context(struct jesd_iio_context *ctx);
int jesd_iio_find_devices(struct jesd_iio_context *ctx,
			  char devices[MAX_DEVICES][PATH_MAX]);
int jesd_iio_find_xcvr_devices(struct jesd_iio_context *ctx,
			       char devices[MAX_DEVICES][PATH_MAX]);
int jesd_iio_read_encoding(struct iio_device *dev);
int jesd_iio_read_laneinfo(struct iio_device *dev, unsigned lane,
			   struct jesd204b_laneinfo *info);
int jesd_iio_read_all_laneinfo(struct iio_device *dev,
			       struct jesd204b_laneinfo lane_info[MAX_LANES]);
int jesd_iio_read_jesd204_status(struct iio_device *dev,
				 struct jesd204b_jesd204_status *info);
int jesd_iio_read_attr(struct iio_device *dev, const char *attr,
		       char *buf, size_t len);
int jesd_iio_write_attr(struct iio_device *dev, const char *attr,
			const char *value);
int jesd_iio_device_attr_read_longlong(struct iio_device *dev,
					  const char *attr,
					  long long int *value);
int jesd_iio_device_attr_read(struct iio_device *dev, const char *attr,
			      char *buf, size_t len);
/* Unified wrapper functions that automatically choose sysfs or libiio */
int jesd_read_encoding(const char *path_or_device);
int jesd_read_laneinfo(const char *path_or_device, unsigned lane,
		       struct jesd204b_laneinfo *info);
int jesd_read_all_laneinfo(const char *path_or_device,
			   struct jesd204b_laneinfo lane_info[MAX_LANES]);
int jesd_read_jesd204_status(const char *path_or_device,
			     struct jesd204b_jesd204_status *info);
int jesd_write_attr(const char *path_or_device, const char *attr, const char *value);
int jesd_read_attr(const char *path_or_device, const char *attr, char *buf, size_t len);

struct iio_device *get_iio_device_from_path(const char *path_or_device);

/* Aurora link status (axi-aurora-status IIO devices) */
enum jesd_aurora_attr {
	AURORA_CHANNEL_UP,
	AURORA_LANE_UP_MASK,
	AURORA_GT_PLL_LOCK,
	AURORA_MMCM_LOCKED,
	AURORA_SOFT_ERRORS,
	AURORA_HARD_ERRORS,
	AURORA_LINK_DROPS,
	AURORA_PAYLOAD_ERRORS,
	AURORA_PAYLOAD_WORDS,
	AURORA_PAYLOAD_LOCKED,
	AURORA_NUM_LANES,
	AURORA_NUM_ATTRS
};

struct jesd_aurora_attr_desc {
	const char *attr;	/* IIO device attribute */
	const char *label;	/* display name */
};

extern const struct jesd_aurora_attr_desc jesd_aurora_attrs[AURORA_NUM_ATTRS];

struct jesd_aurora_dev {
	char name[128];			/* IIO label, or name/id */
	char path[PATH_MAX];		/* sysfs directory (sysfs mode) */
	struct iio_device *iio_dev;	/* libiio mode */
	char xcvr_label[128];		/* paired transceiver, "" if unknown */
};

struct jesd_aurora_status {
	unsigned long long val[AURORA_NUM_ATTRS];
	unsigned valid;			/* bit n set when val[n] was read */
};

/*
 * Find the axi-aurora-status devices: over libiio when g_jesd_iio_ctx is set,
 * otherwise in <sysroot>/sys/bus/iio/devices. Returns the number found.
 */
int jesd_aurora_find_devices(const char *sysroot,
			     struct jesd_aurora_dev devs[MAX_DEVICES]);
int jesd_aurora_read_status(const struct jesd_aurora_dev *dev,
			    struct jesd_aurora_status *st);
int jesd_aurora_clear_counters(const struct jesd_aurora_dev *dev);
/*
 * Index of the status device whose xcvr_label names the transceiver at
 * xcvr_path ("iio:context/iio:<label>" or a sysfs device directory), or -1.
 */
int jesd_aurora_find_for_xcvr(const struct jesd_aurora_dev *devs, int num,
			      const char *xcvr_path);
/* Index of the device named by an AURORA_ITEM_PREFIX list entry, or -1 */
int jesd_aurora_find_item(const struct jesd_aurora_dev *devs, int num,
			  const char *item);
/* 1 when the value is as expected, 0 when not, -1 for informational/unknown */
int jesd_aurora_value_ok(const struct jesd_aurora_status *st,
			 enum jesd_aurora_attr attr);
void jesd_aurora_format(const struct jesd_aurora_status *st,
			enum jesd_aurora_attr attr, char *buf, size_t len);

/*
 * Optional GT attributes of axi-aurora-status (GT quad register access, e.g.
 * Versal GTM). Each one may exist per lane ("lane<N>_<attr>") and/or for the
 * whole device ("<attr>"). Values are shown as the driver formats them.
 */
enum jesd_aurora_gt_attr {
	AURORA_GT_PRBS_LOCKED,
	AURORA_GT_PRBS_ERRORS,
	AURORA_GT_PRBS_CYCLES,
	AURORA_GT_PRBS_BER,
	AURORA_GT_LOOPBACK,
	AURORA_GT_PRBS_SELECT,
	AURORA_GT_EQ_CODES,
	AURORA_GT_NUM_ATTRS
};

#define AURORA_GT_MAX_LANES	16
#define AURORA_GT_VAL_SIZE	192

extern const struct jesd_aurora_attr_desc jesd_aurora_gt_attrs[AURORA_GT_NUM_ATTRS];

/* Message shown for a status device that has GT attributes but no xcvr */
#define AURORA_GTM_NOTE		"GTM: no fabric eye scan, see BER"

struct jesd_aurora_gt_value {
	int present;			/* the attribute exists */
	int err;			/* 0, or the negative errno of the read */
	char text[AURORA_GT_VAL_SIZE];
};

struct jesd_aurora_gt_status {
	int num_lanes;			/* lanes with at least one laneN_ attribute */
	int has_dev;			/* at least one device-wide attribute */
	struct jesd_aurora_gt_value dev[AURORA_GT_NUM_ATTRS];
	struct jesd_aurora_gt_value lane[AURORA_GT_MAX_LANES][AURORA_GT_NUM_ATTRS];
};

/* Returns 1 when any GT attribute was found, 0 otherwise */
int jesd_aurora_read_gt(const struct jesd_aurora_dev *dev,
			struct jesd_aurora_gt_status *gt);
/* Display text of one value: the value, "settling", "n/a" or "error <n>" */
const char *jesd_aurora_gt_text(const struct jesd_aurora_gt_value *v);
/* 1 expected, 0 not, -1 informational (same convention as above) */
int jesd_aurora_gt_value_ok(const struct jesd_aurora_gt_value *v,
			    enum jesd_aurora_gt_attr attr);
/*
 * 1 when xcvr_label names an eye scan transceiver that exists: in the libiio
 * context, or under <sysroot>/sys/bus/platform/drivers/axi_adxcvr*.
 */
int jesd_aurora_has_xcvr(const struct jesd_aurora_dev *dev, const char *sysroot);
/*
 * Note to show for a status device without an eye scan transceiver:
 * AURORA_GTM_NOTE when it has GT attributes, NULL when it has a transceiver.
 */
const char *jesd_aurora_xcvr_note(const struct jesd_aurora_dev *dev,
				  const char *sysroot, int has_gt);

/* Global context management */
extern struct jesd_iio_context *g_jesd_iio_ctx;


#endif
