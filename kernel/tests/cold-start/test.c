// SPDX-License-Identifier: GPL-2.0
/* The parts that a start from the boot loader adds to four drivers, on simulated hardware; see run.sh. */
#include <errno.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef u64 dma_addr_t;

#define __iomem
#define __init
#define __maybe_unused __attribute__((unused))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define BIT(n) (1u << (n))
#define GENMASK(h, l) ((~0u >> (31 - (h))) & (~0u << (l)))
#define ALIGN(x, a) (((x) + (a) - 1) & ~((size_t)(a) - 1))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define FIELD_GET(m, v) (((v) & (m)) >> __builtin_ctz(m))
#define lower_32_bits(x) ((u32)(x))
#define GFP_KERNEL 0

static int checks, fails;

#define OK(c) do {								\
	checks++;								\
	if (!(c)) {								\
		fails++;							\
		printf("FAIL line %d: %s\n", __LINE__, #c);			\
	}									\
} while (0)

/* ---- devices, time and the log of what happened ---- */

struct device { int dummy; };
#define dev_err(d, ...) ((void)(d))
#define dev_warn(d, ...) ((void)(d))
#define dev_info(d, ...) ((void)(d))
#define dev_err_probe(d, e, ...) (e)
#define pr_err(...) do { } while (0)
#define pr_info(...) do { if (0) printf(__VA_ARGS__); } while (0)

static char events[4096];
static void event(const char *fmt, ...)
{
	size_t n = strlen(events);
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(events + n, sizeof(events) - n, fmt, ap);
	va_end(ap);
}

/* Whether each of the words comes after the one before it */
static bool in_order(const char *const *w)
{
	const char *p = events;

	for (; *w; w++) {
		p = strstr(p, *w);
		if (!p) {
			printf("no \"%s\" in its place in: %s\n", *w, events);
			return false;
		}
		p += strlen(*w);
	}
	return true;
}
#define ORDER(...) in_order((const char *const[]){ __VA_ARGS__, NULL })

static u32 mmio_read(const void *p);
static void mmio_write(u32 v, void *p);
#define readl(p) mmio_read(p)
#define writel(v, p) mmio_write(v, p)

static u64 now_us;
static void msleep(unsigned int ms) { now_us += ms * 1000ull; }
static void usleep_range(unsigned long a, unsigned long b) { now_us += b; }
#define readl_poll_timeout(addr, val, cond, us, timeout) ({			\
	u64 end = now_us + (timeout);						\
	while ((val) = readl(addr), !(cond) && now_us < end)			\
		now_us += (us);							\
	(cond) ? 0 : -ETIMEDOUT; })

/* ---- the panel ---- */

#define MIPI_DSI_DCS_SHORT_WRITE 0x05
#define MIPI_DSI_DCS_SHORT_WRITE_PARAM 0x15
#define MIPI_DSI_GENERIC_SHORT_WRITE_1_PARAM 0x13
#define MIPI_DSI_GENERIC_SHORT_WRITE_2_PARAM 0x23
#define MIPI_DSI_GENERIC_LONG_WRITE 0x29
#define MIPI_DSI_DCS_LONG_WRITE 0x39
#define DRM_MODE_TYPE_PREFERRED BIT(3)
#define DRM_MODE_TYPE_DRIVER BIT(6)

struct drm_display_mode {
	int clock, hdisplay, hsync_start, hsync_end, htotal;
	int vdisplay, vsync_start, vsync_end, vtotal, type, flags;
};

struct mipi_dsi_msg { u8 channel, type; u16 flags; size_t tx_len; const void *tx_buf; };
struct mipi_dsi_packet { size_t size; u8 header[4]; size_t payload_length; const u8 *payload; };

static bool mipi_dsi_packet_format_is_long(u8 type)
{
	return type == MIPI_DSI_GENERIC_LONG_WRITE || type == MIPI_DSI_DCS_LONG_WRITE;
}

static int mipi_dsi_create_packet(struct mipi_dsi_packet *p, const struct mipi_dsi_msg *m)
{
	const u8 *tx = m->tx_buf;

	memset(p, 0, sizeof(*p));
	p->header[0] = m->type;
	if (mipi_dsi_packet_format_is_long(m->type)) {
		p->header[1] = m->tx_len;
		p->header[2] = m->tx_len >> 8;
		p->payload = tx;
		p->payload_length = m->tx_len;
	} else {
		p->header[1] = tx[0];
		p->header[2] = m->tx_len > 1 ? tx[1] : 0;
	}
	p->size = 4 + p->payload_length;
	return 0;
}

