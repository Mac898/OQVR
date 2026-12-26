// SPDX-License-Identifier: GPL-2.0
/*
 * Userspace-from-APK handoff (extent route): give the target kernel read-only
 * access to one installed APK on FBE-encrypted /data.
 *
 * While Android still runs (userspace frozen), the loader:
 *   L1  opens the APK under /data/app (strict path policy),
 *   L2  checks its fscrypt policy (v1, contents 127, filenames 4, same
 *       descriptor as /data/app),
 *   L3  checks the file itself (single-device f2fs, regular, not inline or
 *       compressed, inode and size equal to the caller's stat; fs-verity
 *       is allowed and logged),
 *   L4  copies the 64-byte system-DE master key into the key page in standard
 *       AES-XTS order and cross-checks it against the blk-crypto key Android
 *       itself programs for that inode,
 *   L5  freezes the /data superblock (bounded; a stuck freeze panics),
 *   L6  maps every file block to a userdata block with bmap(), twice,
 *   L7  writes the key page and metadata region (qkx_handoff.h).
 *
 * Optionally one more file goes the same way: extra= (exactly
 * QKX_EXTRA_PATH, at most QKX_EXTRA_MAX bytes), a file the caller staged under
 * /data/local/tmp for the target (its private files). It gets every check an
 * APK gets (L2, L3, the same master key descriptor as /data/app), plus its own
 * blk-crypto cross-check, and is mapped after the APKs as the last file
 * record. Its shape and policy are also checked once at staging time, before
 * anything is frozen, so the common refusal happens at insmod.
 *
 * Optionally a read-only add-on image goes after it: addon= (exactly
 * QKX_ADDON_PATH, at most QKX_ADDON_MAX bytes), a file the app placed in its
 * system-DE directory for the target to mount read-only (a squashfs of
 * programs the user supplies). It gets exactly the extra file's checks, at
 * staging and at the jump, and is mapped as one more read-only file record.
 * Every file record, this one included, holds at most QKX_FILE_MAX_EXTENTS
 * extents, the consumer's per-file limit.
 *
 * Optionally a read-write volume goes last: volume= (exactly QKX_VOLUME_PATH),
 * a fixed-size file the app created pinned in a system-DE directory and wrote
 * in full, with a canary in the first and last block of every 2 MiB group
 * (qkx_handoff.h). It gets every check the extra file gets, plus: f2fs pin
 * flag set, pin GC-failure count far below f2fs's unpin threshold, no atomic
 * write and no writer holding it open, checkpointing enabled, its first canary
 * (read through the VFS) carrying volume_nonce=, a whole number of groups with
 * every extent boundary on a group boundary, at most QKX_FILE_MAX_EXTENTS
 * extents, and extents disjoint from every other mapped file and from each
 * other. Its record carries QKX_FILE_F_RW and
 * a trailer. A volume_* value out of form or range refuses the load
 * (qkx_handoff_check_params). After that any volume failure only drops the
 * volume: the jump goes on with the other files, never with a guessed map. With volume_required=1 (a launch
 * whose Linux must not start without it) the same failure refuses the jump
 * instead: the self-check mode (selfcheck_only=1, run while the display is
 * still on) makes the volume's checks that need no freeze, and a failure at
 * the jump unwinds like any other file's (/data thawed, back to Android).
 *
 * Every self-check reads only non-secret fields before any key byte is
 * touched. Any failure refuses the jump: the key page is wiped, /data is
 * thawed and the caller thaws userspace. Nothing here writes storage except
 * the f2fs checkpoint that freeze_super() issues, which is the same kind of
 * write as sync(2).
 *
 * Logging rule: never print key bytes, CRCs of secret data, or descriptors.
 */
#include <linux/bio.h>
#include <linux/blkdev.h>
#include <linux/completion.h>
#include <linux/crc32.h>
#include <linux/ctype.h>
#include <linux/device-mapper.h>
#include <linux/genhd.h>
#include <linux/io.h>
#include <linux/key.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/mount.h>
#include <linux/namei.h>
#include <linux/random.h>
#include <linux/scatterlist.h>
#include <linux/slab.h>
#include <linux/sort.h>
#include <linux/string.h>
#include <linux/stringify.h>
#include <linux/uaccess.h>
#include <linux/vmalloc.h>
#include <crypto/algapi.h>
#include <crypto/skcipher.h>
#include <asm/unaligned.h>
/* Private headers of this exact kernel build (KSRC). */
#include "fscrypt_private.h"
#include <linux/f2fs_fs.h>
#include "f2fs.h"
#include "qkx_handoff.h"
#include "qkx_internal.h"

#ifdef CONFIG_GCC_PLUGIN_RANDSTRUCT
#error "handoff.c mirrors private struct layouts; RANDSTRUCT kernels are unsupported"
#endif
#ifndef CONFIG_FS_ENCRYPTION_INLINE_CRYPT
#error "handoff.c expects CONFIG_FS_ENCRYPTION_INLINE_CRYPT (mode 127 via blk-crypto)"
#endif

#define QKX_META_PAGES (QKX_HANDOFF_META_SIZE / PAGE_SIZE)
#define QKX_MANIFEST_MAX SZ_64K
#define QKX_FS_BLOCK 4096
#define QKX_EXTRA_PATH "/data/local/tmp/qkx-user.cpio"
#define QKX_EXTRA_MAX (64ULL << 20)	/* <= 16384 blocks: one file's extent limit in the consumer */
#define QKX_ADDON_PATH "/data/misc/oqvr/addon.sqfs"
#define QKX_ADDON_MAX (2ULL << 30)	/* 524288 blocks */
#define QKX_VOLUME_PATH "/data/misc/oqvr/rw-volume.img"
#define QKX_VOL_GROUP_BYTES ((u64)QKX_VOL_GROUP_BLOCKS * QKX_FS_BLOCK)
#define QKX_MAX_EXTENTS_ALL (QKX_HANDOFF_META_SIZE / sizeof(struct qkx_meta_extent_v1))
/* The apps watchdog is petted after this many blocks mapped (1 GiB). */
#define QKX_PET_BLOCKS (1U << 18)
#define QKX_WDT_RST 0x04		/* the register loader.c pets it with */

static unsigned int handoff;
static char *apk[QKX_HANDOFF_MAX_FILES];
static unsigned int n_apk;
static unsigned long long apk_ino[QKX_HANDOFF_MAX_FILES];
static unsigned int n_apk_ino;
static unsigned long long apk_size[QKX_HANDOFF_MAX_FILES];
static unsigned int n_apk_size;
static char *apk_package;
static char *apk_manifest;
static bool key_selftest;
static bool raw_read_ok;
static unsigned int handoff_freeze_timeout_ms = 10000;
static char *extra;
static unsigned long long extra_ino;
static unsigned long long extra_size;
static char *addon;
static unsigned long long addon_ino;
static unsigned long long addon_size;
static char *volume;
static unsigned long long volume_ino;
static unsigned long long volume_size;
static char *volume_nonce;
static bool volume_required;
static unsigned int n_files;		/* n_apk, + 1 with extra=, + 1 with addon= (the volume is not counted) */

module_param(handoff, uint, 0);
MODULE_PARM_DESC(handoff, "Userspace handoff: 0 off (default), 1 FBE extent route (one key page + extent map for the APK(s) in apk=). 2 (metadata key, path B) is not implemented. Requires execute=1.");
module_param_array(apk, charp, &n_apk, 0);
MODULE_PARM_DESC(apk, "Comma-separated APK paths: /data/app/~~*/<apk_package>-*/base.apk or split_*.apk (max 4)");
module_param_array(apk_ino, ullong, &n_apk_ino, 0);
MODULE_PARM_DESC(apk_ino, "Inode number of each apk= entry, as stat on the device reports it");
module_param_array(apk_size, ullong, &n_apk_size, 0);
MODULE_PARM_DESC(apk_size, "Size in bytes of each apk= entry, as stat on the device reports it");
module_param(apk_package, charp, 0);
MODULE_PARM_DESC(apk_package, "Package name whose code directory every apk= entry must live in");
module_param(apk_manifest, charp, 0);
MODULE_PARM_DESC(apk_manifest, "Host-generated qkx-manifest.json under /data/local/tmp; copied verbatim into the metadata region");
module_param(key_selftest, bool, 0);
MODULE_PARM_DESC(key_selftest, "key self-test dry run: L1-L4 + bmap of block 0 without freezing, read that one userdata block raw, decrypt in software and compare with block 0 read through the VFS. Prints match/no-match only. Requires execute=0 and raw_read_ok=1; nothing is staged.");
module_param(raw_read_ok, bool, 0);
MODULE_PARM_DESC(raw_read_ok, "Explicit consent for key_selftest's single read-only 4 KiB raw read of the userdata partition");
module_param(handoff_freeze_timeout_ms, uint, 0);
MODULE_PARM_DESC(handoff_freeze_timeout_ms, "Bound on freeze_super(/data); expiry panics (reboot to Android). Default 10000, max 60000");
module_param(extra, charp, 0);
MODULE_PARM_DESC(extra, "Optional extra file mapped after the APK(s), handoff=1 only: exactly " QKX_EXTRA_PATH);
module_param(extra_ino, ullong, 0);
MODULE_PARM_DESC(extra_ino, "Inode number of extra=, as stat on the device reports it");
module_param(extra_size, ullong, 0);
MODULE_PARM_DESC(extra_size, "Size in bytes of extra=, as stat on the device reports it (at most 64 MiB)");
module_param(addon, charp, 0);
MODULE_PARM_DESC(addon, "Optional read-only add-on image mapped after extra=, handoff=1 only: exactly " QKX_ADDON_PATH);
module_param(addon_ino, ullong, 0);
MODULE_PARM_DESC(addon_ino, "Inode number of addon=, as stat on the device reports it");
module_param(addon_size, ullong, 0);
MODULE_PARM_DESC(addon_size, "Size in bytes of addon=, as stat on the device reports it (at most 2 GiB)");
module_param(volume, charp, 0);
MODULE_PARM_DESC(volume, "Optional read-write volume mapped last, handoff=1 only: exactly " QKX_VOLUME_PATH ". A volume_* value out of range refuses the load; after that a volume check failing drops only the volume");
module_param(volume_ino, ullong, 0);
MODULE_PARM_DESC(volume_ino, "Inode number of volume=, as stat on the device reports it");
module_param(volume_size, ullong, 0);
MODULE_PARM_DESC(volume_size, "Size in bytes of volume=: a multiple of 2 MiB, 64 MiB to 90 GiB");
module_param(volume_nonce, charp, 0);
MODULE_PARM_DESC(volume_nonce, "The volume's nonce, 32 hex digits, as the app wrote it into every canary");
module_param(volume_required, bool, 0);
MODULE_PARM_DESC(volume_required, "With volume=: a volume check failing refuses the jump instead of dropping the volume; with selfcheck_only=1 the checks that need no freeze are made at once");

