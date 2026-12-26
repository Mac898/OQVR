/* SPDX-License-Identifier: GPL-2.0 OR MIT */
/*
 * QKX userspace handoff ABI, version 1 (loader -> target kernel).
 *
 * The loader (quest_kexec.ko, handoff=1) stages two physical regions inside
 * the kexec window. The target kernel must reserve both with /reserved-memory
 * `no-map` nodes in its DTB:
 *
 *   qkx-keys@933ff000  compatible = "qkx,key-handoff"   4 KiB   SECRET
 *   qkx-meta@92f00000  compatible = "qkx,handoff-meta"  1 MiB   non-secret
 *
 * All integers are little-endian. Both regions carry the same random
 * jump_nonce; a consumer must refuse a key page whose nonce does not match the
 * metadata region (stale page from an earlier jump). CRCs are CRC-32C
 * (Castagnoli, init ~0, final xor ~0) computed over the stated span with the
 * crc32c field itself set to zero.
 *
 * Key page: one entry per distinct fscrypt master key (normally 1). Keys are
 * stored in the standard AES-256-XTS byte order that mainline dm-crypt and
 * blk-crypto use (QKX_KEYS_F_XTS_ORDER): for FBE v1 mode 127 this is the
 * master key with each 32-bit word byte-swapped, exactly the blk-crypto key
 * the Android kernel programs (fs/crypto/keysetup_v1.c).
 *
 * Metadata region: header, then n_files file records starting at hdr_size,
 * each followed by its extents, then the host manifest JSON (verbatim bytes,
 * not NUL-terminated) at manifest_off/manifest_len. File data block lblk..lblk+len-1
 * lives at userdata-partition 4 KiB block pblk..pblk+len-1. Ciphertext in
 * those blocks is AES-256-XTS with key keys[key_index] and a 4096-byte data
 * unit whose IV is le64((ino << 32) | lblk), i.e. dm-crypt
 *   crypt aes-xts-plain64 <key> <((ino<<32)|lblk)*8> <partition> <pblk*8>
 *         2 sector_size:4096 iv_large_sectors
 *
 * Read-write volume (optional, always the last file record): a record with
 * QKX_FILE_F_RW set is a fixed-size file the app created pinned (f2fs never
 * moves its blocks) and wrote in full. Its extents are followed by a
 * struct qkx_meta_volume_v1 trailer, before the manifest; a consumer that does
 * not know the flag sees an ordinary read-only file and skips the trailer.
 * The file is a whole number of QKX_VOL_GROUP_BLOCKS groups, every extent
 * boundary is a group boundary, and the first and last block of every group
 * hold a canary (struct qkx_vol_canary_v1, encrypted like every other block of
 * the file). A consumer may write the file's blocks only after every canary
 * read back through its own mapping matches, and never the canary blocks.
 */
#ifndef QKX_HANDOFF_H
#define QKX_HANDOFF_H

#ifdef __KERNEL__
#include <linux/types.h>
#define QKX_LE16 __le16
#define QKX_LE32 __le32
#define QKX_LE64 __le64
#define QKX_PACKED __packed
#else
#include <stdint.h>
#define QKX_LE16 uint16_t
#define QKX_LE32 uint32_t
#define QKX_LE64 uint64_t
#define QKX_PACKED __attribute__((packed))
typedef uint8_t u8;
#endif

#define QKX_HANDOFF_KEYS_PA	0x933FF000ULL
#define QKX_HANDOFF_KEYS_SIZE	0x1000U
#define QKX_HANDOFF_META_PA	0x92F00000ULL
#define QKX_HANDOFF_META_SIZE	0x100000U

#define QKX_KEYS_MAGIC		0x4B584B51U	/* "QKXK" */
#define QKX_META_MAGIC		0x4D584B51U	/* "QKXM" */
#define QKX_HANDOFF_VERSION	1

#define QKX_KEYS_F_XTS_ORDER	(1U << 0)

#define QKX_KEY_FBE_V1_MODE127	1	/* FBE v1 contents key, AES-256-XTS, 4 KiB DU */
#define QKX_KEY_METADATA_XTS	2	/* reserved: userdata metadata key (path B) */

#define QKX_FILE_F_RW		(1U << 0)	/* the read-write volume */

#define QKX_VOL_GROUP_BLOCKS	512U	/* 2 MiB: one f2fs segment */
#define QKX_VOL_CANARY_MAGIC	"OQVRVOL1"
#define QKX_VOL_CANARY_VERSION	1
#define QKX_VOL_MIN_BYTES	(64ULL << 20)
/*
 * The largest volume. What grows with it is the time the loader maps it with
 * /data frozen and the display dark: at the slowest rate seen, 0.35 us a block
 * for both passes, 90 GiB take 8.3 s. The extents have their own limit, and
 * the app one for what the kernel of its release checks in time
 * (apk/volume/volume.h).
 */