static void put_unaligned_be16(u16 v, u8 *p) { p[0] = v >> 8; p[1] = v; }

struct regulator { const char *name; int count; bool on; };
static struct regulator supplies[5];
static int regulator_enable(struct regulator *r) { r->count++; r->on = true; return 0; }
static int regulator_disable(struct regulator *r)
{
	OK(r->count == 1);
	if (!--r->count)
		r->on = false;
	event("%s-off ", r->name);
	return 0;
}

enum gpiod_flags { GPIOD_ASIS };
struct gpio_desc { const char *name; int value; };
static struct gpio_desc lines[2];
static void gpiod_set_value_cansleep(struct gpio_desc *g, int v) { g->value = v; }
static int gpiod_direction_output(struct gpio_desc *g, int v)
{
	g->value = v;
	event("%s=%d ", g->name, v);
	return 0;
}

struct hollywood_panel {
	struct regulator *avdd, *vddio, *lab, *ibb, *blu;
	struct gpio_desc *enable_gpio, *reset_gpio;
};

static int hollywood_get_supplies(struct device *dev, struct hollywood_panel *ctx,
				  enum gpiod_flags enable, enum gpiod_flags reset)
{
	OK(enable == GPIOD_ASIS && reset == GPIOD_ASIS);
	ctx->avdd = &supplies[0];
	ctx->vddio = &supplies[1];
	ctx->lab = &supplies[2];
	ctx->ibb = &supplies[3];
	ctx->blu = &supplies[4];
	ctx->enable_gpio = &lines[0];
	ctx->reset_gpio = &lines[1];
	return 0;
}

struct platform_device { struct device dev; };
struct resource { size_t start, size; };
#define IORESOURCE_MEM 0
#define resource_size(r) ((r)->size)
static u8 regs[4][0x400];
static u8 pool[64];
#define POOL_DMA 0x81230000u

static struct resource *platform_get_resource_byname(struct platform_device *p, int type, const char *name)
{
	static struct resource r[4];
	static const char *const names[] = { "dsi0", "dsi1", "intf1", "intf2" };

	for (int i = 0; i < 4; i++)
		if (!strcmp(name, names[i])) {
			r[i] = (struct resource){ i, sizeof(regs[i]) };
			return &r[i];
		}
	return NULL;
}
static void *devm_ioremap(struct device *d, size_t start, size_t size) { return regs[start]; }
static void *heap;
static void *devm_kzalloc(struct device *d, size_t n, int f) { return heap = calloc(1, n); }
static void *dmam_alloc_coherent(struct device *d, size_t n, dma_addr_t *dma, int f)
{
	OK(n <= sizeof(pool));
	*dma = POOL_DMA;
	return pool;
}
#define DMA_BIT_MASK(n) ((1ull << (n)) - 1)
static int dma_set_mask_and_coherent(struct device *d, u64 m) { OK(m == 0xffffffff); return 0; }
static int power;
static void pm_runtime_enable(struct device *d) { }
static void pm_runtime_disable(struct device *d) { }
static int pm_runtime_resume_and_get(struct device *d) { power++; return 0; }
static void pm_runtime_put_sync(struct device *d) { power--; }

struct clk_bulk_data { const char *id; void *clk; };
static int core_on, link_on;
static int devm_clk_bulk_get(struct device *d, int n, struct clk_bulk_data *c) { return 0; }
static int clk_bulk_prepare_enable(int n, struct clk_bulk_data *c)
{
	*(strcmp(c->id, "iface") ? &link_on : &core_on) += 1;
	return 0;
}
static void clk_bulk_disable_unprepare(int n, struct clk_bulk_data *c)
{
	if (strcmp(c->id, "iface")) {
		link_on--;
		event("link-off ");
	} else {
		core_on--;
	}
}

#include "panel.h"

/* Two DSI controllers (6G) in video mode, each fed by a display interface at 72 Hz */
static struct {
	bool timing[2], stuck, silent;
	u32 ctrl[2], dma_ctrl[2], trig[2], base[2], len[2], intr[2];
	u64 stop_us, video_us[2];
} hw;