/* dm-default-key private target state (drivers/md/dm-default-key.c), read for
 * its non-secret geometry fields only. Mirrored up to sector_size. */
struct qkx_default_key_c {
	struct dm_dev *dev;
	sector_t start;
	const char *cipher_string;
	u64 iv_offset;
	unsigned int sector_size;
};

/* fs/crypto/inline_crypt.c; base is the first member. */
struct qkx_fscrypt_blk_crypto_key {
	struct blk_crypto_key base;
};

/* Private fields and constants this file reads, for selfcheck.c to compare
 * with the running kernel's BTF. dm_target/target_type are public headers but
 * no imported symbol's CRC covers them (dm_* are resolved by name). */
const struct qkx_layout qkx_handoff_layout[] = {
	QKX_FIELD(QKX_G_HANDOFF, "f2fs_sb_info", struct f2fs_sb_info, sb),
	QKX_FIELD(QKX_G_HANDOFF, "f2fs_sb_info", struct f2fs_sb_info, s_flag),
	QKX_FIELD(QKX_G_HANDOFF, "f2fs_sb_info", struct f2fs_sb_info, s_ndevs),
	QKX_ENUM(QKX_G_HANDOFF, SBI_CP_DISABLED),
	QKX_FIELD(QKX_G_HANDOFF, "f2fs_sb_info", struct f2fs_sb_info, gc_pin_file_threshold),
	QKX_FIELD(QKX_G_HANDOFF, "f2fs_inode_info", struct f2fs_inode_info, vfs_inode),
	QKX_FIELD(QKX_G_HANDOFF, "f2fs_inode_info", struct f2fs_inode_info, i_gc_failures),
	QKX_FIELD(QKX_G_HANDOFF, "f2fs_inode_info", struct f2fs_inode_info, flags),
	QKX_ENUM(QKX_G_HANDOFF, FI_PIN_FILE),
	QKX_ENUM(QKX_G_HANDOFF, FI_ATOMIC_FILE),
	QKX_ENUM(QKX_G_HANDOFF, GC_FAILURE_PIN),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_info", struct fscrypt_info, ci_key),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_info", struct fscrypt_info, ci_inlinecrypt),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_info", struct fscrypt_info, ci_inode),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_info", struct fscrypt_info, ci_master_key),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_info", struct fscrypt_info, ci_policy),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_prepared_key", struct fscrypt_prepared_key, blk_key),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_master_key", struct fscrypt_master_key, mk_secret),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_master_key", struct fscrypt_master_key, mk_secret_sem),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_master_key", struct fscrypt_master_key, mk_spec),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_master_key_secret", struct fscrypt_master_key_secret, size),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_master_key_secret", struct fscrypt_master_key_secret, is_hw_wrapped),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_master_key_secret", struct fscrypt_master_key_secret, raw),
	QKX_FIELD(QKX_G_HANDOFF, "fscrypt_blk_crypto_key", struct qkx_fscrypt_blk_crypto_key, base),
	QKX_FIELD(QKX_G_HANDOFF, "blk_crypto_key", struct blk_crypto_key, crypto_mode),
	QKX_FIELD(QKX_G_HANDOFF, "blk_crypto_key", struct blk_crypto_key, data_unit_size),
	QKX_FIELD(QKX_G_HANDOFF, "blk_crypto_key", struct blk_crypto_key, size),
	QKX_FIELD(QKX_G_HANDOFF, "blk_crypto_key", struct blk_crypto_key, is_hw_wrapped),
	QKX_FIELD(QKX_G_HANDOFF, "blk_crypto_key", struct blk_crypto_key, raw),
	QKX_FIELD(QKX_G_HANDOFF, "default_key_c", struct qkx_default_key_c, dev),
	QKX_FIELD(QKX_G_HANDOFF, "default_key_c", struct qkx_default_key_c, start),
	QKX_FIELD(QKX_G_HANDOFF, "default_key_c", struct qkx_default_key_c, cipher_string),
	QKX_FIELD(QKX_G_HANDOFF, "default_key_c", struct qkx_default_key_c, iv_offset),
	QKX_FIELD(QKX_G_HANDOFF, "default_key_c", struct qkx_default_key_c, sector_size),
	QKX_FIELD(QKX_G_HANDOFF, "dm_target", struct dm_target, type),
	QKX_FIELD(QKX_G_HANDOFF, "dm_target", struct dm_target, begin),
	QKX_FIELD(QKX_G_HANDOFF, "dm_target", struct dm_target, len),
	QKX_FIELD(QKX_G_HANDOFF, "dm_target", struct dm_target, private),
	QKX_FIELD(QKX_G_HANDOFF, "target_type", struct target_type, name),
};
const size_t qkx_handoff_layout_n = ARRAY_SIZE(qkx_handoff_layout);

struct qkx_hfile {
	struct file *f;
	struct inode *inode;
	u8 desc[FSCRYPT_KEY_DESCRIPTOR_SIZE];
	const char *name;
};

struct qkx_syms {
	struct key *(*find_mk)(struct super_block *, const struct fscrypt_key_specifier *);
	struct key_type *ktype_fscrypt;
	struct mapped_device *(*dm_get_md)(dev_t);
	struct dm_table *(*dm_get_live_table)(struct mapped_device *, int *);
	void (*dm_put_live_table)(struct mapped_device *, int);
	unsigned int (*dm_num_targets)(struct dm_table *);
	struct dm_target *(*dm_get_target)(struct dm_table *, unsigned int);
	void (*dm_put)(struct mapped_device *);
};

struct qkx_part {
	struct block_device *bdev;	/* bdgrab'ed userdata partition */
	u64 start_sect, nr_sects;
	u64 blocks;			/* usable 4 KiB blocks */
	char uuid[40];
	bool iv_offset_is_start;
};

static struct qkx_syms syms;
static struct qkx_hfile files[QKX_HANDOFF_MAX_FILES];
static struct qkx_part part;
static struct super_block *data_sb;
static bool data_frozen;
static void *key_src;			/* staged at QKX_HANDOFF_KEYS_PA | QKX_WIPE */
static void *meta_pages[QKX_META_PAGES];	/* staged at QKX_HANDOFF_META_PA */
static u8 *meta_buf;
static char *manifest_buf;
static size_t manifest_len;
/* The volume: files[n_files] while vol_on. Buffers are allocated at staging. */
static bool vol_on;
static int vol_err;			/* why the volume was dropped (qkx_vol_drop) */
static u8 vol_nonce[16];
static u32 vol_pin_failures, vol_pin_threshold;
static u8 *vol_block;			/* one 4 KiB block, the first canary */
static u64 *ext_sort;			/* QKX_MAX_EXTENTS_ALL entries: pblk << 32 | index */
static void __iomem *map_wdt;		/* the preserved apps watchdog while mapping, or NULL */
static u64 map_last, map_worst;		/* ns: the last step of 1024 blocks, the slowest one of this file */
static u32 map_worst_at;		/* and its block */

bool qkx_handoff_enabled(void)
{
	return handoff != 0;
}

bool qkx_handoff_selftest_requested(void)
{
	return key_selftest;
}

static bool qkx_pkg_ok(const char *p)
{
	size_t n = p ? strlen(p) : 0;

	if (!n || n > 128 || !isalpha(p[0]))
		return false;
	for (; *p; p++)
		if (!isalnum(*p) && *p != '.' && *p != '_')
			return false;
	return true;
}

/* /data/app/~~<rand>/<pkg>-<rand>/{base.apk,split_*.apk}, nothing else. */
static bool qkx_apk_path_ok(const char *p)
{
	const char *a, *b, *name;
	size_t plen = strlen(apk_package), nlen;

	if (strlen(p) >= PATH_MAX || strncmp(p, "/data/app/~~", 12) || strstr(p, "/."))
		return false;
	a = p + 12;
	b = strchr(a, '/');
	if (!b || b == a)
		return false;
	b++;
	if (strncmp(b, apk_package, plen) || b[plen] != '-')
		return false;
	name = strchr(b, '/');
	if (!name || strchr(++name, '/'))
		return false;
	nlen = strlen(name);
	if (!strcmp(name, "base.apk"))
		return true;
	return nlen > 10 && nlen < 64 && !strncmp(name, "split_", 6) &&
		!strcmp(name + nlen - 4, ".apk");
}

/* File i of the handoff: the APKs first, then extra= (if given) as file n_apk,
 * then addon= (if given), then volume= (if given) as file n_files. */
enum qkx_kind { QKX_K_APK, QKX_K_EXTRA, QKX_K_ADDON, QKX_K_VOLUME };

static enum qkx_kind qkx_file_kind(unsigned int i)
{
	if (i < n_apk)
		return QKX_K_APK;
	if (extra && i == n_apk)
		return QKX_K_EXTRA;
	if (addon && i == n_apk + (extra ? 1 : 0))
		return QKX_K_ADDON;
	return QKX_K_VOLUME;
}

