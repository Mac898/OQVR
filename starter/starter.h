// SPDX-License-Identifier: GPL-3.0-or-later
// The parts of the starter (README.md). Everything is one static program.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// --- util.c
// A path; a test build (-DSTARTER_TEST) puts $STARTER_ROOT before it. Up to eight results stay valid.
const char *P(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));   // kernel log, or stderr outside pid 1
extern bool say_kmsg;
struct buf { uint8_t *p; size_t n; };
bool read_all(const char *path, size_t max, struct buf *out);           // false: unreadable, or longer than max
char *read_line(const char *path, char *out, size_t n);                 // the first line, "" when unreadable
bool read_num(const char *path, long *out);
bool put(const char *path, const char *text);                           // sysfs, configfs, or a file in RAM
bool save(const char *path, const void *p, size_t n);                   // a whole file in RAM
bool cmdline_word(const char *key, char *out, size_t n);                // KEY=value on the kernel command line
int run_wait(char *const argv[], int seconds);                          // exit status, or -1
void sha256_hex(const void *p, size_t n, char out[65]);
int open_partition(const char *name, uint64_t *size);                   // read only, found by its GPT name
long uptime_s(void);

// --- choice.c: the power-on choice, one field of `misc`
enum req { REQ_NONE, REQ_OURS, REQ_OTHER };
struct choice { enum req kind; int starts; char command[33], args[161]; };
#define STARTS_MAX 2    // failed starts in a row before Android gets the headset back
const char *choice_read(int fd, struct choice *c);                      // NULL, or why it cannot be read
const char *choice_write(const char *path, enum req want, int starts);  // NULL, or why nothing (certain) was written
int choice_main(int argc, char **argv);

// --- recovery.c: Android's own recovery, out of the image this one was made from
const char *recovery_start(char **argv, char **envp);                   // returns only when it cannot, nothing changed

// --- slot.c: a system image (tools/system-image.py), in a partition or a file
struct system { int fd; uint64_t size; char version[24], release[24]; struct buf manifest; };
const char *system_open(int fd, uint64_t size, struct system *s);
const char *system_part(struct system *s, const char *role, size_t max, struct buf *out);  // read and checked

// --- tree.c: this start's changes to Linux's device tree
struct range { uint64_t lo, hi; };
struct ranges { struct range *v; int n; };
struct tree_in {
	uint64_t initrd_len;
	struct ranges secure;
	const char *panel;              // the display panel's compatible
	int pack_age;                   // 0 to 4, or -1: not known
	bool storage_power_cycle;
	const char *bootargs;           // words to add, or NULL
};
const char *tree_build(const struct buf *in, const struct tree_in *w, struct buf *out);
const char *tree_keeps(const struct buf *tree, const struct ranges *r); // NULL: each lies in no-map memory

// --- secure.c: the loader and the list of secure memory
struct secure { struct ranges ranges, pools; };
void loaders_each(bool (*f)(const char *dir, void *arg), void *arg);    // stops at the first true
const char *loader_check(const char *dir);                              // NULL: the loader accepts this kernel
const char *loader_pick(char *dir, size_t n);                           // the first that does
const char *secure_list(const char *dir, struct secure *s);             // NULL: complete (it may be empty)
const char *loader_jump(const char *dir);                               // returns only when it did not jump

// --- display.c
const char *display_off(void);

// --- usb.c
#define USB_SELF "10.42.0.2"
#define USB_PC "10.42.0.1"
const char *usb_up(void);
int usb_listen(int port);

// --- power.c
struct battery { int percent, millivolt, milliamp, decicelsius; bool ok; };
void battery_read(struct battery *b);
bool gauge_ok(void);
#define NO_GAUGE "THE BATTERY GAUGE CANNOT BE READ: the starter does not switch off at a low or hot battery"
void fan_keep(void);                                                    // the fan may run while the display is off
void fan_run(bool on);                                                  // at full speed, or as the kernel wants it
bool charger_present(bool unknown);
void power_off(const char *why);
void restart(const char *why);

// --- report.c
void report(FILE *f);
void status(FILE *f);
bool panel_find(char *name, size_t n, char *compatible, size_t cn);

// --- main.c
struct conf { char mode[8], misc[64], system[2][64]; };
extern struct conf conf;
#define RUN "/run/starter"
#define STAGE "/data/local/tmp"         // the only folder the loader reads from