#define QKX_VOL_MAX_BYTES	(90ULL << 30)

#define QKX_HANDOFF_MAX_KEYS	2
#define QKX_HANDOFF_MAX_FILES	4
#define QKX_FILE_MAX_EXTENTS	16384	/* per file record: a consumer refuses every record if one has more */

struct qkx_key_entry_v1 {
	QKX_LE16 type;
	QKX_LE16 key_len;		/* 64 */
	QKX_LE32 data_unit;		/* 4096 */
	u8 descriptor[8];		/* fscrypt v1 descriptor (type 1); never log */
	QKX_LE64 iv_offset;		/* type 2 only, 512-byte sectors; else 0 */
	u8 key[64];
} QKX_PACKED;

struct qkx_key_page_v1 {
	QKX_LE32 magic;			/* QKX_KEYS_MAGIC */
	QKX_LE16 version;		/* 1 */
	QKX_LE16 hdr_size;		/* sizeof(struct qkx_key_page_v1) */
	QKX_LE32 n_keys;
	QKX_LE32 flags;			/* QKX_KEYS_F_* */
	u8 jump_nonce[16];
	QKX_LE32 crc32c;		/* over all 4096 bytes, this field zero */
	QKX_LE32 reserved;
	struct qkx_key_entry_v1 keys[QKX_HANDOFF_MAX_KEYS];
} QKX_PACKED;

struct qkx_meta_v1 {
	QKX_LE32 magic;			/* QKX_META_MAGIC */
	QKX_LE16 version;		/* 1 */
	QKX_LE16 n_files;
	u8 jump_nonce[16];
	QKX_LE32 crc32c;		/* over meta_size bytes, this field zero */
	QKX_LE32 meta_size;		/* bytes used, <= QKX_HANDOFF_META_SIZE */
	QKX_LE32 hdr_size;		/* sizeof(struct qkx_meta_v1) */
	QKX_LE32 flags;			/* 0 */
	char part_uuid[40];		/* userdata GPT PARTUUID, NUL-terminated string */
	QKX_LE64 part_start_sect;	/* 512-byte sectors on the whole disk */
	QKX_LE64 part_nr_sects;
	QKX_LE32 manifest_off;		/* from region start */
	QKX_LE32 manifest_len;
} QKX_PACKED;

struct qkx_meta_extent_v1 {
	QKX_LE32 lblk;			/* file block, 4 KiB units */
	QKX_LE32 pblk;			/* userdata partition block, 4 KiB units */
	QKX_LE32 len;			/* blocks */
} QKX_PACKED;

struct qkx_meta_file_v1 {
	QKX_LE64 ino;
	QKX_LE64 i_size;
	QKX_LE16 key_index;
	QKX_LE16 flags;			/* QKX_FILE_F_*; 0 = read-only file */
	QKX_LE32 n_ext;
	char name[64];			/* basename (base.apk, split_*.apk; the loader's
					 * extra= file qkx-user.cpio, its addon=
					 * image addon.sqfs, then the volume),
					 * NUL-terminated */
	/* struct qkx_meta_extent_v1 ext[n_ext]; */
	/* QKX_FILE_F_RW only: struct qkx_meta_volume_v1 */
} QKX_PACKED;

struct qkx_meta_volume_v1 {
	u8 nonce[16];			/* the volume's own nonce (its canaries) */
	QKX_LE32 group_blocks;		/* QKX_VOL_GROUP_BLOCKS */
	QKX_LE32 n_groups;		/* i_size / (group_blocks * 4096) */
	QKX_LE32 pin_failures;		/* f2fs pin GC-failure count at the jump */
	QKX_LE32 pin_threshold;		/* f2fs gc_pin_file_threshold at the jump */
} QKX_PACKED;

/* One canary: the first (which 0) and last (which 1) 4 KiB block of every
 * group, as plaintext; the rest of the block is zero. */
struct qkx_vol_canary_v1 {
	char magic[8];			/* QKX_VOL_CANARY_MAGIC, no NUL */
	QKX_LE32 version;		/* QKX_VOL_CANARY_VERSION */
	QKX_LE32 which;			/* 0 first block, 1 last block */
	QKX_LE64 group;
	QKX_LE64 n_groups;
	u8 nonce[16];
	QKX_LE32 crc32c;		/* over the whole 4096-byte block, this field zero */
} QKX_PACKED;

/* Sizes: key entry 88, key page header 216, meta header 104, file record 88,
 * extent 12, volume trailer 32, canary 52 (checked with BUILD_BUG_ON in
 * handoff.c). */

#endif /* QKX_HANDOFF_H */
