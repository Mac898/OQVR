// SPDX-License-Identifier: GPL-2.0
/* The cases of run.sh, and the few kernel interfaces its functions use. */
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
#define __packed __attribute__((packed))
#define HZ 250
#define GFP_ATOMIC 0
#define GFP_KERNEL 0
#define EIO 5
#define ENOMEM 12
#define EACCES 13
#define EINVAL 22
#define EILSEQ 84
#define EMSGSIZE 90
#define ETIMEDOUT 110
#define __le16_to_cpu(x) (x)
#define cpu_to_le16(x) (x)
#define CONFIG_BT_HCIUART_QCA_DUMP 0	/* as in quest2-bt.config */
#define CONFIG_BT_QCA_FW_PIN 1
#define IS_ENABLED(x) (x)
#define time_before(a, b) ((long)((a) - (b)) < 0)
#define time_after(a, b) time_before(b, a)
#define HCI_CMD_TIMEOUT (2 * HZ)
#define CMD_TRANS_TIMEOUT (HZ / 10)
#define MEMDUMP_TIMEOUT (8 * HZ)
static unsigned long jiffies = -5000UL;	/* wraps during the run */

enum { HCI_COMMAND_PKT = 1, HCI_ACLDATA_PKT, HCI_SCODATA_PKT, HCI_EVENT_PKT, HCI_ISODATA_PKT };
#define HCI_COMMAND_HDR_SIZE 3
#define HCI_ACL_HDR_SIZE 4
#define HCI_SCO_HDR_SIZE 3
#define HCI_ISO_HDR_SIZE 4
#define HCI_EV_CMD_STATUS 0x0f
#define HCI_EV_HARDWARE_ERROR 0x10
#define HCI_EV_VENDOR 0xff
#define HCI_VENDOR_PKT 0xff
#define HCI_OP_NOP 0x0000
#define HCI_OP_RESET 0x0c03
#define HCI_OP_READ_BD_ADDR 0x1009
#define HCI_OP_DELETE_STORED_LINK_KEY 0x0c12
#define EDL_PATCH_CMD_OPCODE 0xfc00
#define EDL_PATCH_CMD_LEN 1
#define EDL_PATCH_VER_REQ_CMD 0x19
#define EDL_PATCH_TLV_REQ_CMD 0x1e
#define EDL_WRITE_BD_ADDR_OPCODE 0xfc14
#define QCA_PRE_SHUTDOWN_CMD 0xfc08
#define QCA_DISABLE_LOGGING 0xfc17
#define QCA_DISABLE_LOGGING_SUB_OP 0x14
#define QCA_BAUDRATE_3200000 17
#define hci_opcode_ogf(op) ((op) >> 10)
#define BIT(n) (1UL << (n))
#define GENMASK(h, l) (((1UL << ((h) - (l) + 1)) - 1) << (l))
#define ENOENT 2
#define IS_ERR(p) ((unsigned long)(p) > -4096UL)
#define ERR_PTR(e) ((void *)(long)(e))
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define get_unaligned_le16(p) ((u16)((p)[0] | (p)[1] << 8))
#define EXPORT_SYMBOL_GPL(x)

struct hci_command_hdr { u16 opcode; u8 plen; } __packed;
struct hci_event_hdr { u8 evt; u8 plen; } __packed;
struct hci_ev_cmd_status { u8 status; u8 ncmd; u16 opcode; } __packed;

#define HEADROOM 16
struct sk_buff { struct sk_buff *next; u8 *data; unsigned int len, expect; bool cloned; u8 type; u8 buf[2100]; };
#define hci_skb_pkt_type(skb) ((skb)->type)
#define hci_skb_expect(skb) ((skb)->expect)
#define skb_cloned(skb) ((skb)->cloned)
static int skbs;
static struct sk_buff *bt_skb_alloc(unsigned int len, int gfp)
{
	struct sk_buff *s = calloc(1, sizeof(*s));

