# JESD204 Eye Scan Visualization Utility

A GTK3-based Linux application for visualizing and analyzing eye scan data from JESD204 high-speed serial interfaces on Analog Devices hardware platforms.

## Overview

This project provides two complementary utilities for monitoring and analyzing JESD204 links:

- **`jesd_eye_scan`** - GTK3-based GUI application for eye scan visualization with color-coded BER (Bit Error Rate) display
- **`jesd_status`** - NCurses-based terminal utility for real-time JESD204 link status monitoring

Both applications support two access methods for JESD204 hardware:
- **Direct sysfs access** - Traditional Linux sysfs filesystem interface
- **libiio support** - Cross-platform Industrial I/O library for local and remote access

Both JESD204B (8B/10B encoding) and JESD204C (64B/66B encoding) standards are fully supported.

## Features

### jesd_eye_scan (GUI Application)
- **Eye Diagram Visualization**: Real-time eye scan data display with color-coded BER levels
- **Multi-Lane Support**: Monitor up to 32 lanes simultaneously  
- **Export Capabilities**: Save eye scan data as PNG images and CSV files
- **Clock Validation**: Real-time validation of link, device, and lane rate clocks with accuracy indicators
- **Device Selection**: Auto-discovery and selection of available JESD204 devices
- **Prescale Configuration**: Configurable prescale settings for eye scan measurements
- **Remote Access**: Connect to JESD204 hardware over network via libiio daemon

### jesd_status (Terminal Application)
- **Real-Time Monitoring**: Continuous display of JESD204 link status information
- **Color-Coded Status**: Visual indicators for link health and clock accuracy
- **Lane Information**: Detailed per-lane configuration and error reporting
- **Multiple Device Support**: Cycle through available JESD204 devices
- **Compact Display**: Optimized for terminal/SSH usage
- **Remote Monitoring**: Monitor JESD204 links over network via libiio

## Hardware Requirements

- Linux system with JESD204 hardware using Analog Devices drivers
- JESD204 transceivers with eye scan capability (axi-adxcvr driver)
- Compatible JESD204 IP cores (axi-jesd204-rx, axi-jesd204-tx)

## Dependencies

### Build Dependencies
- **GTK3 Development Libraries**: `libgtk-3-dev` (for jesd_eye_scan)
- **NCurses Development Libraries**: `libncurses5-dev` (for jesd_status)
- **pkg-config**: For dependency detection
- **GCC**: C compiler with C99 support
- **Make**: Build system
- **CMake** *(optional)*: Alternative build system
- **libiio Development Libraries** *(optional)*: `libiio-dev` (for remote access support)

### Runtime Dependencies
- **GTK3**: Version 3.0 or later
- **NCurses**: Version 5 or later
- **Linux Kernel**: With JESD204 and axi-adxcvr driver support
- **libiio** *(optional)*: Version 0.16 or later (for remote access support)

### Installation (Ubuntu/Debian)
```bash
sudo apt-get update
sudo apt-get install libgtk-3-dev libncurses5-dev pkg-config build-essential

# Optional: For libiio support (remote access)
sudo apt-get install libiio-dev
```

### Installation (RHEL/CentOS/Fedora)
```bash
sudo yum install gtk3-devel ncurses-devel pkgconfig gcc make
# or for newer versions:
sudo dnf install gtk3-devel ncurses-devel pkgconfig gcc make

# Optional: For libiio support (remote access)
sudo dnf install libiio-devel  # Fedora/newer RHEL
sudo yum install libiio-devel  # older CentOS/RHEL
```

## Building

### CMake Build System
```bash
# Basic build (sysfs support only)
cmake .                 # Configure build (overwrites Makefile)
make                    # Build with CMake-generated Makefile

# With libiio support (enables remote access)
cmake -DUSE_LIBIIO=ON . # Configure with libiio support
make                    # Build with libiio support
make clean              # Clean build artifacts
```

### Build Configuration Options
- **Default**: Sysfs-only support (no additional dependencies)
- **-DUSE_LIBIIO=ON**: Enable libiio support for remote access
- **-DBUILD_TESTS=OFF**: Skip the unit tests (built by default, run with `ctest`)


## Installation

```bash
sudo make install
```

This installs:
- Executables to `/usr/local/bin/`
- Glade UI file to `/usr/local/share/jesd/`  
- Application icon to `/usr/local/share/jesd/`
- Desktop file to `/usr/local/share/applications`

To install to a different location:
```bash
sudo make DESTDIR=/custom/path install
```

## Usage

### jesd_eye_scan (GUI Application)