/* The kind of file i for the log's lines; [i] is its number in the metadata. */
static const char *qkx_file_word(unsigned int i)
{
	switch (qkx_file_kind(i)) {
	case QKX_K_APK:
		return "apk";
	case QKX_K_EXTRA:
		return "extra";
	case QKX_K_ADDON:
		return "addon";
	default:
		return "volume";
	}
}

static const char *qkx_file_path(unsigned int i)
{
	switch (qkx_file_kind(i)) {
	case QKX_K_APK:
		return apk[i];
	case QKX_K_EXTRA:
		return extra;
	case QKX_K_ADDON:
		return addon;
	default:
		return volume;
	}
}

static unsigned long long qkx_file_ino(unsigned int i)
{
	switch (qkx_file_kind(i)) {
	case QKX_K_APK:
		return apk_ino[i];
	case QKX_K_EXTRA:
		return extra_ino;
	case QKX_K_ADDON:
		return addon_ino;
	default:
		return volume_ino;
	}
}

static unsigned long long qkx_file_size(unsigned int i)
{
	switch (qkx_file_kind(i)) {
	case QKX_K_APK:
		return apk_size[i];
	case QKX_K_EXTRA:
		return extra_size;
	case QKX_K_ADDON:
		return addon_size;
	default:
		return volume_size;
	}
}

int qkx_handoff_check_params(bool execute)
{
	unsigned int i;
	bool any = n_apk || n_apk_ino || n_apk_size || apk_package || apk_manifest;
	bool any_extra = extra || extra_ino || extra_size;
	bool any_addon = addon || addon_ino || addon_size;
	bool any_vol = volume || volume_ino || volume_size || volume_nonce || volume_required;

	BUILD_BUG_ON(sizeof(struct qkx_key_entry_v1) != 88);
	BUILD_BUG_ON(sizeof(struct qkx_key_page_v1) != 216);
	BUILD_BUG_ON(sizeof(struct qkx_meta_v1) != 104);
	BUILD_BUG_ON(sizeof(struct qkx_meta_file_v1) != 88);
	BUILD_BUG_ON(sizeof(struct qkx_meta_extent_v1) != 12);
	BUILD_BUG_ON(sizeof(struct qkx_meta_volume_v1) != 32);
	BUILD_BUG_ON(sizeof(struct qkx_vol_canary_v1) != 52);
	/* The most fragmented files, the volume's trailer and the longest
	 * manifest fit the region; a file's blocks are counted in 32 bits. */
	BUILD_BUG_ON(sizeof(struct qkx_meta_v1) + QKX_HANDOFF_MAX_FILES *
		     (sizeof(struct qkx_meta_file_v1) +
		      QKX_FILE_MAX_EXTENTS * sizeof(struct qkx_meta_extent_v1)) +
		     sizeof(struct qkx_meta_volume_v1) + 7 + QKX_MANIFEST_MAX >
		     QKX_HANDOFF_META_SIZE);
	BUILD_BUG_ON(QKX_VOL_MAX_BYTES / QKX_FS_BLOCK > U32_MAX);
	BUILD_BUG_ON(QKX_HANDOFF_KEYS_SIZE != PAGE_SIZE);

	if (handoff > 1) {
		pr_err("quest_kexec: handoff=%u (metadata key / path B) is not implemented\n",
		       handoff);
		return -EOPNOTSUPP;
	}
	n_files = 0;
	if (!handoff && !key_selftest)
		return (any || any_extra || any_addon || any_vol || raw_read_ok) ? -EINVAL : 0;
	if (handoff && key_selftest)
		return -EINVAL;
	if (handoff && !execute)
		return -EINVAL;
	if (key_selftest && (execute || !raw_read_ok || n_apk != 1))
		return -EINVAL;
	if (!key_selftest && raw_read_ok)
		return -EINVAL;
	if (!n_apk || n_apk_ino != n_apk || n_apk_size != n_apk || !qkx_pkg_ok(apk_package))
		return -EINVAL;
	if (handoff && !apk_manifest)
		return -EINVAL;
	if (handoff_freeze_timeout_ms < 1000 || handoff_freeze_timeout_ms > 60000)
		return -EINVAL;
	for (i = 0; i < n_apk; i++) {
		if (!apk[i] || !qkx_apk_path_ok(apk[i]) || !apk_size[i] ||
		    !apk_ino[i] || apk_ino[i] >= (1ULL << 29) ||
		    DIV_ROUND_UP_ULL(apk_size[i], QKX_FS_BLOCK) > U32_MAX)
			return -EINVAL;
	}
	if (any_extra && (!handoff || !extra || strcmp(extra, QKX_EXTRA_PATH) ||
			  !extra_ino || extra_ino >= (1ULL << 29) ||
			  !extra_size || extra_size > QKX_EXTRA_MAX ||
			  n_apk >= QKX_HANDOFF_MAX_FILES))
		return -EINVAL;
	n_files = n_apk + (extra ? 1 : 0);
	if (any_addon && (!handoff || !addon || strcmp(addon, QKX_ADDON_PATH) ||
			  !addon_ino || addon_ino >= (1ULL << 29) ||
			  !addon_size || addon_size > QKX_ADDON_MAX ||
			  n_files >= QKX_HANDOFF_MAX_FILES))
		return -EINVAL;
	n_files += addon ? 1 : 0;
	vol_on = false;
	if (any_vol) {
		if (volume_size < QKX_VOL_MIN_BYTES || volume_size > QKX_VOL_MAX_BYTES ||
		    volume_size % QKX_VOL_GROUP_BYTES) {
			pr_err("quest_kexec: handoff: volume_size=%llu: a volume is %llu to %llu bytes in steps of %llu\n",
			       volume_size, QKX_VOL_MIN_BYTES, QKX_VOL_MAX_BYTES,
			       QKX_VOL_GROUP_BYTES);
			return -EINVAL;
		}
		if (!handoff || !volume || strcmp(volume, QKX_VOLUME_PATH) ||
		    !volume_ino || volume_ino >= (1ULL << 29) ||
		    n_files >= QKX_HANDOFF_MAX_FILES ||
		    !volume_nonce || strlen(volume_nonce) != 32 ||
		    hex2bin(vol_nonce, volume_nonce, sizeof(vol_nonce)))
			return -EINVAL;
		vol_on = true;
	}
	return 0;
}

/* Drop the volume (any volume check failed): the jump goes on without it, or
 * with volume_required=1 the caller refuses the jump with vol_err. The app
 * shows the "volume refused" line's text. */
static void qkx_vol_drop(const char *why, int err)
{
	struct qkx_hfile *h = &files[n_files];

	if (volume_required)
		pr_emerg("quest_kexec: volume refused: %s (%d)\n", why, err);
	else
		pr_emerg("quest_kexec: handoff: volume dropped: %s (%d); the jump goes on without it\n",
			 why, err);
	vol_on = false;
	vol_err = err ? err : -EINVAL;
	if (h->f)
		filp_close(h->f, NULL);
	h->f = NULL;
	h->inode = NULL;
}

/* Staging time (normal process context, before any freeze): allocate and
 * enqueue every page the handoff will need, so nothing allocates after /data
 * is frozen (reclaim could otherwise try to write back to the frozen fs). */
static int qkx_ro_precheck(unsigned int i);

int qkx_handoff_stage(void)
{
	struct file *mf;
	loff_t pos = 0, sz;
	unsigned int i;
	int ret;

	if (!handoff)
		return 0;
	for (i = n_apk; i < n_files; i++) {
		ret = qkx_ro_precheck(i);
		if (ret)
			return ret;
	}
	mf = qkx_open(apk_manifest);
	if (IS_ERR(mf))
		return PTR_ERR(mf);
	sz = i_size_read(file_inode(mf));
	ret = -EINVAL;
	if (sz <= 0 || sz > QKX_MANIFEST_MAX)
		goto out;
	ret = -ENOMEM;
	manifest_buf = kzalloc(sz, GFP_KERNEL);
	if (!manifest_buf)
		goto out;
	ret = qkx_read(mf, manifest_buf, sz, &pos);
	if (ret)
		goto out;
	manifest_len = sz;
	ret = -ENOMEM;
	meta_buf = vzalloc(QKX_HANDOFF_META_SIZE);
	if (!meta_buf)
		goto out;
	if (vol_on) {
		vol_block = kzalloc(QKX_FS_BLOCK, GFP_KERNEL);
		ext_sort = vmalloc(array_size(QKX_MAX_EXTENTS_ALL, sizeof(*ext_sort)));
		if (!vol_block || !ext_sort)
			goto out;
	}
	key_src = qkx_page();
	if (!key_src)
		goto out;
	ret = qkx_add(key_src, QKX_HANDOFF_KEYS_PA | QKX_WIPE);
	if (ret)
		goto out;
	for (i = 0; i < QKX_META_PAGES; i++) {
		ret = -ENOMEM;
		meta_pages[i] = qkx_page();
		if (!meta_pages[i])
			goto out;
		ret = qkx_add(meta_pages[i], QKX_HANDOFF_META_PA + (u64)i * PAGE_SIZE);
		if (ret)
			goto out;
	}
	pr_info("quest_kexec: handoff staged: %u file(s), manifest %zu bytes, key page + %lu meta pages\n",
		n_files, manifest_len, QKX_META_PAGES);
	ret = 0;
out:
	filp_close(mf, NULL);
	return ret;
}