	(void)gfp;
	s->data = s->buf + HEADROOM;
	skbs++;
	return len <= sizeof(s->buf) - HEADROOM ? s : NULL;
}
static int skb_tailroom(struct sk_buff *s) { return s->buf + sizeof(s->buf) - s->data - s->len; }
static void *skb_put(struct sk_buff *s, unsigned int n) { s->len += n; return s->data + s->len - n; }
static void *skb_push(struct sk_buff *s, unsigned int n) { s->len += n; return s->data -= n; }
static void skb_put_data(struct sk_buff *s, const void *d, unsigned int n) { memcpy(skb_put(s, n), d, n); }
static void kfree_skb(struct sk_buff *s) { if (s) { skbs--; free(s); } }
#define dev_kfree_skb_irq(s) kfree_skb(s)

struct sk_buff_head { struct sk_buff *first; };
static bool skb_queue_empty(struct sk_buff_head *q) { return !q->first; }
static void skb_queue_tail(struct sk_buff_head *q, struct sk_buff *s)
{
	struct sk_buff **p = &q->first;

	while (*p)
		p = &(*p)->next;
	s->next = NULL;
	*p = s;
}
static struct sk_buff *skb_dequeue(struct sk_buff_head *q)
{
	struct sk_buff *s = q->first;

	if (s)
		q->first = s->next;
	return s;
}
static void skb_queue_purge(struct sk_buff_head *q) { while (q->first) kfree_skb(skb_dequeue(q)); }
static int queued(struct sk_buff_head *q)
{
	int n = 0;

	for (struct sk_buff *s = q->first; s; s = s->next)
		n++;
	return n;
}

enum { QCA_IBS_DISABLED, QCA_DROP_VENDOR_EVENT, QCA_MEMDUMP_COLLECTION, QCA_HW_ERROR_EVENT, QCA_SSR_TRIGGERED,
       QCA_SETUP_ACTIVE, QCA_SUSPENDING, QCA_BT_OFF };
enum { QCA_MEMDUMP_IDLE, QCA_MEMDUMP_COLLECTING, QCA_MEMDUMP_COLLECTED, QCA_MEMDUMP_TIMEOUT };
enum { HCI_UART_PROTO_READY };
enum { HCI_IBS_TX_ASLEEP, HCI_IBS_TX_WAKING, HCI_IBS_TX_AWAKE };
enum { HCI_IBS_RX_ASLEEP, HCI_IBS_RX_AWAKE };
enum { HCI_IBS_TX_VOTE_CLOCK_OFF, HCI_IBS_RX_VOTE_CLOCK_OFF };
enum qca_btsoc_type { QCA_ROME, QCA_QCA6390, QCA_WCN3950, QCA_WCN3988, QCA_WCN3990, QCA_WCN3991, QCA_WCN3998, QCA_WCN6750,
		      QCA_WCN6855, QCA_WCN7850 };
#define HCI_QUIRK_NON_PERSISTENT_SETUP 0
struct hci_dev { struct hci_uart *hu; bool non_persistent; int dev; void *hw_error, *reset; };
struct qca_data {
	struct sk_buff_head txq, tx_wait_q, rx_memdump_q;
	struct sk_buff *rx_skb;
	unsigned long flags;
	int memdump_state, tx_ibs_state, drop_ev_comp, hci_memdump_lock, ctrl_memdump_evt, ctrl_memdump_timeout,
	    tx_idle_timer, tx_idle_delay, wake_retrans_timer, rx_ibs_state, hci_ibs_lock, ws_awake_device, ws_awake_rx,
	    ws_tx_vote_off, ws_rx_vote_off, *workqueue;
	void *qca_memdump;
	unsigned int restarts;
	unsigned long restart_since;
};
struct hci_uart { struct hci_dev *hdev; struct qca_data *priv; void *serdev; struct sk_buff *tx_skb;
		  unsigned long flags; int write_work; u8 alignment, padding; };
struct qca_power { void *pwrseq; };
struct qca_serdev { struct qca_power *bt_power; void *bt_en, *sw_ctrl; };
struct h4_recv_pkt { u8 type, hlen, loff, lsize; u16 maxlen; int (*recv)(struct hci_dev *, struct sk_buff *); };
struct firmware { int unused; };
static bool query_only, download_check;

static bool test_bit(int n, unsigned long *f) { return *f & BIT(n); }
static void set_bit(int n, unsigned long *f) { *f |= BIT(n); }
static void clear_bit(int n, unsigned long *f) { *f &= ~BIT(n); }
static bool test_and_set_bit(int n, unsigned long *f) { bool o = test_bit(n, f); set_bit(n, f); return o; }
static bool test_and_clear_bit(int n, unsigned long *f) { bool o = test_bit(n, f); clear_bit(n, f); return o; }