static void link_reset(void)
{
	memset(&hw, 0, sizeof(hw));
	for (int i = 0; i < 2; i++) {
		hw.timing[i] = true;
		hw.ctrl[i] = 0x1f3;             /* enabled, video, four lanes */
		hw.dma_ctrl[i] = BIT(26) | BIT(31);
		hw.intr[i] = BIT(17) | BIT(25);
	}
	for (int i = 0; i < 5; i++)
		supplies[i] = (struct regulator){ (const char *[]){ "avdd", "vddio", "lab", "ibb", "blu" }[i], 0, true };
	lines[0] = (struct gpio_desc){ "enable", 1 };
	lines[1] = (struct gpio_desc){ "reset", 0 };
	power = core_on = link_on = 0;
	events[0] = 0;
}

static int region(const void *p, size_t *off)
{
	for (int i = 0; i < 4; i++)
		if ((const u8 *)p >= regs[i] && (const u8 *)p < regs[i] + sizeof(regs[i])) {
			*off = (const u8 *)p - regs[i];
			return i;
		}
	return -1;
}

static u32 panel_read(int r, size_t off)
{
	int l = r & 1;

	OK(power && core_on);                   /* a read without either stalls the CPU */
	if (r >= 2)
		return off == 0 ? hw.timing[l] : off == 0xac ? (hw.stuck ? 7 : now_us / 13888) : 0;
	switch (off) {
	case 0x004: return hw.ctrl[l];
	case 0x008: return hw.timing[l] && (hw.ctrl[l] & 2) ? BIT(3) : 0;
	case 0x03c: return hw.dma_ctrl[l];
	case 0x084: return hw.trig[l];
	case 0x110:
		if (hw.timing[l] && now_us / 13888 != hw.video_us[l] / 13888)
			hw.intr[l] |= BIT(16);
		return hw.intr[l];
	}
	return 0;
}

static void panel_write(int r, size_t off, u32 v)
{
	int l = r & 1;

	OK(power && core_on);
	if (r >= 2) {
		OK(off == 0 && v == 0);         /* nothing else of the display controller is written */
		hw.timing[l] = false;
		event("video%d-off ", l);
		return;
	}
	switch (off) {
	case 0x004:
		if (!(v & 1))
			event("dsi%d-off ", l);
		hw.ctrl[l] = v;
		break;
	case 0x03c: hw.dma_ctrl[l] = v; break;
	case 0x048: hw.base[l] = v; break;
	case 0x04c: hw.len[l] = v; break;
	case 0x084: hw.trig[l] = v; break;
	case 0x110: /* status bits clear on 1, enable bits as written */
		if (v & BIT(16))
			hw.video_us[l] = now_us;
		hw.intr[l] = (hw.intr[l] & 0x01110101 & ~v) | (v & 0x02220202);
		break;
	case 0x090:
		OK(v == 1 && link_on && hw.timing[l]);
		OK((hw.ctrl[l] & 7) == 7);
		OK((hw.dma_ctrl[l] & (BIT(31) | BIT(30) | BIT(28) | BIT(26))) == BIT(28));
		OK((hw.trig[l] & 7) == 4);
		OK(hw.base[l] == POOL_DMA && hw.len[l] <= sizeof(pool) && !(hw.len[l] & 3));
		OK(!(hw.intr[l] & BIT(0)));     /* no old "done" is taken for this one's */
		if (hw.silent)
			break;
		event("%d:%02x:%02x ", l, pool[2], pool[3] & BIT(6) ? pool[4] : pool[0]);
		if (pool[3] & BIT(6) && pool[4] == 0xb9) {
			OK((pool[0] | pool[1] << 8) == 17 && hw.len[l] == 24);
			OK(!pool[7] && !pool[8] && !pool[15] && !pool[16]);     /* no lit lines, both halves */
		}
		OK(pool[3] & BIT(7));
		hw.intr[l] |= BIT(0);
		break;
	default:
		printf("DSI%d: write to %#zx\n", l, off);
		OK(0);
	}
}