**Local Usage (sysfs):**
```bash
./jesd_eye_scan                    # Auto-detect devices
./jesd_eye_scan -p /custom/path    # Specify custom sysfs path
```

**Remote Usage (libiio):**
```bash
# Connect to remote target via IP
./jesd_eye_scan -u ip:192.168.1.100

# Connect to remote target via hostname  
./jesd_eye_scan -u ip:myboard.local

# Connect to local iiod daemon
./jesd_eye_scan -u local:

# Auto-detect (prefers libiio if available)
./jesd_eye_scan
```

**Features:**
- Select JESD204 core from dropdown menu
- Choose transceiver core for eye scan
- Configure prescale settings (1-31)  
- Enable/disable individual lanes
- Real-time status monitoring with color-coded clock validation
- Export eye diagrams as PNG images
- Save measurement data as CSV files

**Alternative Remote Access (SSHFS):**
```bash
# Mount remote filesystem and run locally (fallback method)
sudo sshfs -o allow_other -o sync_read root@target:/ /mnt/remote
./jesd_eye_scan -p /mnt/remote
```

### jesd_status (Terminal Application)

**Local Usage (sysfs):**
```bash
./jesd_status                      # Auto-detect devices  
./jesd_status -p /custom/path      # Specify custom sysfs path
```

**Remote Usage (libiio):**
```bash
# Connect to remote target via IP
./jesd_status -u ip:192.168.1.100

# Connect to remote target via hostname
./jesd_status -u ip:myboard.local

# Connect to local iiod daemon
./jesd_status -u local:

# Auto-detect (prefers libiio if available)
./jesd_status
```

**Interactive Controls:**
- **a or d**: Navigate between devices
- **q/Ctrl+C**: Quit application

**Status Information:**
- Link state and status
- Clock measurements with accuracy validation
- Lane-specific error counts and latency
- CGS (Code Group Synchronization) states
- Frame synchronization status

**Alternative Remote Access (SSHFS):**
```bash
# Mount remote filesystem and run locally (fallback method)
sudo sshfs -o allow_other -o sync_read root@target:/ /mnt/remote
./jesd_status -p /mnt/remote
```

## Aurora links

The eye scan and status tools also work on Aurora 64B66B links whose
transceivers are wrapped by `axi_adxcvr`. The Aurora core owns the GT
(reset, clocking and the link), and `axi_adxcvr` only monitors it: eye
scan, PRBS and loopback.

### Requirements

- **HDL**: `axi_adxcvr` 17.06.a or later (`VERSION` 0x00110661), built with
  `LINK_OWNER_EXT=1` (external link owner mode) and connected to the
  Aurora core through `util_adxcvr_aurora`. The ES engine must be present,
  so use an RX instance (`TX_OR_RX_N=0`) with its `m_axi` connected to
  memory.
  For link status, add `axi_aurora_status` (and `aurora_prbs_gen_check` for the
  payload counters).
- **Linux**: the `axi_adxcvr` driver in monitor-only mode. The driver
  enables it from the synthesis bit, or from the DT property
  `adi,external-link-owner`, and `adi,lane-rate-khz` is required. In this
  mode the driver never resets or retunes the GT, and `eyescan_info` ends
  with `XT: <type> EXT: 1 VR: <range>`. Give the transceiver a DT `label` that contains
  `axi-adxcvr`, for example `axi-adxcvr-aurora-a`, so the tools find it
  over libiio.
- **Linux, link status**: the `axi-aurora-status` driver. Point its
  `adi,xcvr` phandle at the transceiver, so that its `xcvr_label`
  attribute pairs the two.
- **Host**: `gnuplot`. The GUI needs the x11 terminal (`gnuplot-x11`). The
  headless mode only needs the png terminal (`gnuplot-nox` is enough).
  Remote access needs libiio (`-DUSE_LIBIIO=ON`) and `iiod` on the target.

A transceiver is treated as Aurora when its `eyescan_info` reports
`EXT: 1`, or when the `xcvr_label` of an `axi-aurora-status` device names
it (its IIO label, DT label or platform device name). Older drivers that
print `eyescan_info` without `XT`/`EXT`/`VR` keep working.

When `eyescan_info` reports both `XT` and `VR` (the programmed
`RX_EYESCAN_VS_RANGE`), vertical codes are converted to mV:

| VR | GTH (GTHE3, GTHE4), UG576 | GTY (GTYE3, GTYE4), UG578 |
|----|------|------|
| 0 | 1.5 mV/code | 1.6 mV/code |
| 1 | 1.8 mV/code | 2.0 mV/code |
| 2 | 2.2 mV/code | 2.4 mV/code |
| 3 | 2.8 mV/code | 3.3 mV/code |