/* What the functions do to the rest of the kernel, recorded */
static struct { int dropped, off, preshut, resets, crashbufs, dumps, opens, closes, port, slept; char order[64]; bool stalled, open_fails; } got;
static struct sk_buff *up;		/* the last event passed to the core */
static char logged[200];
static void note(const char *s) { strncat(got.order, s, sizeof(got.order) - strlen(got.order) - 1); }
static void say(const char *f, ...)
{
	va_list a;

	va_start(a, f);
	vsnprintf(logged, sizeof(logged), f, a);
	va_end(a);
}
#define bt_dev_err(h, ...) say(__VA_ARGS__)
#define bt_dev_info(h, ...) say(__VA_ARGS__)
#define hci_get_drvdata(h) ((h)->hu)
#define hci_test_quirk(h, q) ((h)->non_persistent)
#define get_unaligned_be16(p) (((p)[0] << 8) | (p)[1])
#define mutex_lock(l) ((void)(l))
#define mutex_unlock(l) ((void)(l))
#define cancel_delayed_work(w) ((void)(w))
#define cancel_work_sync(w) ((void)(*(w) = 0))
#define queue_work(q, w) ((void)(q), *(w) = 1)
#define timer_delete_sync(t) ((void)(*(t) = 0))
#define spin_lock_irqsave(l, f) ((void)(l), (f) = 0)
#define spin_unlock_irqrestore(l, f) ((void)(l), (void)(f))
#define serial_clock_vote(v, hu) ((void)(hu))
#define pwrseq_power_off(p) ((void)(p), got.off++)
#define host_set_baudrate(hu, b) ((void)(hu))
#define qca_send_power_pulse(hu, on) ((void)(hu))
#define qca_regulator_disable(q) ((void)(q))
#define gpiod_set_value_cansleep(g, v) ((void)(g))
#define gpiod_get_value_cansleep(g) ((void)(g), 0)
#define bt_dev_dbg(h, ...) ((void)(h))
#define bt_dev_warn_ratelimited(h, ...) (got.dropped++, say(__VA_ARGS__))
#define BT_DBG(...) ((void)0)
#define BT_ERR(...) ((void)0)
#define complete(c) ((void)(c))
#define kfree(p) free(p)
#define hci_devcd_abort(h) ((void)(h))
#define msecs_to_jiffies(m) ((m) * HZ / 1000)
#define mod_timer(t, j) ((void)(j), *(t) = 1)
#define msleep(m) ((void)(m))
static void usleep_range(int a, int b) { (void)a; (void)b; got.slept++; jiffies++; }
static int hci_recv_frame(struct hci_dev *h, struct sk_buff *s) { (void)h; kfree_skb(up); up = s; return 0; }
static void hci_reset_dev(struct hci_dev *h) { (void)h; got.resets++; }
static void qca_send_crashbuffer(struct hci_uart *hu) { (void)hu; got.crashbufs++; }
static void qca_wait_for_dump_collection(struct hci_dev *h) { (void)h; }
static int qca_controller_memdump_event(struct hci_dev *h, struct sk_buff *s) { (void)h; got.dumps++; kfree_skb(s); return 0; }
static enum qca_btsoc_type qca_soc_type(struct hci_uart *hu) { (void)hu; return QCA_QCA6390; }
static void hci_uart_tx_wakeup(struct hci_uart *hu) { if (!got.stalled) skb_queue_purge(&hu->priv->txq); }
static void serdev_device_wait_until_sent(void *s, long t) { (void)s; (void)t; }
static int serdev_device_open(void *s) { (void)s; if (got.open_fails) return -EIO; got.opens++; got.port++; note("open "); return 0; }
static void serdev_device_close(void *s) { (void)s; got.closes++; got.port--; note("close "); }
static void serdev_device_write_flush(void *s) { (void)s; note(got.port == 1 ? "flush " : "FLUSH-CLOSED "); }
static void flush_work(int *w) { (void)w; note("work "); }