static void test_panel(void)
{
	static struct platform_device pdev;
	const struct hollywood_desc *all[] = { &hollywood_sharp_dvt, &hollywood_boe, &hollywood_jdi };
	int i, r;

	for (i = 0; i < 3; i++) {
		char want[256] = "0:39:b9 1:39:b9 ";

		link_reset();
		r = hollywood_splash_off(&pdev, all[i]);
		free(heap);
		OK(r == 0);
		for (int c = 0; c < all[i]->num_off_cmds; c++)
			for (int l = 0; l < 2; l++)
				sprintf(want + strlen(want), "%d:%02x:%02x ", l, all[i]->off_cmds[c].type, all[i]->off_cmds[c].data[0]);
		OK(!strncmp(events, want, strlen(want)));
		OK(ORDER(want, "video0-off", "video1-off", "dsi0-off", "dsi1-off", "link-off", "enable=0", "reset=1",
			 "blu-off", "ibb-off", "lab-off", "vddio-off", "avdd-off"));
		/* Each line and supply goes once: none before the links are off */
		OK(strstr(events, "enable=") > strstr(events, "link-off") && !strstr(strstr(events, "avdd-off") + 8, "-off"));
		for (int s = 0; s < 5; s++)
			OK(!supplies[s].on && !supplies[s].count);
		OK(!power && !core_on && !link_on && !(hw.ctrl[0] & 7) && !(hw.ctrl[1] & 7));
	}

	/* The links take no command: still the order of the rest */
	link_reset();
	hw.silent = true;
	OK(hollywood_splash_off(&pdev, &hollywood_boe) == 0);
	free(heap);
	OK(ORDER("video0-off", "dsi1-off", "link-off", "enable=0", "blu-off", "avdd-off"));

	/* No frames, or one link only: no command is sent */
	for (i = 0; i < 2; i++) {
		link_reset();
		if (i)
			hw.timing[1] = false;
		else
			hw.stuck = true;
		OK(hollywood_splash_off(&pdev, &hollywood_boe) == 0);
		free(heap);
		OK(!strchr(events, ':') && ORDER("dsi0-off", "enable=0", "avdd-off") && !link_on);
	}
}

static void test_names(void)
{
	static const struct { const char *args; const struct hollywood_desc *desc; } t[] = {
		{ "a=b msm_drm.dsi_display0=qcom,mdss_dsi_sharp_4k_120Hz_dsc_dvt_video:config0 c", &hollywood_sharp_dvt },
		{ "msm_drm.dsi_display0=mdss_dsi_boe_4k_72Hz_dsc_video", &hollywood_boe },
		{ "msm_drm.dsi_display0=qcom,mdss_dsi_jdi_4k_dsc_video: console=none", &hollywood_jdi },
		{ "msm_drm.dsi_display0=qcom,mdss_dsi_boe_4k_72Hz_dsc_video msm_drm.dsi_display0=qcom,mdss_dsi_jdi_4k_90Hz_dsc_video:", &hollywood_jdi },
		{ "msm_drm.dsi_display0=qcom,mdss_dsi_sharp_4k_120Hz_dsc_evt2_video:", NULL },
		{ "msm_drm.dsi_display0=qcom,mdss_dsi_jdi_nvt_4k_dsc_video:", NULL },
		{ "msm_drm.dsi_display0=qcom,mdss_dsi_boe_4k_72Hz_dsc_vide:", NULL },
		{ "xmsm_drm.dsi_display0=qcom,mdss_dsi_boe_4k_72Hz_dsc_video:", NULL },
		{ "msm_drm.dsi_display0=", NULL },
		{ "", NULL },
	};

	for (int i = 0; i < ARRAY_SIZE(t); i++)
		OK(hollywood_find_boot_desc(t[i].args) == t[i].desc);
}

/* ---- the SMMU ---- */