Other transceiver types, or a missing `XT`/`VR`, stay in codes.

### GUI

```bash
./jesd_eye_scan -u ip:192.168.2.1
```

- **Status Information**: the `axi-aurora-status` devices are listed after the
  JESD204 cores as `aurora:<label>`. Selecting one shows the Aurora link
  status in place of the JESD204 link and lane status:
  - channel up, lane up mask, GT PLL lock, MMCM lock, payload checker lock
  - soft error, hard error, link drop and payload error counters
  - payload word count
  Expected values are green, others red. **Clear counters** resets the
  counters.
- **Eye Scan**: select the transceiver (e.g. `axi-adxcvr-aurora-a`). The
  Info box shows that it is an Aurora transceiver, and the Status
  Information page switches to its status device. Scans work as for
  JESD204. The plot title says Aurora.

`jesd_status -u ip:192.168.2.1` lists the same status devices after the
JESD204 cores. Press `c` to clear the counters of the selected one.

**GT attributes and GTM links.** When the status device also has GT quad
access (Versal GTM, `adi,gt-type = "gtm"`), the Aurora status page shows a
**GT** table, and `jesd_status` shows a `(GT STATUS)` window. They contain
one column per lane (`lane<N>_` attributes) and an "All lanes" column for
device-wide attributes:
- `gt_prbs_locked`, `gt_prbs_errors`, `gt_prbs_cycles`, `gt_prbs_ber`
- `gt_loopback`, `gt_prbs_select`
- `gt_eq_codes`

Only the attributes the driver exposes are listed. A value the driver
cannot read yet (`-EAGAIN` while the GT settles after a reset) shows as
`settling`, and one it does not support shows as `n/a`. GTM has no
statistical eye scan reachable from fabric, so a status device with GT
attributes and no paired transceiver shows **"GTM: no fabric eye scan, see
BER"**. Use the GT PRBS BER as the margin figure for these links. The
headless capture prints the same GT values with the Aurora status.

### Headless capture

`--out` captures one lane without a display, for CI and rate sweeps:

```bash
./jesd_eye_scan --uri ip:192.168.2.1 --device axi-adxcvr-aurora-a \
                --lane 0 --prescale 6 --out zcu102_aurora_a_10g3125
```

| Option | Meaning |
|--------|---------|
| `--uri URI` / `-p PATH` | libiio context, or a sysfs root (local `/` by default) |
| `--device LABEL` | Transceiver label (libiio), platform device or DT label (sysfs). Optional when there is only one |
| `--lane N` | Lane to scan (default 0) |
| `--prescale P` | ES prescale 0..31 (default 0). Each step doubles the samples per point and halves the BER floor |
| `--mv-per-code MV` | Vertical scale for the `vertical_mv` column. Overrides the scale derived from `XT`/`VR` |
| `--timeout S` | Scan timeout in seconds, 0 for none. The default is the longer of 600 s and the time a scan takes when every point runs to the full sample count, which grows with the prescale and as the lane rate drops |
| `--out BASE` | Write `BASE.csv` and `BASE.png` |

The tool starts the scan the same way as the GUI, waits until the driver
reports it is done, and reads the eye. It then prints the openings and
writes both files. If an `axi-aurora-status` device is paired with the
transceiver, its counters are printed before and after the scan, so a
link drop during the scan shows up. Any failure gives a non-zero exit
code: unknown device, lane out of range, scan timeout, short data, or
gnuplot missing.

Example output. These figures come from the synthetic eye of the unit
tests, not from hardware:

```
Device: iio:context/iio:axi-adxcvr-aurora-a (Aurora, XT: 8, EXT: 1)
Lane 0, prescale 6, 10.3125 Gbps, DFE, BER floor 1.49e-09
Vertical scale: 1.500 mV/code (XT 8, VR 0)
Aurora status before scan (aurora-a): channel_up=1 lane_up_mask=0x1 gt_pll_lock=1 ...
Aurora status after scan (aurora-a): channel_up=1 lane_up_mask=0x1 gt_pll_lock=1 ...
Error-free opening at the centre: H 0.246 UI, V 26 codes
Extrapolated BER 1e-06: H 0.323 UI, V 46.1 codes (69.2 mV)
Extrapolated BER 1e-09: H 0.247 UI, V 25.6 codes (38.5 mV)
Extrapolated BER 1e-12: H 0.184 UI, V 8.7 codes (13.0 mV)
Wrote zcu102_aurora_a_10g3125.csv
Wrote zcu102_aurora_a_10g3125.png
```