static struct qca_power power = { &power };
static struct qca_serdev serdev = { &power, NULL, NULL };
#define serdev_device_get_drvdata(s) ((void)(s), &serdev)
static void qca_send_pre_shutdown_cmd(struct hci_dev *h) { (void)h; got.preshut++; }
static int setup_result;
static int __qca_setup(struct hci_uart *hu) { set_bit(QCA_SSR_TRIGGERED, &hu->priv->flags); return setup_result; }
static int file_result;
static int request_firmware(const struct firmware **fw, const char *name, void *dev)
{
	(void)fw; (void)name; (void)dev;
	return file_result;
}
static bool qca_dump_wanted(struct hci_dev *hdev);
static void qca_power_shutdown(struct hci_uart *hu);
#include "qca.inc"

static struct hci_dev hdev;
static struct hci_uart hu;
static struct qca_data qca;
static int cases, fails;
static void ok(bool good, const char *what)
{
	cases++;
	fails += !good;
	printf("%s %s\n", good ? "ok" : "not ok", what);
}
static void fresh(void)
{
	kfree_skb(up);
	kfree_skb(hu.tx_skb);
	skb_queue_purge(&qca.txq);
	skb_queue_purge(&qca.tx_wait_q);
	kfree_skb(qca.rx_skb);
	up = NULL;
	memset(&got, 0, sizeof(got));
	memset(&qca, 0, sizeof(qca));
	hdev = (struct hci_dev){ .hu = &hu, .non_persistent = true };
	hu = (struct hci_uart){ .hdev = &hdev, .priv = &qca, .serdev = &hu };
	logged[0] = 0;
}
static bool passes(u16 op, int plen, const u8 *param)
{
	struct sk_buff *s = bt_skb_alloc(0, 0);
	u16 seen;
	bool r;

	skb_put_data(s, &op, 2);
	*(u8 *)skb_put(s, 1) = plen;
	skb_put_data(s, param, plen);
	hci_skb_pkt_type(s) = HCI_COMMAND_PKT;
	r = qca_frame_valid(s) && qca_cmd_allowed(&qca, s, &seen);
	kfree_skb(s);
	return r;
}
static void good_answer(const char *what, u16 op)
{
	struct hci_ev_cmd_status *st = up ? (void *)(up->data + 2) : NULL;
	char t[120];

	snprintf(t, sizeof(t), "%s is answered: unknown command", what);
	ok(got.dropped == 1 && st && up->len == 6 && up->type == HCI_EVENT_PKT && up->data[0] == 0x0f && up->data[1] == 4 &&
	   st->status == 0x01 && st->ncmd == 1 && st->opcode == op, t);
}
static void event(const void *d, int n)
{
	struct sk_buff *s = bt_skb_alloc(0, 0);

	skb_put_data(s, d, n);
	qca_recv_event(&hdev, s);
}

/* A packet from the core or a socket, as hci_send_frame() passes it on */
static void send(u8 type, const void *d, int n, bool cloned)
{
	struct sk_buff *s = bt_skb_alloc(0, 0);

	skb_put_data(s, d, n);
	hci_skb_pkt_type(s) = type;
	s->cloned = cloned;
	qca_enqueue(&hu, s);
}

/* The commands in what is queued for the port, read as the controller does: a type byte, a header, as many bytes as
 * it says, the next type byte. How many of them are not one of the four a running controller may get, or -1 if the
 * last packet is not complete (it would take its rest from the next write).
 */
static int bad_on_wire(int *commands)
{
	int bad = 0;

	for (struct sk_buff *s = qca.txq.first; s; s = s->next) {
		unsigned int i = 0, h, n;

		while (i < s->len) {
			const u8 *d = s->data + i;

			h = d[0] == 1 || d[0] == 3 ? 4 : d[0] == 2 || d[0] == 5 ? 5 : 1;
			if (i + h > s->len)
				return -1;
			n = h == 1 ? 0 : h == 4 ? d[3] : (d[3] | d[4] << 8) & (d[0] == 5 ? 0x3fff : 0xffff);
			if (d[0] == 1) {
				u16 op = d[1] | d[2] << 8;

				++*commands;
				bad += op == 0x0c0b || op == 0x0c11 || op == 0x0c12 ||
				       (op >> 10 == 0x3f && !(op == 0xfc00 && n == 1 && i + h < s->len && d[4] == 0x19) &&
					!(op == 0xfc08 && !n) && !(op == 0xfc14 && n == 6) && !(op == 0xfc17 && n == 2));
			}
			i += h + n;
		}
		if (i != s->len)
			return -1;
	}
	return bad;
}