struct device_node { const u32 *cells; int n; };
struct smmu_dev { struct device_node *of_node; };
struct arm_smmu_smr { u16 mask, id; bool valid, pinned; };
struct arm_smmu_s2cr { int count, type, privcfg; u8 cbndx; };
struct arm_smmu_device {
	struct smmu_dev *dev;
	int num_mapping_groups, num_context_banks;
	struct arm_smmu_smr smrs[87];
	struct arm_smmu_s2cr s2crs[87];
	unsigned long context_map[2];
};
struct qcom_smmu { struct arm_smmu_device smmu; bool bypass_quirk; u8 bypass_cbndx; bool boot_streams_checked; };
#define to_qcom_smmu(s) ((struct qcom_smmu *)(s))
enum { S2CR_TYPE_TRANS, S2CR_TYPE_BYPASS, S2CR_TYPE_FAULT };
#define S2CR_PRIVCFG_DEFAULT 0
#define ARM_SMMU_S2CR_TYPE GENMASK(17, 16)
#define ARM_SMMU_S2CR_CBNDX GENMASK(7, 0)
#define ARM_SMMU_SMR_VALID BIT(31)
#define ARM_SMMU_SMR_MASK GENMASK(31, 16)
#define ARM_SMMU_SMR_ID GENMASK(15, 0)
#define ARM_SMMU_GR0_SMR(n) (0x800 + ((n) << 2))
#define ARM_SMMU_GR0_S2CR(n) (0xc00 + ((n) << 2))
static u32 gr0[0x400];
static u32 arm_smmu_gr0_read(struct arm_smmu_device *s, int off) { return gr0[off / 4]; }
static void set_bit(int n, unsigned long *m) { m[n / 64] |= 1ul << (n % 64); }
static bool has_bit(int n, unsigned long *m) { return m[n / 64] >> (n % 64) & 1; }
static int of_property_count_u32_elems(struct device_node *np, const char *p) { return np->cells ? np->n : -EINVAL; }
static bool of_property_present(struct device_node *np, const char *p) { return np->cells; }
static int of_property_read_u32_index(struct device_node *np, const char *p, int i, u32 *v) { *v = np->cells[i]; return 0; }

#include "smmu.h"

static struct qcom_smmu q;
/* As the driver's probe: the boot loader's entries become bypassing ones */
static void smmu_found(struct smmu_dev *dev, const u32 (*e)[2], int n)
{
	q = (struct qcom_smmu){ .smmu = { .dev = dev, .num_mapping_groups = 87, .num_context_banks = 74 },
				.bypass_quirk = true, .bypass_cbndx = 73 };
	for (int i = 0; i < n; i++) {
		q.smmu.smrs[i] = (struct arm_smmu_smr){ .id = e[i][0], .mask = e[i][1], .valid = true };
		q.smmu.s2crs[i].type = S2CR_TYPE_BYPASS;
	}
}

/* The reset's writes, as the firmware takes them; without @obeys entry i stays on bank i */
static void smmu_reset(bool obeys)
{
	for (int i = 0; i < 87; i++) {
		gr0[ARM_SMMU_GR0_SMR(i) / 4] = q.smmu.smrs[i].valid ?
			ARM_SMMU_SMR_VALID | (u32)q.smmu.smrs[i].mask << 16 | q.smmu.smrs[i].id : 0;
		gr0[ARM_SMMU_GR0_S2CR(i) / 4] = obeys ? 73 : i;
	}
}

static int matches(u16 sid)
{
	int n = 0;

	for (int i = 0; i < 87; i++)
		n += q.smmu.smrs[i].valid && !((sid ^ q.smmu.smrs[i].id) & ~q.smmu.smrs[i].mask);
	return n;
}