`BASE.csv` has one line per scan point:

| Column | Meaning |
|--------|---------|
| `horizontal_ui` | Horizontal offset in UI (-0.5 .. 0.5) |
| `vertical_code` | Vertical offset in ES codes |
| `vertical_mv` | Vertical offset in mV (empty when the scale is unknown, see above) |
| `samples` | Bits compared at this point |
| `errors` | Bit errors at this point |
| `ber` | Measured BER. With no errors it is 1/samples, an upper bound |
| `ber_extrapolated` | Dual-Dirac BER used for the contours (empty where unknown) |

### Plot: BER contours and bathtub

The GUI plot, saved PNGs and headless PNGs all have the same two panels:
- **Statistical eye.** It shows the measured BER and the measured contours
  as before. It adds BER contours at 1e-6, 1e-9 and 1e-12, extrapolated
  below the measurement floor.
- **Horizontal bathtub.** It is taken through vertical code 0, with the
  measured points and the dual-Dirac fit. It shows the eye width at each
  target BER.

The extrapolation uses the Q-scale / dual-Dirac method:
1. In every row and column, the points with errors and a BER of at most
   1e-3 are fitted as straight lines on the Q-scale (transition density
   0.5), one line per eye edge.
2. The two edges are summed.
3. Points with no errors are not used, because their BER is only an upper
   bound.

The details are in `jesd_eye_math.c`. A scan at a higher prescale lowers
the floor and gives the fit more points.

## System Integration

### Systemd Service (Optional)
For headless monitoring, create a systemd service:

```ini
[Unit]
Description=JESD204 Status Monitor
After=multi-user.target

[Service]
Type=simple  
ExecStart=/usr/local/bin/jesd_status
Restart=always
User=root

[Install]
WantedBy=multi-user.target
```

## Troubleshooting

### Common Issues

**"Could not open current directory"**
- Ensure JESD204 hardware is present and drivers are loaded
- Check that sysfs path contains JESD204 device entries
- Verify permissions to access `/sys/bus/platform/devices/`

**"Failed to find JESD devices"**  
- Confirm axi-jesd204-rx/tx drivers are loaded: `lsmod | grep jesd`
- Check for device tree entries: `ls /sys/bus/platform/devices/*jesd*`
- Verify hardware compatibility with driver version

**GUI Application Won't Start**
- Ensure X11 forwarding for SSH: `ssh -X user@host`
- Check GTK3 installation: `pkg-config --modversion gtk+-3.0`
- Verify display environment: `echo $DISPLAY`

**Clock Accuracy Warnings**
- Red clock indicators show >200 PPM deviation from expected values
- Check hardware clock sources and PLL configuration
- Verify SYSREF timing and alignment

**Remote Access Issues (libiio)**
- Ensure iiod daemon is running on target: `systemctl start iiod`
- Check network connectivity: `ping target_ip`  
- Verify firewall allows port 30431: `sudo ufw allow 30431`
- For USB connections, use: `./jesd_status -u usb:`

### Debug Mode
Set environment variable for detailed output:
```bash
export GTK_DEBUG=interactive
./jesd_eye_scan
```
## Development

### Code Style
The project follows Linux kernel coding style.


### Architecture Overview
- **jesd_common.[ch]**: Shared interface and data structures
  - Unified API supporting both sysfs (local) and libiio (local/remote) access
  - Automatic backend selection based on availability
  - Multiple device discovery for JESD204 cores and transceivers
- **jesd_status.c**: NCurses-based terminal application  
- **jesd_eye_scan.c**: GTK3-based GUI application
- **jesd.glade**: Glade UI definition file

## License

Copyright 2019-2025 (c) Analog Devices, Inc.

All rights reserved. See [LICENSE.txt](LICENSE.txt) for full license terms.

## Links

- **Documentation**: http://wiki.analog.com/resources/tools-software/linux-software/jesd_eye_scan
- **Hardware Support**: https://wiki.analog.com/resources/fpga/docs/axi_jesd204
- **Driver Documentation**: https://wiki.analog.com/resources/tools-software/linux-drivers/jesd204
- **libiio Library**: https://github.com/analogdevicesinc/libiio
- **IIO Documentation**: https://wiki.analog.com/resources/tools-software/linux-software/libiio

## Contributing

1. Follow Linux kernel coding style
2. Test changes with both build systems (Makefile and CMake)
4. Ensure no compiler warnings with `-Wall`
5. Update documentation for new features
6. Verify compatibility with both JESD204B and JESD204C modes
7. Test both sysfs and libiio backends when applicable