static int answers;
static int rx_any(struct hci_dev *h, struct sk_buff *s) { (void)h; answers += s->type == HCI_EVENT_PKT; kfree_skb(s); return 0; }

/* Every packet type with every way its length can disagree with its header, and commands behind others */
static void framing(void)
{
	static const struct { u8 type; const char *why; u8 n, d[10]; } bad[] = {
		{ 1, "0xfc0b behind Read Local Version", 8, { 0x01, 0x10, 0, 1, 0x0b, 0xfc, 1, 0 } },
		{ 1, "0xfc0b behind the pre-shutdown command", 7, { 0x08, 0xfc, 0, 1, 0x0b, 0xfc, 0 } },
		{ 2, "0xfc0b behind an empty ACL packet", 8, { 1, 0, 0, 0, 1, 0x0b, 0xfc, 0 } },
		{ 3, "0xfc0b behind an empty SCO packet", 7, { 1, 0, 0, 1, 0x0b, 0xfc, 0 } },
		{ 5, "0xfc0b behind an empty ISO packet", 8, { 1, 0, 0, 0, 1, 0x0b, 0xfc, 0 } },
		{ 5, "an ISO length with a bit above its 14", 8, { 1, 0, 4, 0x40, 1, 0x0b, 0xfc, 0 } },
		{ 0xfd, "0xfc0b behind a sleep byte", 4, { 1, 0x0b, 0xfc, 0 } },
		{ 1, "a standard command shorter than its header says", 4, { 0x05, 0x14, 2, 0 } },
		{ 1, "a command without a whole header", 2, { 0x03, 0x0c } },
		{ 2, "an ACL packet without a whole header", 3, { 1, 0, 0 } },
	};
	int through = 0, commands = 0, wrong = 0, n;
	unsigned int seed = 1;
	char t[120];
	u8 d[32];

	for (n = 0; n < (int)(sizeof(bad) / sizeof(bad[0])); n++) {
		fresh();
		qca.tx_ibs_state = HCI_IBS_TX_AWAKE;
		send(bad[n].type, bad[n].d, bad[n].n, false);
		snprintf(t, sizeof(t), "dropped: %s", bad[n].why);
		ok(got.dropped == 1 && !queued(&qca.txq) && !up, t);
	}

	/* Random writes: lengths that fit half of the time, opcodes near the permitted ones */
	fresh();
	qca.tx_ibs_state = HCI_IBS_TX_AWAKE;
	for (n = 0; n < 2000000; n++) {
		static const u16 ops[] = { 0x0c03, 0x1001, 0x0c12, 0xfc00, 0xfc08, 0xfc0b, 0xfc14, 0xfc17, 0xfc48, 0xfc0c };
		int len, k;
		u8 type;

		for (k = 0; k < (int)sizeof(d); k++)
			d[k] = (seed = seed * 1103515245 + 12345) >> 16;
		type = d[31] % 6;
		len = d[30] % 24;
		if (type == 1) {
			d[0] = ops[d[29] % 10];
			d[1] = ops[d[29] % 10] >> 8;
		}
		if (d[28] & 1) {
			d[type == 2 || type == 5 ? 3 : 2] = 0;
			d[2] = len > 4 ? len - (type == 2 || type == 5 ? 4 : 3) : 0;
		}
		if (d[28] & 2 && len > 8) {
			d[4] = 1;
			d[5] = 0x0b;
			d[6] = 0xfc;
		}
		send(type, d, len, false);
		if (queued(&qca.txq)) {
			through++;
			wrong += bad_on_wire(&commands) != 0;
			skb_queue_purge(&qca.txq);
		}
	}
	printf("# %d random writes, %d passed on with %d commands\n", n, through, commands);
	ok(!wrong && through > 10000 && commands > 10000, "random writes: every packet and command in them was looked at");

	fresh();
	send(1, (const u8[]){ 0x0b, 0xfc, 1, 0 }, 4, false);
	ok(got.dropped == 1 && !up, "a raw vendor command is dropped without an answer: the core waits for another one");
	fresh();
	send(1, (const u8[]){ 0x11, 0x0c, 0 }, 3, true);
	good_answer("a queued command that is dropped", 0x0c11);
	fresh();
	send(1, (const u8[]){ 0x03, 0x0c, 0, 1 }, 4, true);
	good_answer("a queued command of the wrong length", 0x0c03);
}