static int qkx_resolve_syms(void)
{
	syms.find_mk = (void *)qkx_lookup("fscrypt_find_master_key");
	syms.ktype_fscrypt = (void *)qkx_lookup("key_type_fscrypt");
	syms.dm_get_md = (void *)qkx_lookup("dm_get_md");
	syms.dm_get_live_table = (void *)qkx_lookup("dm_get_live_table");
	syms.dm_put_live_table = (void *)qkx_lookup("dm_put_live_table");
	syms.dm_num_targets = (void *)qkx_lookup("dm_table_get_num_targets");
	syms.dm_get_target = (void *)qkx_lookup("dm_table_get_target");
	syms.dm_put = (void *)qkx_lookup("dm_put");
	if (!syms.find_mk || !syms.ktype_fscrypt || !syms.dm_get_md ||
	    !syms.dm_get_live_table || !syms.dm_put_live_table ||
	    !syms.dm_num_targets || !syms.dm_get_target || !syms.dm_put)
		return -ENOENT;
	return 0;
}

static int qkx_get_v1_context(struct inode *inode, struct fscrypt_context_v1 *ctx)
{
	int n;

	if (!IS_ENCRYPTED(inode) || !inode->i_sb->s_cop || !inode->i_sb->s_cop->get_context)
		return -ENODATA;
	/* A v2 context is longer than a v1 one: get_context() then says
	 * -ERANGE and copies nothing. */
	memset(ctx, 0, sizeof(*ctx));
	n = inode->i_sb->s_cop->get_context(inode, ctx, sizeof(*ctx));
	if (n != sizeof(*ctx) || ctx->version != FSCRYPT_CONTEXT_V1) {
		pr_emerg("quest_kexec: handoff: inode %lu: fscrypt context of %d bytes (or an error), version %u; expected %zu and %u\n",
			 inode->i_ino, n, ctx->version, sizeof(*ctx), FSCRYPT_CONTEXT_V1);
		return -EPROTO;
	}
	return 0;
}

/* Inline data or compression, as FS_IOC_GETFLAGS reports them to userspace
 * (f2fs: FS_INLINE_DATA_FL, FS_COMPR_FL). This uses the filesystem's public
 * ioctl instead of f2fs's private inode flags. Any error counts as "yes". */
static bool qkx_inline_or_compressed(struct file *f)
{
	mm_segment_t fs;
	int flags = 0;
	long ret;

	if (!f->f_op || !f->f_op->unlocked_ioctl)
		return true;
	fs = get_fs();
	set_fs(KERNEL_DS);
	ret = f->f_op->unlocked_ioctl(f, FS_IOC_GETFLAGS, (unsigned long)&flags);
	set_fs(fs);
	return ret || (flags & (FS_INLINE_DATA_FL | FS_COMPR_FL));
}

static bool qkx_v1_policy_ok(u8 version, u8 contents, u8 filenames, u8 flags)
{
	return version == FSCRYPT_POLICY_V1 &&
		contents == FSCRYPT_MODE_PRIVATE &&
		filenames == FSCRYPT_MODE_AES_256_CTS &&
		!(flags & ~FSCRYPT_POLICY_FLAGS_PAD_MASK);
}

/* L1-L3 for one file. Non-secret only. */
static int qkx_open_check(unsigned int i, struct qkx_hfile *h,
			  const struct fscrypt_context_v1 *dir_ctx)
{
	struct fscrypt_context_v1 ctx;
	struct fscrypt_info *ci;
	struct inode *inode;
	int ret;

	h->f = filp_open(qkx_file_path(i), O_RDONLY | O_NOFOLLOW | O_LARGEFILE, 0);
	if (IS_ERR(h->f)) {
		ret = PTR_ERR(h->f);
		h->f = NULL;
		pr_emerg("quest_kexec: handoff: %s[%u] open failed %d\n", qkx_file_word(i), i, ret);
		return ret;
	}
	inode = h->inode = file_inode(h->f);
	h->name = strrchr(qkx_file_path(i), '/') + 1;
	/* L3: file identity and shape. fs-verity is allowed: its Merkle tree
	 * lives past i_size, outside the blocks mapped here, and the data
	 * blocks themselves carry only the FBE layer. */
	if (!S_ISREG(inode->i_mode) || strcmp(inode->i_sb->s_type->name, "f2fs") ||
	    inode->i_blkbits != 12 ||
	    inode->i_ino != qkx_file_ino(i) || i_size_read(inode) != qkx_file_size(i) ||
	    qkx_inline_or_compressed(h->f)) {
		pr_emerg("quest_kexec: handoff: %s[%u] file check failed (ino match=%d size match=%d)\n",
			 qkx_file_word(i), i, inode->i_ino == qkx_file_ino(i), i_size_read(inode) == qkx_file_size(i));
		return -EINVAL;
	}
	/* L2: on-disk context and in-core policy must agree and be v1/127/4. */
	ret = qkx_get_v1_context(inode, &ctx);
	if (ret) {
		pr_emerg("quest_kexec: handoff: %s[%u] has no v1 fscrypt context (%d)\n",
			 qkx_file_word(i), i, ret);
		return ret;
	}
	ci = READ_ONCE(inode->i_crypt_info);
	/* ci->ci_inode == inode: a layout invariant of struct fscrypt_info. */
	if (!ci || ci->ci_inode != inode ||
	    !ci->ci_inlinecrypt || ci->ci_policy.version != FSCRYPT_POLICY_V1 ||
	    !qkx_v1_policy_ok(ci->ci_policy.v1.version,
			      ci->ci_policy.v1.contents_encryption_mode,
			      ci->ci_policy.v1.filenames_encryption_mode,
			      ci->ci_policy.v1.flags) ||
	    ctx.contents_encryption_mode != ci->ci_policy.v1.contents_encryption_mode ||
	    ctx.filenames_encryption_mode != ci->ci_policy.v1.filenames_encryption_mode ||
	    ctx.flags != ci->ci_policy.v1.flags ||
	    memcmp(ctx.master_key_descriptor, ci->ci_policy.v1.master_key_descriptor,
		   FSCRYPT_KEY_DESCRIPTOR_SIZE) ||
	    memcmp(ctx.master_key_descriptor, dir_ctx->master_key_descriptor,
		   FSCRYPT_KEY_DESCRIPTOR_SIZE)) {
		pr_emerg("quest_kexec: handoff: %s[%u] policy check failed (ci=%d inline=%d contents=%u filenames=%u flags=%#x; expected 1 1 %u %u, padding flags only, /data/app's key)\n",
			 qkx_file_word(i), i, !!ci, ci ? ci->ci_inlinecrypt : 0,
			 ctx.contents_encryption_mode, ctx.filenames_encryption_mode, ctx.flags,
			 FSCRYPT_MODE_PRIVATE, FSCRYPT_MODE_AES_256_CTS);
		return -EINVAL;
	}
	memcpy(h->desc, ctx.master_key_descriptor, sizeof(h->desc));
	pr_emerg("quest_kexec: handoff: %s[%u] ino=%lu policy ok (verity=%d)\n",
		 qkx_file_word(i), i, inode->i_ino, !!IS_VERITY(inode));
	return 0;
}

/* Staging time, before anything is frozen: extra= and addon= (file i) must
 * already have the shape and policy qkx_open_check() requires at the jump
 * (regular f2fs file, 4 KiB blocks, not inline or compressed, this inode and
 * size, a v1 context with the same descriptor as /data/app). Non-secret fields
 * only; the file is closed again. A refusal here fails the insmod with nothing
 * frozen. The file is opened as qkx_open_check() opens it: its path is one of
 * the fixed paths qkx_handoff_check_params() accepts, and the add-on image
 * lives outside /data/local/tmp, so qkx_open() (the boot files' opener, which
 * accepts only /data/local/tmp) would refuse it. */