static void test_smmu(void)
{
	static const u32 cells[] = { 0x4a0, 0, 0xc0, 0, 0x4e0, 0, 0xe0, 0, 0x820, 0x402 };
	static const u32 left[][2] = { { 0x4a0, 0 }, { 0xc0, 0 }, { 0x4e0, 0 }, { 0xe0, 0 }, { 0x820, 0x402 } };
	static const u32 overlap[][2] = { { 0x820, 0 }, { 0xe0, 0x400 } };
	static const u16 sids[] = { 0x4a0, 0xc0, 0x4e0, 0xe0, 0x820, 0x822, 0xc20, 0xc22 };
	struct device_node np = { cells, ARRAY_SIZE(cells) }, none = { 0 };
	struct smmu_dev dev = { &np }, other = { &none };

	/* All there, none there, some there: each stream has one entry, USB (0) none */
	for (int n = 0; n <= 5; n++) {
		smmu_found(&dev, left, n);
		qcom_smmu_add_boot_streams(&q.smmu);
		for (int i = 0; i < ARRAY_SIZE(sids); i++)
			OK(matches(sids[i]) == 1);
		OK(!matches(0) && !matches(0x5a3));
		for (int i = 0; i < 5; i++)
			OK(q.smmu.smrs[i].valid && q.smmu.s2crs[i].type == S2CR_TYPE_BYPASS && !q.smmu.s2crs[i].count);
		OK(!q.smmu.smrs[5].valid);
	}

	/* An entry for a part of the display's streams: no second match. One for two of storage's: both covered */
	smmu_found(&dev, overlap, 2);
	qcom_smmu_add_boot_streams(&q.smmu);
	for (int i = 0; i < ARRAY_SIZE(sids); i++)
		OK(matches(sids[i]) <= 1);
	OK(matches(0x820) == 1 && matches(0xe0) == 1 && matches(0x4e0) == 1 && matches(0xc0) == 1);

	/* Writes taken: no bank kept. Ignored: the banks of the entries are, and only at the first reset */
	smmu_found(&dev, left, 5);
	smmu_reset(true);
	qcom_smmu_check_boot_streams(&q.smmu);
	OK(!q.smmu.context_map[0] && !q.smmu.context_map[1]);
	smmu_reset(false);
	qcom_smmu_check_boot_streams(&q.smmu);
	OK(!q.smmu.context_map[0]);
	smmu_found(&dev, left, 5);
	qcom_smmu_check_boot_streams(&q.smmu);
	for (int i = 0; i < 8; i++)
		OK(has_bit(i, q.smmu.context_map) == (i < 5));

	/* Without the property nothing happens */
	smmu_found(&other, left, 0);
	qcom_smmu_add_boot_streams(&q.smmu);
	qcom_smmu_check_boot_streams(&q.smmu);
	OK(!q.smmu.smrs[0].valid && !q.smmu.context_map[0]);
}

/* ---- the watchdog ---- */

static struct { bool prop, kpss, ran; u32 rate; } dt;
static u32 wdt[8];
static const struct { u32 max_tick_count; } match_data_kpss = { 0xFFFFF };
static struct device_node wdt_node, clk_node;
static struct device_node *of_find_node_with_property(void *from, const char *p) { return dt.prop ? &wdt_node : NULL; }
static struct device_node *of_parse_phandle(struct device_node *n, const char *p, int i) { return &clk_node; }
static int of_property_read_u32(struct device_node *n, const char *p, u32 *v) { if (dt.rate) *v = dt.rate; return 0; }
static void of_node_put(struct device_node *n) { }
static bool of_device_is_compatible(struct device_node *n, const char *c) { return dt.kpss; }
static void *of_iomap(struct device_node *n, int i) { return wdt; }
static void iounmap(void *p) { }

#include "wdt.h"

static u32 mmio_read(const void *p)
{
	size_t off;
	int r = region(p, &off);

	return r < 0 ? *(const u32 *)p : panel_read(r, off);
}

static void mmio_write(u32 v, void *p)
{
	size_t off;
	int r = region(p, &off);

	if (r >= 0) {
		panel_write(r, off, v);
		return;
	}
	*(u32 *)p = v;
	dt.ran = true;
	/* It never counts with a time that is not set yet */
	if (p == &wdt[2] && v)
		OK(wdt[4] && wdt[5] && wdt[1] == 1);
	else if (p != &wdt[2])
		OK(!wdt[2]);
}

static void test_wdt(void)
{
	memset(&dt, 0, sizeof(dt));
	OK(qcom_wdt_start_at_boot() == 0 && !dt.ran);           /* no property */
	for (int running = 0; running < 2; running++) {
		memset(wdt, 0, sizeof(wdt));
		wdt[2] = running;
		dt.prop = dt.kpss = true;
		dt.rate = 32764;
		OK(qcom_wdt_start_at_boot() == 0);
		OK(wdt[2] == 1 && wdt[5] == 30 * 32764 && wdt[5] <= 0xFFFFF);
	}
	for (int i = 0; i < 3; i++) {
		memset(wdt, 0, sizeof(wdt));
		dt.ran = false;
		dt.kpss = i != 0;                               /* another layout, no rate, too fast a clock */
		dt.rate = i == 1 ? 0 : i == 2 ? 19200000 : 32764;
		OK(qcom_wdt_start_at_boot() == 0 && !dt.ran);
	}
}

/* ---- storage ---- */