/* The controller stops answering while the host's side sleeps: the usual way a dead one is noticed */
static void restart_asleep(void)
{
	static const u8 reset[] = { 0x03, 0x0c, 0 };

	fresh();
	send(1, reset, 3, true);
	ok(qca.tx_ibs_state == HCI_IBS_TX_WAKING && queued(&qca.tx_wait_q) == 1, "asleep: a command waits for the wake-up");
	qca.wake_retrans_timer = 1;		/* its work ran, no answer came */
	qca.rx_ibs_state = HCI_IBS_RX_AWAKE;
	qca_reset(&hdev);
	qca_hw_error(&hdev, 0);
	qca_power_off(&hdev);
	ok(got.off == 1 && !got.preshut && !queued(&qca.tx_wait_q) && !qca.wake_retrans_timer && !qca.ws_awake_device,
	   "the restart: powered off without a command, nothing kept or running");
	clear_bit(QCA_SSR_TRIGGERED, &qca.flags);	/* as a setup that succeeded leaves them */
	clear_bit(QCA_IBS_DISABLED, &qca.flags);
	for (int i = 0; i < 3; i++)
		send(1, reset, 3, true);
	ok(qca.ws_awake_device && qca.rx_ibs_state == HCI_IBS_RX_ASLEEP,
	   "after the restart: the first command wakes the new controller");
}

/* The controller is restarted in the middle of a packet it sends */
static void restart_half_packet(void)
{
	static const struct h4_recv_pkt pk[] = { { 2, 4, 2, 2, 2000, rx_any }, { 4, 2, 1, 1, 260, rx_any } };
	static const u8 half[45] = { 2, 1, 0x20, 0xf4, 1 };	/* 500 bytes announced, 40 there */
	static const u8 version[17] = { 4, 0xff, 14, 0, 0x19 };

	fresh();
	qca_port_open(&hu);
	qca.rx_skb = h4_recv_buf(&hu, NULL, half, sizeof(half), pk, 2);
	qca_port_close(&hu);
	qca_port_open(&hu);
	answers = 0;
	for (int i = 0; i < 4; i++)
		qca.rx_skb = h4_recv_buf(&hu, qca.rx_skb, version, sizeof(version), pk, 2);
	ok(answers == 4, "a half-received packet: the new controller's answers are whole");
	fresh();
	qca.rx_skb = bt_skb_alloc(0, 0);
	qca_port_close(&hu);
	ok(!qca.rx_skb && !got.closes, "also with the port closed already");
}

