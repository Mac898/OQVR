/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Linux's own ramoops zones on hollywood, as the board device tree's ramoops
 * node lays them out: the first region (0x24000 at 0x9ba04000) holds one dump
 * record of 0x4000, then the console zone (0x20000). Both lie inside Android's
 * first dump record (0x28000 at 0x9ba00000), away from its header, so Android's
 * pstore neither shows nor overwrites them; marker_read.ko's linux_log mode
 * reads them after the warm return. Linux's pmsg zone is Android's own (the
 * ramoops node's second region), which Android shows as pmsg-ramoops-0.
 *
 * Every zone starts with the header of pstore's persistent_ram_buffer: the
 * signature, the ring's start and its used size (each a 32-bit word), then the
 * data ring. Pure C: the module and a host test both include it.
 */
#ifndef OQVR_LINUX_LOG_H
#define OQVR_LINUX_LOG_H

#define LINUX_LOG_PHYS		0x9ba04000ULL
#define LINUX_LOG_SIZE		0x24000U
#define LINUX_LOG_ZONES		2
/* PERSISTENT_RAM_SIG: the dump, console and pmsg zones' signature ("DBGC"). */
#define LINUX_LOG_SIG		0x43474244U
#define LINUX_LOG_HDR		12U

struct linux_log_zone {
	const char *name;
	unsigned int off;	/* from LINUX_LOG_PHYS */
	unsigned int size;	/* header and data */
};

static const struct linux_log_zone linux_log_zones[LINUX_LOG_ZONES] = {
	{ "dmesg", 0x0, 0x4000 },
	{ "console", 0x4000, 0x20000 },
};

/*
 * A zone's header against its data capacity (size - LINUX_LOG_HDR), as
 * pstore's persistent_ram_post_init() checks it. Valid: the ring in order,
 * oldest byte first, is data[start, used) then data[0, start) (pstore's
 * persistent_ram_save_old()); returns 0 and sets *start and *used. Anything
 * else returns -1: a missing signature, a size or start past the capacity.
 */
static inline int linux_log_ring(unsigned int sig, unsigned int start,
				 unsigned int used, unsigned int cap,
				 unsigned int *ostart, unsigned int *oused)
{
	if (sig != LINUX_LOG_SIG || used > cap || start > used)
		return -1;
	*ostart = start;
	*oused = used;
	return 0;
}

/*
 * One zone of the mapped region (base: LINUX_LOG_SIZE bytes) into out (room:
 * the zone's capacity at least), oldest byte first. Returns the bytes copied,
 * or -1 if the zone's header is not valid. Reads only.
 */
static inline long linux_log_copy(const unsigned char *base,
				  const struct linux_log_zone *z,
				  unsigned char *out, unsigned int room,
				  unsigned int *sig, unsigned int *start,
				  unsigned int *used)
{
	const unsigned char *h = base + z->off;
	const unsigned char *data = h + LINUX_LOG_HDR;
	unsigned int cap = z->size - LINUX_LOG_HDR;
	unsigned int s, u, i;

	/* The header's words in the CPU's order (little-endian, as pstore wrote them). */
	*sig = h[0] | h[1] << 8 | h[2] << 16 | (unsigned int)h[3] << 24;
	*start = h[4] | h[5] << 8 | h[6] << 16 | (unsigned int)h[7] << 24;
	*used = h[8] | h[9] << 8 | h[10] << 16 | (unsigned int)h[11] << 24;
	if (z->off + z->size > LINUX_LOG_SIZE || room < cap ||
	    linux_log_ring(*sig, *start, *used, cap, &s, &u))
		return -1;
	for (i = 0; i < u - s; i++)
		out[i] = data[s + i];
	for (i = 0; i < s; i++)
		out[u - s + i] = data[i];
	return u;
}

#endif