static int qkx_ro_precheck(unsigned int i)
{
	const char *what = qkx_file_kind(i) == QKX_K_ADDON ? "addon" : "extra";
	unsigned long long want_ino = qkx_file_ino(i), want_size = qkx_file_size(i);
	struct fscrypt_context_v1 dir_ctx, ctx;
	struct inode *inode;
	struct file *f;
	int ret;

	f = filp_open("/data/app", O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
	if (IS_ERR(f))
		return PTR_ERR(f);
	ret = qkx_get_v1_context(file_inode(f), &dir_ctx);
	filp_close(f, NULL);
	if (ret)
		return ret;
	f = filp_open(qkx_file_path(i), O_RDONLY | O_NOFOLLOW | O_LARGEFILE, 0);
	if (IS_ERR(f)) {
		pr_err("quest_kexec: handoff: %s open failed %ld\n", what, PTR_ERR(f));
		return PTR_ERR(f);
	}
	inode = file_inode(f);
	ret = -EINVAL;
	if (!S_ISREG(inode->i_mode) || strcmp(inode->i_sb->s_type->name, "f2fs") ||
	    inode->i_blkbits != 12 ||
	    inode->i_ino != want_ino || i_size_read(inode) != want_size ||
	    qkx_inline_or_compressed(f)) {
		pr_err("quest_kexec: handoff: %s file check failed (ino match=%d size match=%d)\n",
		       what, inode->i_ino == want_ino, i_size_read(inode) == want_size);
		goto out;
	}
	ret = qkx_get_v1_context(inode, &ctx);
	if (ret) {
		pr_err("quest_kexec: handoff: %s has no v1 fscrypt context (%d)\n", what, ret);
		goto out;
	}
	if (!qkx_v1_policy_ok(FSCRYPT_POLICY_V1, ctx.contents_encryption_mode,
			      ctx.filenames_encryption_mode, ctx.flags) ||
	    memcmp(ctx.master_key_descriptor, dir_ctx.master_key_descriptor,
		   FSCRYPT_KEY_DESCRIPTOR_SIZE)) {
		pr_err("quest_kexec: handoff: %s policy differs from /data/app (contents=%u filenames=%u flags=%#x)\n",
		       what, ctx.contents_encryption_mode, ctx.filenames_encryption_mode, ctx.flags);
		ret = -EINVAL;
		goto out;
	}
	pr_info("quest_kexec: handoff: %s ino=%lu size=%lld precheck ok (file %u)\n",
		what, inode->i_ino, i_size_read(inode), i);
	ret = 0;
out:
	filp_close(f, NULL);
	return ret;
}

/* Resolve the userdata partition beneath the /data dm-default-key device. */
static int qkx_resolve_partition(struct super_block *sb)
{
	struct mapped_device *md;
	struct dm_table *t;
	struct dm_target *ti;
	struct qkx_default_key_c *dkc;
	struct block_device *pb;
	int srcu, ret = -EINVAL;

	md = syms.dm_get_md(sb->s_bdev->bd_dev);
	if (!md) {
		pr_emerg("quest_kexec: handoff: /data is not a device-mapper device\n");
		return -ENODEV;
	}
	t = syms.dm_get_live_table(md, &srcu);
	if (!t || syms.dm_num_targets(t) != 1) {
		pr_emerg("quest_kexec: handoff: /data's table has %u targets, expected 1\n",
			 t ? syms.dm_num_targets(t) : 0);
		goto out;
	}
	ti = syms.dm_get_target(t, 0);
	if (!ti || !ti->type || !ti->type->name || strcmp(ti->type->name, "default-key") ||
	    ti->begin != 0 || ti->len != get_capacity(sb->s_bdev->bd_disk)) {
		pr_emerg("quest_kexec: handoff: /data's target is '%s' at %llu, %llu sectors; expected 'default-key' at 0, %llu\n",
			 ti && ti->type && ti->type->name ? ti->type->name : "?",
			 ti ? (u64)ti->begin : 0, ti ? (u64)ti->len : 0,
			 (u64)get_capacity(sb->s_bdev->bd_disk));
		goto out;
	}
	dkc = ti->private;
	if (!dkc || !dkc->dev || !dkc->dev->bdev || dkc->start != 0 ||
	    dkc->sector_size != 4096 || !dkc->cipher_string ||
	    strcmp(dkc->cipher_string, "aes-xts-plain64")) {
		pr_emerg("quest_kexec: handoff: /data's default-key target: start %llu, %u-byte sectors, cipher '%s'; expected 0, 4096, 'aes-xts-plain64'\n",
			 dkc ? (u64)dkc->start : 0, dkc ? dkc->sector_size : 0,
			 dkc && dkc->cipher_string ? dkc->cipher_string : "?");
		goto out;
	}
	pb = dkc->dev->bdev;
	if (!pb->bd_part || pb == pb->bd_contains || !pb->bd_part->info ||
	    !pb->bd_part->info->uuid[0])
		goto out;
	part.start_sect = pb->bd_part->start_sect;
	part.nr_sects = part_nr_sects_read(pb->bd_part);
	if (ti->len > part.nr_sects)
		goto out;
	part.blocks = ti->len >> 3;
	if (part.blocks > U32_MAX)
		goto out;
	strscpy(part.uuid, pb->bd_part->info->uuid, sizeof(part.uuid));
	part.iv_offset_is_start = dkc->iv_offset == part.start_sect;
	part.bdev = bdgrab(pb);
	ret = 0;
	pr_emerg("quest_kexec: handoff: userdata partition start=%llu sectors=%llu dm-len=%llu iv_offset==start:%d\n",
		 part.start_sect, part.nr_sects, (u64)ti->len, part.iv_offset_is_start);
out:
	if (ret)
		pr_emerg("quest_kexec: handoff: /data dm-default-key geometry check failed\n");
	syms.dm_put_live_table(md, srcu);
	syms.dm_put(md);
	return ret;
}

static void qkx_swap_words(u8 *dst, const u8 *src)
{
	unsigned int i;

	for (i = 0; i < 64; i += 4)
		put_unaligned_be32(get_unaligned_le32(src + i), dst + i);
}

/* L4: copy the master key for h (raw and/or XTS order) and cross-check it
 * against the blk-crypto key of the open inode. Either out pointer may be NULL. */
static int qkx_get_key(struct qkx_hfile *h, u8 *xts_out, u8 *raw_out)
{
	struct fscrypt_key_specifier spec = { .type = FSCRYPT_KEY_SPEC_TYPE_DESCRIPTOR };
	struct fscrypt_info *ci = READ_ONCE(h->inode->i_crypt_info);
	struct blk_crypto_key *bk;
	struct fscrypt_master_key *mk;
	struct key *key;
	u8 swapped[64];
	int ret = -EINVAL;

	memcpy(spec.u.descriptor, h->desc, FSCRYPT_KEY_DESCRIPTOR_SIZE);
	key = syms.find_mk(h->inode->i_sb, &spec);
	if (IS_ERR_OR_NULL(key)) {
		pr_emerg("quest_kexec: handoff: master key not found (%ld)\n",
			 key ? PTR_ERR(key) : 0L);
		return -ENOKEY;
	}
	if (key->type != syms.ktype_fscrypt || (ci && ci->ci_master_key && ci->ci_master_key != key)) {
		pr_emerg("quest_kexec: handoff: master key type/identity mismatch\n");
		key_put(key);
		return -EINVAL;
	}
	down_read(&key->sem);
	mk = key->payload.data[0];
	if (!mk)
		goto unlock_key;
	down_read(&mk->mk_secret_sem);
	if (mk->mk_spec.type != FSCRYPT_KEY_SPEC_TYPE_DESCRIPTOR ||
	    memcmp(mk->mk_spec.u.descriptor, h->desc, FSCRYPT_KEY_DESCRIPTOR_SIZE) ||
	    !is_master_key_secret_present(&mk->mk_secret) ||
	    mk->mk_secret.size != 64 || mk->mk_secret.is_hw_wrapped) {
		pr_emerg("quest_kexec: handoff: master key self-check failed (size=%u wrapped=%d)\n",
			 mk->mk_secret.size, mk->mk_secret.is_hw_wrapped);
		goto unlock_mk;
	}
	qkx_swap_words(swapped, mk->mk_secret.raw);
	if (raw_out)
		memcpy(raw_out, mk->mk_secret.raw, 64);
	ret = 0;
unlock_mk:
	up_read(&mk->mk_secret_sem);
unlock_key:
	up_read(&key->sem);
	key_put(key);
	if (ret)
		goto out;
	/* The key Android programs for this inode must be our XTS-order key. */
	bk = ci && ci->ci_key.blk_key ?
		&((struct qkx_fscrypt_blk_crypto_key *)ci->ci_key.blk_key)->base : NULL;
	if (!bk || bk->crypto_mode != BLK_ENCRYPTION_MODE_AES_256_XTS ||
	    bk->data_unit_size != QKX_FS_BLOCK || bk->size != 64 || bk->is_hw_wrapped ||
	    crypto_memneq(bk->raw, swapped, 64)) {
		pr_emerg("quest_kexec: handoff: blk-crypto key cross-check: no-match\n");
		ret = -EINVAL;
		goto out;
	}
	pr_emerg("quest_kexec: handoff: master key found; blk-crypto cross-check: match\n");
	if (xts_out)
		memcpy(xts_out, swapped, 64);
out:
	memzero_explicit(swapped, sizeof(swapped));
	return ret;
}

static int qkx_open_all(unsigned int count)
{
	struct fscrypt_context_v1 dir_ctx;
	struct file *dir;
	struct path dp;
	unsigned int i;
	int ret;

	ret = qkx_resolve_syms();
	if (ret)
		return ret;
	dir = filp_open("/data/app", O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
	if (IS_ERR(dir))
		return PTR_ERR(dir);
	ret = qkx_get_v1_context(file_inode(dir), &dir_ctx);
	filp_close(dir, NULL);
	if (ret || !qkx_v1_policy_ok(FSCRYPT_POLICY_V1, dir_ctx.contents_encryption_mode,
				     dir_ctx.filenames_encryption_mode, dir_ctx.flags)) {
		pr_emerg("quest_kexec: handoff: /data/app policy unexpected (%d)\n", ret);
		return ret ? ret : -EINVAL;
	}
	for (i = 0; i < count; i++) {
		ret = qkx_open_check(i, &files[i], &dir_ctx);
		if (ret)
			return ret;
		if (i && files[i].inode->i_sb != files[0].inode->i_sb)
			return -EXDEV;
	}
	data_sb = files[0].inode->i_sb;
	/* The superblock must be the one mounted at /data. */
	ret = kern_path("/data", 0, &dp);
	if (ret)
		return ret;
	if (dp.mnt->mnt_sb != data_sb || dp.dentry != dp.mnt->mnt_root)
		ret = -EXDEV;
	path_put(&dp);
	if (ret)
		return ret;
	/* sbi->sb == sb: a layout invariant of struct f2fs_sb_info. */
	if (!F2FS_SB(data_sb) || F2FS_SB(data_sb)->sb != data_sb) {
		pr_emerg("quest_kexec: handoff: /data f2fs_sb_info layout check failed\n");
		return -EPROTO;
	}
	if (is_sbi_flag_set(F2FS_SB(data_sb), SBI_CP_DISABLED)) {
		pr_emerg("quest_kexec: handoff: f2fs checkpointing disabled on /data; refusing\n");
		return -EBUSY;
	}
	/* bmap() block numbers are only partition-relative on one device. */
	if (f2fs_is_multi_device(F2FS_SB(data_sb))) {
		pr_emerg("quest_kexec: handoff: multi-device f2fs on /data; refusing\n");
		return -EOPNOTSUPP;
	}
	return qkx_resolve_partition(data_sb);
}

static bool qkx_mapping_busy(struct inode *inode)
{
	return mapping_tagged(inode->i_mapping, PAGECACHE_TAG_DIRTY) ||
		mapping_tagged(inode->i_mapping, PAGECACHE_TAG_WRITEBACK);
}

static int qkx_bmap(struct inode *inode, u32 lblk, u32 *pblk)
{
	sector_t p = bmap(inode, lblk);

	if (!p || p >= part.blocks)
		return -ERANGE;
	*pblk = p;
	return 0;
}

/*
 * After every block mapped (n: how many of this pass). Userspace is frozen
 * here and Android's own petting of the watchdog may stall, so a large file's
 * map could outlast its 12 s: pet it, but only as the map moves on, so that a
 * map that hangs still ends in the watchdog's reset.
 */
static void qkx_map_step(u32 n)
{
	u64 now;

	if (n & 1023)
		return;
	now = ktime_get_ns();
	if (now - map_last > map_worst) {
		map_worst = now - map_last;
		map_worst_at = n;
	}
	map_last = now;
	if (map_wdt && !(n & (QKX_PET_BLOCKS - 1)))
		writel_relaxed(1, map_wdt + QKX_WDT_RST);
	cond_resched();
}

/* L6: map one file into out[], coalescing runs; then map again and compare. */
static int qkx_map_file(struct qkx_hfile *h, struct qkx_meta_extent_v1 *ext,
			size_t max_ext, u32 *n_ext)
{
	u32 nblk = DIV_ROUND_UP_ULL(i_size_read(h->inode), QKX_FS_BLOCK);
	u32 lblk, pblk, n = 0, e, off;
	int ret, cpu = task_cpu(current);
	u64 t0 = ktime_get_ns(), t1;

	if (qkx_mapping_busy(h->inode))
		return -EBUSY;
	map_last = t0;
	map_worst = 0;
	map_worst_at = 0;
	for (lblk = 0; lblk < nblk; lblk++) {
		ret = qkx_bmap(h->inode, lblk, &pblk);
		if (ret)
			return ret;
		if (n && le32_to_cpu(ext[n - 1].pblk) + le32_to_cpu(ext[n - 1].len) == pblk &&
		    le32_to_cpu(ext[n - 1].lblk) + le32_to_cpu(ext[n - 1].len) == lblk) {
			le32_add_cpu(&ext[n - 1].len, 1);
		} else {
			if (n == max_ext) {
				pr_emerg("quest_kexec: handoff: %s: more than %zu extents (%u of %u blocks mapped)\n",
					 h->name, max_ext, lblk, nblk);
				return -E2BIG;
			}
			ext[n].lblk = cpu_to_le32(lblk);
			ext[n].pblk = cpu_to_le32(pblk);
			ext[n].len = cpu_to_le32(1);
			n++;
		}
		qkx_map_step(lblk);
	}
	t1 = ktime_get_ns();
	/* Second pass: the map must be stable. */
	for (e = 0; e < n; e++) {
		for (off = 0; off < le32_to_cpu(ext[e].len); off++) {
			ret = qkx_bmap(h->inode, le32_to_cpu(ext[e].lblk) + off, &pblk);
			if (ret || pblk != le32_to_cpu(ext[e].pblk) + off)
				return -ESTALE;
			qkx_map_step(le32_to_cpu(ext[e].lblk) + off);
		}
	}
	if (qkx_mapping_busy(h->inode))
		return -EBUSY;
	/* A slow first pass alone is the disk (f2fs reads its node blocks), two
	 * slow ones are the CPU, a high maximum is one stall. */
	pr_emerg("quest_kexec: handoff: %s: %u blocks mapped in %llu + %llu us, slowest 1024 %llu us at %u, CPU %d to %d\n",
		 h->name, nblk, (t1 - t0) / 1000, (ktime_get_ns() - t1) / 1000,
		 map_worst / 1000, map_worst_at, cpu, task_cpu(current));
	*n_ext = n;
	return 0;
}

struct qkx_freeze_ctx {
	struct super_block *sb;
	int ret;
	struct completion done;
};
static struct qkx_freeze_ctx freeze_ctx;

static int qkx_freeze_fn(void *arg)
{
	struct qkx_freeze_ctx *c = arg;

	c->ret = freeze_super(c->sb);
	complete(&c->done);
	return 0;
}

/* L5: freeze /data in a helper thread with a bound. An incomplete freeze
 * cannot be cancelled, so expiry is a controlled panic (reboot to Android). */
static int qkx_freeze_data(void)
{
	struct task_struct *t;

	freeze_ctx.sb = data_sb;
	freeze_ctx.ret = -EINTR;
	init_completion(&freeze_ctx.done);
	t = kthread_run(qkx_freeze_fn, &freeze_ctx, "qkx_freeze_data");
	if (IS_ERR(t))
		return PTR_ERR(t);
	if (!wait_for_completion_timeout(&freeze_ctx.done,
					 msecs_to_jiffies(handoff_freeze_timeout_ms)))
		panic("quest_kexec: handoff: freeze_super(/data) did not complete in %u ms",
		      handoff_freeze_timeout_ms);
	pr_emerg("quest_kexec: handoff: freeze_super(/data) returned %d\n", freeze_ctx.ret);
	if (freeze_ctx.ret)
		return freeze_ctx.ret;
	data_frozen = true;
	return 0;
}

static u32 qkx_crc32c(const void *p, size_t len)
{
	return ~__crc32c_le(~0U, p, len);
}

/* The volume's shape and f2fs state, non-secret fields only. Called before the
 * freeze and again after it (sb: /data's superblock). */
static int qkx_vol_inode_check(struct inode *inode, struct super_block *sb)
{
	struct f2fs_sb_info *sbi = F2FS_I_SB(inode);
	u64 thr = sbi->gc_pin_file_threshold;
	u32 fails = F2FS_I(inode)->i_gc_failures[GC_FAILURE_PIN];

	if (inode->i_sb != sb || i_size_read(inode) != volume_size)
		return -EINVAL;
	if (!is_inode_flag_set(inode, FI_PIN_FILE)) {
		pr_emerg("quest_kexec: handoff: volume is not pinned\n");
		return -EINVAL;
	}
	if (is_inode_flag_set(inode, FI_ATOMIC_FILE))
		return -EINVAL;
	/* f2fs clears the pin silently once the count passes the threshold;
	 * stay below an eighth of it. Pinning again keeps the count: the
	 * app's check unpins and pins again to reset it. */
	if (!thr || thr > U32_MAX || (u64)fails * 8 >= thr) {
		pr_emerg("quest_kexec: handoff: volume pin GC failures %u of threshold %llu\n",
			 fails, thr);
		return -EBUSY;
	}
	if (is_sbi_flag_set(sbi, SBI_CP_DISABLED))
		return -EBUSY;
	if (atomic_read(&inode->i_writecount) > 0) {
		pr_emerg("quest_kexec: handoff: volume is open for writing\n");
		return -ETXTBSY;
	}
	vol_pin_failures = fails;
	vol_pin_threshold = thr;
	return 0;
}

/* A canary block as the app wrote it (plaintext): qkx_handoff.h. */
static bool qkx_vol_canary_ok(u8 *blk, u32 which, u64 group, u64 n_groups)
{
	struct qkx_vol_canary_v1 *c = (void *)blk;
	u32 crc = le32_to_cpu(c->crc32c);
	bool ok;

	c->crc32c = 0;
	ok = crc == qkx_crc32c(blk, QKX_FS_BLOCK);
	c->crc32c = cpu_to_le32(crc);
	return ok && !memcmp(c->magic, QKX_VOL_CANARY_MAGIC, sizeof(c->magic)) &&
		le32_to_cpu(c->version) == QKX_VOL_CANARY_VERSION &&
		le32_to_cpu(c->which) == which && le64_to_cpu(c->group) == group &&
		le64_to_cpu(c->n_groups) == n_groups &&
		!memcmp(c->nonce, vol_nonce, sizeof(vol_nonce)) &&
		!memchr_inv(blk + sizeof(*c), 0, QKX_FS_BLOCK - sizeof(*c));
}

/* Open and check the volume as file n_files: L2, L3 (its key descriptor is
 * /data/app's), its f2fs state on sb (NULL: whichever /data/app is on), and
 * its first canary read through the VFS. NULL, or what failed with *err. */
static const char *qkx_vol_check(struct super_block *sb, int *err)
{
	struct fscrypt_context_v1 dir_ctx;
	struct qkx_hfile *h = &files[n_files];
	struct file *dir;
	loff_t pos = 0;

	dir = filp_open("/data/app", O_RDONLY | O_DIRECTORY | O_NOFOLLOW, 0);
	if (IS_ERR(dir)) {
		*err = PTR_ERR(dir);
		return "/data/app";
	}
	if (!sb)
		sb = file_inode(dir)->i_sb;
	*err = qkx_get_v1_context(file_inode(dir), &dir_ctx);
	filp_close(dir, NULL);
	if (*err)
		return "/data/app policy";
	*err = qkx_open_check(n_files, h, &dir_ctx);
	if (*err)
		return "file or policy check";
	*err = qkx_vol_inode_check(h->inode, sb);
	if (*err)
		return "f2fs state";
	*err = qkx_read(h->f, vol_block, QKX_FS_BLOCK, &pos);
	if (*err)
		return "first canary read";
	if (!qkx_vol_canary_ok(vol_block, 0, 0, volume_size / QKX_VOL_GROUP_BYTES))
		*err = -EBADMSG;
	memset(vol_block, 0, QKX_FS_BLOCK);
	return *err ? "first canary" : NULL;
}

/* volume_required=1 in the self-check mode, with Android still running and its
 * display on: the volume's checks that need no freeze. Reads only; the file is
 * closed again and nothing is kept. 0, or why the launch would be refused. */
int qkx_handoff_volume_precheck(void)
{
	const char *why;
	int ret = 0;

	if (!volume_required || !vol_on)
		return 0;	/* qkx_handoff_check_params() refused volume_required without a volume */
	vol_block = kzalloc(QKX_FS_BLOCK, GFP_KERNEL);
	if (!vol_block)
		return -ENOMEM;
	why = qkx_vol_check(NULL, &ret);
	if (why)
		qkx_vol_drop(why, ret);
	if (files[n_files].f)
		filp_close(files[n_files].f, NULL);
	files[n_files].f = NULL;
	files[n_files].inode = NULL;
	kfree(vol_block);
	vol_block = NULL;
	return why ? vol_err : 0;
}

/* The self-check mode (selfcheck_only=1), with Android still running: the
 * jump's checks of /data, its key and the files to hand over that need no
 * freeze (qkx_open_all, the blk-crypto cross-check; what key_selftest=1 does
 * before its raw read). A headset whose /data is set up another way is refused
 * here, not after the display went off and userspace was frozen. Reads only; no
 * key byte is kept and every file is closed again. */
int qkx_handoff_precheck(void)
{
	unsigned int i;
	int ret = qkx_open_all(n_files);

	for (i = 0; !ret && i < n_files; i++)
		ret = memcmp(files[i].desc, files[0].desc, sizeof(files[0].desc)) ? -EINVAL :
			qkx_get_key(&files[i], NULL, NULL);
	if (ret)
		qkx_refuse("/data, its key or the files to hand over are not as this loader expects (%d; the handoff lines above say why)",
			   ret);
	qkx_handoff_abort();
	return ret;
}

/* Before the freeze: qkx_vol_check(), the same descriptor as the APK's and the
 * blk-crypto cross-check. Failure drops the volume. */
static void qkx_vol_open(void)
{
	struct qkx_hfile *h = &files[n_files];
	const char *why;
	int ret = 0;

	if (!vol_on)
		return;
	why = qkx_vol_check(data_sb, &ret);
	if (why)
		return qkx_vol_drop(why, ret);
	if (memcmp(h->desc, files[0].desc, sizeof(h->desc)))
		return qkx_vol_drop("key descriptor differs", -EINVAL);
	ret = qkx_get_key(h, NULL, NULL);
	if (ret)
		return qkx_vol_drop("blk-crypto cross-check", ret);
	pr_emerg("quest_kexec: handoff: volume ino=%lu size=%llu pinned (gc failures %u/%u), first canary ok\n",
		 h->inode->i_ino, volume_size, vol_pin_failures, vol_pin_threshold);
}

static int qkx_u64_cmp(const void *a, const void *b)
{
	u64 x = *(const u64 *)a, y = *(const u64 *)b;

	return x < y ? -1 : x > y;
}

/* Every extent of every record in meta_buf (from hdr to end) is disjoint
 * from every other: sort (pblk << 32 | len) and compare neighbours. */
static int qkx_extents_disjoint(size_t end)
{
	size_t pos = sizeof(struct qkx_meta_v1), n = 0, i;
	unsigned int f;

	for (f = 0; f < n_files + (vol_on ? 1 : 0); f++) {
		const struct qkx_meta_file_v1 *fr = (void *)(meta_buf + pos);
		const struct qkx_meta_extent_v1 *e = (void *)(fr + 1);
		u32 j, n_ext = le32_to_cpu(fr->n_ext);

		for (j = 0; j < n_ext; j++) {
			if (n == QKX_MAX_EXTENTS_ALL)
				return -E2BIG;
			ext_sort[n++] = (u64)le32_to_cpu(e[j].pblk) << 32 | le32_to_cpu(e[j].len);
		}
		pos += sizeof(*fr) + (size_t)n_ext * sizeof(*e);
		if (le16_to_cpu(fr->flags) & QKX_FILE_F_RW)
			pos += sizeof(struct qkx_meta_volume_v1);
		if (pos > end)
			return -EINVAL;
	}
	sort(ext_sort, n, sizeof(*ext_sort), qkx_u64_cmp, NULL);
	for (i = 1; i < n; i++)
		if ((ext_sort[i - 1] >> 32) + (u32)ext_sort[i - 1] > (ext_sort[i] >> 32))
			return -EEXIST;
	return 0;
}

/* After the freeze: map the volume as the last record at meta_buf + pos and
 * check it. Returns the new end, or pos unchanged (and the volume dropped). */
static size_t qkx_vol_map(size_t pos)
{
	struct qkx_hfile *h = &files[n_files];
	struct qkx_meta_file_v1 *fr = (void *)(meta_buf + pos);
	struct qkx_meta_extent_v1 *ext = (void *)(fr + 1);
	struct qkx_meta_volume_v1 *vt;
	u32 n_ext, j, n_groups = volume_size / QKX_VOL_GROUP_BYTES;
	const char *why = "extent map";
	size_t max_ext, end;
	int ret;

	if (!vol_on)
		return pos;
	ret = qkx_vol_inode_check(h->inode, data_sb);	/* again, now frozen */
	if (ret)
		goto drop;
	/* Room for the record, the trailer and the manifest after the caller
	 * aligns it to 8 bytes */
	ret = -E2BIG;
	if (pos + sizeof(*fr) + sizeof(*vt) + 7 + manifest_len >= QKX_HANDOFF_META_SIZE)
		goto drop;
	max_ext = (QKX_HANDOFF_META_SIZE - manifest_len - 7 - pos - sizeof(*fr) - sizeof(*vt)) /
		sizeof(*ext);
	/* The consumer's limit too, whatever the size: over it, it would refuse
	 * every file's record, not only the volume's. */
	max_ext = min3(max_ext, (size_t)n_groups, (size_t)QKX_FILE_MAX_EXTENTS);
	ret = qkx_map_file(h, ext, max_ext, &n_ext);
	if (ret == -E2BIG && max_ext == QKX_FILE_MAX_EXTENTS)
		why = "extents: more than " __stringify(QKX_FILE_MAX_EXTENTS) ", storage too fragmented";
	if (ret)
		goto drop;
	/* Every physical run is whole groups: each one starts and ends with a
	 * canary the consumer checks. */
	ret = -EINVAL;
	for (j = 0; j < n_ext; j++)
		if (le32_to_cpu(ext[j].lblk) % QKX_VOL_GROUP_BLOCKS ||
		    le32_to_cpu(ext[j].len) % QKX_VOL_GROUP_BLOCKS)
			goto drop;
	fr->ino = cpu_to_le64(h->inode->i_ino);
	fr->i_size = cpu_to_le64(volume_size);
	fr->key_index = cpu_to_le16(0);
	fr->flags = cpu_to_le16(QKX_FILE_F_RW);
	fr->n_ext = cpu_to_le32(n_ext);
	strscpy(fr->name, h->name, sizeof(fr->name));
	vt = (void *)(ext + n_ext);
	memcpy(vt->nonce, vol_nonce, sizeof(vt->nonce));
	vt->group_blocks = cpu_to_le32(QKX_VOL_GROUP_BLOCKS);
	vt->n_groups = cpu_to_le32(n_groups);
	vt->pin_failures = cpu_to_le32(vol_pin_failures);
	vt->pin_threshold = cpu_to_le32(vol_pin_threshold);
	end = (u8 *)(vt + 1) - meta_buf;
	ret = qkx_extents_disjoint(end);
	if (ret)
		goto drop;
	pr_emerg("quest_kexec: handoff: volume ino=%lu groups=%u extents=%u, disjoint, read-write record\n",
		 h->inode->i_ino, n_groups, n_ext);
	return end;
drop:
	memset(meta_buf + pos, 0, QKX_HANDOFF_META_SIZE - pos);
	qkx_vol_drop(why, ret);
	return pos;
}

/* L6 + L7: build the metadata region into meta_buf. */
static int qkx_build_meta(const u8 *nonce)
{
	struct qkx_meta_v1 *m = (void *)meta_buf;
	size_t pos = sizeof(*m), max_ext;
	unsigned int i;
	u32 n_ext, total = 0;
	int ret;

	memset(meta_buf, 0, QKX_HANDOFF_META_SIZE);
	for (i = 0; i < n_files; i++) {
		struct qkx_meta_file_v1 *fr = (void *)(meta_buf + pos);

		pos += sizeof(*fr);
		if (pos + manifest_len >= QKX_HANDOFF_META_SIZE)
			return -E2BIG;
		max_ext = (QKX_HANDOFF_META_SIZE - manifest_len - pos) /
			sizeof(struct qkx_meta_extent_v1);
		ret = qkx_map_file(&files[i], (void *)(meta_buf + pos),
				   min_t(size_t, max_ext, QKX_FILE_MAX_EXTENTS), &n_ext);
		if (ret) {
			pr_emerg("quest_kexec: handoff: %s[%u] extent map failed %d\n",
				 qkx_file_word(i), i, ret);
			return ret;
		}
		fr->ino = cpu_to_le64(files[i].inode->i_ino);
		fr->i_size = cpu_to_le64(i_size_read(files[i].inode));
		fr->key_index = cpu_to_le16(0);
		fr->n_ext = cpu_to_le32(n_ext);
		strscpy(fr->name, files[i].name, sizeof(fr->name));
		pos += (size_t)n_ext * sizeof(struct qkx_meta_extent_v1);
		total += n_ext;
		pr_emerg("quest_kexec: handoff: %s[%u] ino=%lu blocks=%llu extents=%u\n",
			 qkx_file_word(i), i, files[i].inode->i_ino,
			 DIV_ROUND_UP_ULL(i_size_read(files[i].inode), QKX_FS_BLOCK), n_ext);
	}
	pos = qkx_vol_map(pos);
	if (volume_required && !vol_on)
		return vol_err;
	pos = ALIGN(pos, 8);
	if (pos + manifest_len > QKX_HANDOFF_META_SIZE)
		return -E2BIG;
	memcpy(meta_buf + pos, manifest_buf, manifest_len);
	m->magic = cpu_to_le32(QKX_META_MAGIC);
	m->version = cpu_to_le16(QKX_HANDOFF_VERSION);
	m->n_files = cpu_to_le16(n_files + (vol_on ? 1 : 0));
	memcpy(m->jump_nonce, nonce, 16);
	m->hdr_size = cpu_to_le32(sizeof(*m));
	m->manifest_off = cpu_to_le32(pos);
	m->manifest_len = cpu_to_le32(manifest_len);
	m->meta_size = cpu_to_le32(pos + manifest_len);
	strscpy(m->part_uuid, part.uuid, sizeof(m->part_uuid));
	m->part_start_sect = cpu_to_le64(part.start_sect);
	m->part_nr_sects = cpu_to_le64(part.nr_sects);
	m->crc32c = 0;
	m->crc32c = cpu_to_le32(qkx_crc32c(meta_buf, pos + manifest_len));
	pr_emerg("quest_kexec: handoff: metadata %zu bytes, %u extents total\n",
		 pos + manifest_len, total);
	return 0;
}

void qkx_handoff_abort(void)
{
	unsigned int i;

	if (key_src)
		memzero_explicit(key_src, PAGE_SIZE);
	if (data_frozen) {
		int r = thaw_super(data_sb);

		pr_emerg("quest_kexec: handoff: thaw_super(/data) returned %d\n", r);
		data_frozen = false;
	}
	vol_on = false;		/* once unwound, never again with a volume */
	for (i = 0; i < ARRAY_SIZE(files); i++) {
		if (files[i].f)
			filp_close(files[i].f, NULL);
		files[i].f = NULL;
		files[i].inode = NULL;
	}
	if (part.bdev)
		bdput(part.bdev);
	part.bdev = NULL;
	data_sb = NULL;
}

void qkx_handoff_release(void)
{
	qkx_handoff_abort();
	key_src = NULL;		/* the page itself is freed by qkx_release */
	memset(meta_pages, 0, sizeof(meta_pages));
	vfree(meta_buf);
	meta_buf = NULL;
	kfree(manifest_buf);
	manifest_buf = NULL;
	manifest_len = 0;
	kfree(vol_block);
	vol_block = NULL;
	vfree(ext_sort);
	ext_sort = NULL;
}

/* Execute path, after freeze_processes(). 0 = handoff staged, ready to jump.
 * On error everything is already unwound (key wiped, /data thawed). wdt: the
 * preserved apps watchdog's registers, petted while mapping, or NULL. */
int qkx_handoff_prepare(void __iomem *wdt)
{
	struct qkx_key_page_v1 *kp = key_src;
	u8 nonce[16];
	unsigned int i;
	int ret;

	if (!handoff)
		return 0;
	if (!key_src || !meta_buf || !manifest_buf)
		return -EINVAL;
	ret = qkx_open_all(n_files);
	if (ret)
		goto fail;
	for (i = 1; i < n_files; i++) {
		if (memcmp(files[i].desc, files[0].desc, sizeof(files[0].desc))) {
			ret = -EINVAL;
			goto fail;
		}
	}
	memset(key_src, 0, PAGE_SIZE);
	ret = qkx_get_key(&files[0], kp->keys[0].key, NULL);
	if (ret)
		goto fail;
	/* extra= and addon=: the key Android programs for each must be the same one too. */
	for (i = n_apk; i < n_files; i++) {
		ret = qkx_get_key(&files[i], NULL, NULL);
		if (ret)
			goto fail;
	}
	qkx_vol_open();		/* failure drops only the volume, unless it is required */
	if (volume_required && !vol_on) {
		ret = vol_err;
		goto fail;
	}
	ret = qkx_freeze_data();
	if (ret)
		goto fail;
	get_random_bytes(nonce, sizeof(nonce));
	map_wdt = wdt;
	ret = qkx_build_meta(nonce);
	map_wdt = NULL;
	if (ret)
		goto fail;
	kp->magic = cpu_to_le32(QKX_KEYS_MAGIC);
	kp->version = cpu_to_le16(QKX_HANDOFF_VERSION);
	kp->hdr_size = cpu_to_le16(sizeof(*kp));
	kp->n_keys = cpu_to_le32(1);
	kp->flags = cpu_to_le32(QKX_KEYS_F_XTS_ORDER);
	memcpy(kp->jump_nonce, nonce, 16);
	kp->keys[0].type = cpu_to_le16(QKX_KEY_FBE_V1_MODE127);
	kp->keys[0].key_len = cpu_to_le16(64);
	kp->keys[0].data_unit = cpu_to_le32(QKX_FS_BLOCK);
	memcpy(kp->keys[0].descriptor, files[0].desc, FSCRYPT_KEY_DESCRIPTOR_SIZE);
	kp->crc32c = 0;
	kp->crc32c = cpu_to_le32(qkx_crc32c(kp, PAGE_SIZE));
	for (i = 0; i < QKX_META_PAGES; i++)
		memcpy(meta_pages[i], meta_buf + i * PAGE_SIZE, PAGE_SIZE);
	memzero_explicit(nonce, sizeof(nonce));
	/* Leave /data frozen and the files open: the next step is the jump.
	 * The partition reference is no longer needed. */
	if (part.bdev)
		bdput(part.bdev);
	part.bdev = NULL;
	pr_emerg("quest_kexec: handoff: key page and metadata staged\n");
	return 0;
fail:
	pr_emerg("quest_kexec: handoff: refused (%d); unwinding\n", ret);
	qkx_handoff_abort();
	return ret;
}

static int qkx_read_raw_block(struct block_device *bdev, u64 blk, struct page *page)
{
	struct bio *bio = bio_alloc(GFP_KERNEL, 1);
	int ret;

	if (!bio)
		return -ENOMEM;
	bio_set_dev(bio, bdev);
	bio->bi_iter.bi_sector = blk << 3;
	bio->bi_opf = REQ_OP_READ;
	if (bio_add_page(bio, page, PAGE_SIZE, 0) != PAGE_SIZE) {
		bio_put(bio);
		return -EIO;
	}
	ret = submit_bio_wait(bio);
	bio_put(bio);
	return ret;
}

/* Decrypt one 4 KiB data unit in place: AES-256-XTS, IV = le64(dun). */
static int qkx_xts_decrypt(const u8 *key, u64 dun, u8 *buf)
{
	struct crypto_skcipher *tfm;
	struct skcipher_request *req;
	struct scatterlist sg;
	DECLARE_CRYPTO_WAIT(wait);
	u8 iv[16] = { 0 };
	int ret;

	tfm = crypto_alloc_skcipher("xts(aes)", 0, 0);
	if (IS_ERR(tfm))
		return PTR_ERR(tfm);
	ret = crypto_skcipher_setkey(tfm, key, 64);
	if (ret)
		goto out;
	req = skcipher_request_alloc(tfm, GFP_KERNEL);
	if (!req) {
		ret = -ENOMEM;
		goto out;
	}
	put_unaligned_le64(dun, iv);
	sg_init_one(&sg, buf, QKX_FS_BLOCK);
	skcipher_request_set_callback(req, CRYPTO_TFM_REQ_MAY_SLEEP, crypto_req_done, &wait);
	skcipher_request_set_crypt(req, &sg, &sg, QKX_FS_BLOCK, iv);
	ret = crypto_wait_req(crypto_skcipher_decrypt(req), &wait);
	skcipher_request_free(req);
out:
	crypto_free_skcipher(tfm);
	return ret;
}

/* Key self-test: known-plaintext check of APK block 0, no freeze, nothing staged. */
int qkx_handoff_selftest(void)
{
	struct page *raw_page = NULL;
	u8 *keys = NULL, *plain = NULL, *work = NULL;
	struct qkx_hfile *h = &files[0];
	loff_t pos = 0;
	u32 pblk;
	u64 dun;
	int ret, m_xts = -1, m_raw = -1;

	ret = qkx_open_all(1);
	if (ret)
		goto out;
	ret = -EINVAL;
	if (i_size_read(h->inode) < QKX_FS_BLOCK)
		goto out;
	ret = -ENOMEM;
	keys = kzalloc(128, GFP_KERNEL);
	plain = kzalloc(QKX_FS_BLOCK, GFP_KERNEL);
	work = kzalloc(QKX_FS_BLOCK, GFP_KERNEL);
	raw_page = alloc_page(GFP_KERNEL | __GFP_ZERO);
	if (!keys || !plain || !work || !raw_page)
		goto out;
	ret = qkx_get_key(h, keys, keys + 64);
	if (ret)
		goto out;
	ret = qkx_mapping_busy(h->inode) ? -EBUSY : qkx_bmap(h->inode, 0, &pblk);
	if (ret)
		goto out;
	ret = qkx_read(h->f, plain, QKX_FS_BLOCK, &pos);
	if (ret)
		goto out;
	ret = qkx_read_raw_block(part.bdev, pblk, raw_page);
	if (ret)
		goto out;
	dun = ((u64)h->inode->i_ino << 32) | 0;
	memcpy(work, page_address(raw_page), QKX_FS_BLOCK);
	ret = qkx_xts_decrypt(keys, dun, work);
	if (ret)
		goto out;
	m_xts = !memcmp(work, plain, QKX_FS_BLOCK);
	memcpy(work, page_address(raw_page), QKX_FS_BLOCK);
	ret = qkx_xts_decrypt(keys + 64, dun, work);
	if (ret)
		goto out;
	m_raw = !memcmp(work, plain, QKX_FS_BLOCK);
	pr_emerg("quest_kexec: key_selftest: ino=%lu block0 xts-order-key=%s raw-order-key=%s ciphertext-differs=%d\n",
		 h->inode->i_ino, m_xts ? "match" : "no-match", m_raw ? "match" : "no-match",
		 !!memcmp(page_address(raw_page), plain, QKX_FS_BLOCK));
	ret = 0;
out:
	if (ret)
		pr_emerg("quest_kexec: key_selftest: aborted (%d)\n", ret);
	if (keys)
		memzero_explicit(keys, 128);
	if (work)
		memzero_explicit(work, QKX_FS_BLOCK);
	if (plain)
		memzero_explicit(plain, QKX_FS_BLOCK);
	kfree(keys);
	kfree(work);
	kfree(plain);
	if (raw_page)
		__free_page(raw_page);
	qkx_handoff_abort();
	return ret;
}