int main(void)
{
	static const u8 dump[] = { 0xff, 6, 0x01, 0x08, 0, 0, 0, 0 }, hwerr[] = { 0x10, 1, 0x42 };
	u8 p[256] = { 0 };
	const struct firmware *fw = NULL;
	unsigned int n, wrong;
	bool good;

	/* Every vendor opcode, every parameter length up to 8 and every first byte: only the reviewed forms pass */
	for (int setup = 0; setup < 2; setup++) {
		fresh();
		if (setup)
			set_bit(QCA_SETUP_ACTIVE, &qca.flags);
		n = wrong = 0;
		for (unsigned int op = 0xfc00; op <= 0xffff; op++)
			for (int len = 0; len <= 8; len++)
				for (int b = 0; b < (len ? 256 : 1); b++) {
					p[0] = b;
					good = (op == 0xfc00 && len == 1 && b == 0x19) ||
					       (op == 0xfc00 && len && b == 0x1e && setup) ||
					       (op == 0xfc14 && len == 6) ||
					       (op == 0xfc08 && !len) || (op == 0xfc17 && len == 2 && b == 0x14);
					wrong += passes(op, len, p) != good;
					n++;
				}
		printf("# %u vendor commands\n", n);
		ok(!wrong, setup ? "in a setup: the reviewed vendor commands and the download, nothing else"
				 : "outside a setup: the reviewed vendor commands, no download, nothing else");
	}
	fresh();
	n = 0;
	for (unsigned int op = 1; op < 0xfc00; op++)
		n += !passes(op, 0, p);
	ok(n == 3 && !passes(0x0c0b, 0, p) && !passes(0x0c11, 1, p) && !passes(0x0c12, 7, p),
	   "standard commands: only the three that change stored keys are dropped");
	query_only = true;
	p[0] = 0x19;
	ok(passes(0xfc00, 1, p) && !passes(0x0c03, 0, p) && !passes(0xfc48, 1, p), "query_only: the version request only");
	query_only = false;

	framing();
	restart_asleep();
	restart_half_packet();

	/* A setup that failed for good: no restart to wait for */
	fresh();
	setup_result = -EIO;
	qca_setup(&hu);
	good = !test_bit(QCA_SSR_TRIGGERED, &qca.flags);
	ok(good, "a setup that gave up leaves no restart behind for a system suspend to wait for");
	fresh();
	file_result = -ENOENT;
	good = qca_request_firmware(&hdev, &fw, "x") == -EACCES;
	file_result = 0;
	ok(good && !qca_request_firmware(&hdev, &fw, "x"), "only listed files: a missing one is no reason to go on without");

	/* A command timeout, then what the core does: the error event's callback */
	fresh();
	qca_reset(&hdev);
	qca_reset(&hdev);
	qca_hw_error(&hdev, 0);
	ok(got.resets == 1 && !got.crashbufs && qca.memdump_state != QCA_MEMDUMP_IDLE && qca.restarts == 1,
	   "timeouts: one restart, no crash bytes, no command before the power-off");
	event(hwerr, 3);
	event(dump, 8);
	ok(!up && got.resets == 1, "what the controller sends until its restart is dropped");
	fresh();
	event(dump, 8);
	ok(got.resets == 1 && !got.dumps && !up, "a dump the controller sends by itself: a restart, nothing kept");
	fresh();
	event(hwerr, 3);
	ok(up && !got.resets, "its error event goes to the core, which restarts it");
	fresh();
	set_bit(QCA_SETUP_ACTIVE, &qca.flags);
	event(hwerr, 3);
	ok(!up && !got.resets && test_bit(QCA_SSR_TRIGGERED, &qca.flags), "in a setup: left to the setup's retry");
	fresh();
	event(dump, 2);
	ok(up && !got.resets, "a two-byte vendor event is not read past its end");
	fresh();
	hdev.non_persistent = false;
	qca_reset(&hdev);
	ok(got.crashbufs == 1, "a controller that cannot be powered off is still restarted by its crash");

	/* The bound */
	fresh();
	for (int i = 0; i < 20; i++) {
		qca_hw_error(&hdev, 0);
		jiffies += (QCA_RESTART_WINDOW_SEC / QCA_RESTARTS_MAX + 1) * HZ;
	}
	ok(qca.restarts <= QCA_RESTARTS_MAX, "failures now and then never reach the limit");
	fresh();
	for (int i = 0; i <= QCA_RESTARTS_MAX; i++)
		qca_hw_error(&hdev, 0);
	good = qca.restarts > QCA_RESTARTS_MAX && qca_restart_window_open(&qca);
	jiffies += QCA_RESTART_WINDOW_SEC * HZ;
	ok(good && !qca_restart_window_open(&qca), "one more than the limit in a row: over it until the window ends");

	/* The port */
	fresh();
	good = !qca_port_open(&hu);
	hu.tx_skb = bt_skb_alloc(0, 0);
	qca_port_close(&hu);
	qca_port_close(&hu);
	ok(good && !hu.tx_skb && got.closes == 1 && !strcmp(got.order, "open work flush close "),
	   "close: the half-sent packet dropped, the port flushed first, never closed twice");
	got.open_fails = true;
	ok(qca_port_open(&hu) && !test_bit(HCI_UART_PROTO_READY, &hu.flags), "an open that fails leaves it marked closed");

	fresh();
	ok(!qca_set_baudrate(&hdev, 14) && !got.slept, "baud rate request sent");
	fresh();
	got.stalled = true;
	ok(qca_set_baudrate(&hdev, 14) == -ETIMEDOUT && got.slept <= 2 * HZ + 2, "a stalled controller: given up after 2 s");
	fresh();
	ok(!skbs, "no packet leaked");
	printf("# %d cases, %d failed\n", cases, fails);
	return fails != 0;
}