struct Scsi_Host { int dummy; };
struct scsi_device {
	struct Scsi_Host *host;
	u64 lun;
	bool no_write, use_10_for_ms, set_dbd_for_ms, allow_restart, no_report_opcodes, no_write_same;
};
struct ufs_hba {
	struct Scsi_Host *host;
	struct device *dev;
	struct { bool is_allowed, is_enabled; int saved_pwr_info; } clk_scaling;
	int pwr_info, ufs_rtc_update_work;
};
struct ufs_pa_layer_attr { int dummy; };
#define UFS_RTC_UPDATE_INTERVAL_MS 0
#define msecs_to_jiffies(ms) (ms)
#define schedule_delayed_work(w, t) ((void)(w))
#define ufs_bsg_probe(h) ((void)(h))
#define ufshcd_lu_init(h, s) ((void)(h))
#define ufshcd_setup_links(h, s) ((void)(h))
#define is_device_wlun(s) ((s)->lun == 0xc150)
#define ufshcd_read_only() true
#define ufshcd_scsi_add_wlus(h) 0
#define ufshcd_is_clkscaling_supported(h) false
#define ufshcd_devfreq_init(h) 0
#define ufshcd_init_clk_scaling_sysfs(h) ((void)(h))

static struct Scsi_Host shost;
static struct device ufs_dev;
static struct ufs_hba ufs = { .host = &shost, .dev = &ufs_dev };
#define shost_priv(h) (&ufs)
#define UNITS 6                         /* the storage has units 0 to 5 */
static struct scsi_device units[UNITS];
static int second_unit, asked;          /* the property, -1: none; the last unit asked for by number */

static int device_property_read_u32(struct device *d, const char *p, u32 *v)
{
	OK(!strcmp(p, "oculus,second-read-only-unit"));
	if (second_unit < 0)
		return -EINVAL;
	*v = second_unit;
	return 0;
}

static int ufshcd_sdev_init(struct scsi_device *sdev);
static bool unit_add(u64 lun)
{
	struct scsi_device s = { .host = &shost, .lun = lun };

	if (lun >= UNITS || ufshcd_sdev_init(&s))
		return false;
	units[lun] = s;
	return true;
}

/* As scsi_report_lun_scan(): the first unit that is refused ends the scan */
static void scsi_scan_host(struct Scsi_Host *h)
{
	for (int i = 0; i < UNITS && unit_add(i); i++)
		;
}

static int __maybe_unused scsi_add_device(struct Scsi_Host *h, u32 channel, u32 id, u64 lun)
{
	OK(!channel && !id);
	asked = lun;
	return (lun < UNITS && units[lun].host) || unit_add(lun) ? 0 : -ENODEV;
}

#include "ufs.h"

/* Which units are there after the driver's start, one bit each; all of them must be write protected */
static u32 units_after(int second)
{
	u32 there = 0;

	memset(units, 0, sizeof(units));
	second_unit = second;
	asked = -1;
	OK(ufshcd_add_lus(&ufs) == 0);
	for (int i = 0; i < UNITS; i++)
		if (units[i].host) {
			OK(units[i].no_write);
			there |= BIT(i);
		}
	return there;
}

static void test_ufs(void)
{
	static const u32 named[] = { 0, 1, 4, 7, 8, 0x81, 0xb0, 0xc4, ~0u };

	for (int i = 0; i < ARRAY_SIZE(named); i++)
		for (u64 lun = 0; lun < 0x10000; lun++)
			if (ufshcd_ro_lun_added(lun, named[i]) != (!lun || (lun == named[i] && lun <= 7))) {
				OK(0);
				return;
			}
	OK(1);

	OK(units_after(-1) == BIT(0) && asked == -1);           /* no property */
	OK(units_after(4) == (BIT(0) | BIT(4)));
	OK(units_after(1) == (BIT(0) | BIT(1)));                /* the scan has added it already */
	OK(units_after(7) == BIT(0) && asked == 7);             /* the storage has no such unit */
	OK(units_after(0) == BIT(0) && asked == -1);
	OK(units_after(8) == BIT(0) && asked == -1);
	OK(units_after(0xc4) == BIT(0) && asked == -1);         /* RPMB */
}

int main(void)
{
	test_panel();
	test_names();
	test_smmu();
	test_wdt();
	test_ufs();
	printf("cold-start: %d checks, %d failed\n", checks, fails);
	return fails != 0;
}
