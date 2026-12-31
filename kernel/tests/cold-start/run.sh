#!/bin/sh
# SPDX-License-Identifier: GPL-2.0
# run.sh KSRC: takes what a start from the boot loader adds to four drivers out of a kernel tree with the series
# applied, unchanged, and runs it on simulated hardware (test.c): the watchdog's early start, the SMMU entries kept over
# its reset, the panel's way from lit to off, and which storage units are added. Exits non-zero on any failure.
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
K=${1:?usage: run.sh KSRC}
PANEL=$K/drivers/gpu/drm/panel/panel-oculus-hollywood-sharp.c
SMMU=$K/drivers/iommu/arm/arm-smmu/arm-smmu-qcom.c
WDT=$K/drivers/watchdog/qcom-wdt.c
UFS=$K/drivers/ufs/core/ufshcd.c
for f in "$PANEL" "$SMMU" "$WDT" "$UFS"; do [ -f "$f" ] || { echo "run.sh: no $f"; exit 1; }; done
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT

# upto FILE FIRST LAST: from the line that matches FIRST to the end of the definition whose first line matches LAST
upto() {
	awk -v a="$2" -v b="$3" '$0 ~ a { p = 1 } p { print } p && $0 ~ b { q = 1 } q && /^};?$/ { exit }' "$1"
}
{
	sed -n '/^#define HOLLYWOOD_[A-Z_]*	/p' "$PANEL"
	upto "$PANEL" '^struct hollywood_cmd [{]' '^static const struct hollywood_desc hollywood_jdi '
	upto "$PANEL" '^#define HOLLYWOOD_HTOTAL' '^static const struct drm_display_mode hollywood_modes'
	upto "$PANEL" '^static void hollywood_bl_payload' '^static void hollywood_bl_payload'
	upto "$PANEL" '^static void hollywood_power_off' '^static int hollywood_enable_supplies'
	upto "$PANEL" '^static const struct [{]$' '^static const struct hollywood_desc [*]hollywood_find_boot_desc'
	upto "$PANEL" '^#define SPLASH_DSI_CTRL	' '^static void hollywood_splash_stop_video'
	upto "$PANEL" '^static struct clk_bulk_data hollywood_splash_core' '^static int hollywood_splash_off'
} > "$W/panel.h"
upto "$SMMU" '^#define QCOM_SMMU_BOOT_STREAMS' '^static void qcom_smmu_check_boot_streams' > "$W/smmu.h"
{
	upto "$WDT" '^enum wdt_reg' '^enum wdt_reg'
	sed -n '/^#define QCOM_WDT_/p' "$WDT"
	upto "$WDT" '^static const u32 reg_offset_data_kpss' '^static const u32 reg_offset_data_kpss'
	upto "$WDT" '^static int __init __maybe_unused qcom_wdt_start_at_boot' 'qcom_wdt_start_at_boot'
} > "$W/wdt.h"
{
	upto "$UFS" '^static bool ufshcd_ro_lun_added' '^static bool ufshcd_ro_lun_added'
	upto "$UFS" '^static int ufshcd_sdev_init' '^static int ufshcd_sdev_init'
	upto "$UFS" '^static void ufshcd_ro_add_second_lun' '^static void ufshcd_ro_add_second_lun'
	upto "$UFS" '^static int ufshcd_add_lus' '^static int ufshcd_add_lus'
} > "$W/ufs.h"
for f in panel smmu wdt ufs; do [ -s "$W/$f.h" ] || { echo "run.sh: nothing found for $f"; exit 1; }; done
${CC:-cc} -std=gnu11 -O1 -g -Wall -Wextra -Wno-sign-compare -Wno-unused-parameter -Wno-missing-field-initializers \
	-fsanitize=address,undefined -fno-sanitize-recover=all -I "$W" -o "$W/cold-start" "$HERE/test.c"
"$W/cold-start"
