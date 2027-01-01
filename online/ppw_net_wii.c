/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * * ppw_net.h on a Wii inside Brawl, talking to IOS's socket driver (/dev/net/ip/top) directly
 * through the game's IOS_Open/IOS_Ioctl/IOS_Ioctlv, as libogc and SlippWii do. Not through Brawl's
 * SO library: started under P+ (by us, or by Brawl's own "Play Online"), its IPC reply callback
 * jumps to garbage (crash, LR 0x80211db8 in the IPC code, seen twice on our test Wii).
 *
 * The start-up (NWC24 start, SO start (async), wait for an address) runs one step per frame from
 * the main loop. It needs the game on IOS56: on IOS58 the SO start's reply crashes the game. Sockets
 * are used with synchronous requests; recvfrom with SO_MSG_NONBLOCK (IOS's 0x04, Dolphin
 * IOS/Network/Socket.h), sendto with flags 0 (real IOS rejects 0x04 there, -63). Request
 * layouts: Dolphin IOS/Network/Socket.cpp (SENDTO, RECVFROM) and SlippWii kernel/net.h (BIND,
 * SOCKET, ioctl numbers from libogc network_wii.c). The socket address is IOS's
 * {u8 len, u8 family, u16 port, u32 addr}, big-endian like the rest of the Wii.
 */
#include <stdint.h>
#include <string.h>
#include "ppw_net.h"

typedef struct {
	uint8_t len;
	uint8_t family;
	uint16_t port;
	uint32_t addr;
} SoAddr;

#define SO_AF_INET 2
#define SO_SOCK_DGRAM 2
#define SO_MSG_PEEK 0x02
#define SO_MSG_NONBLOCK 0x04

typedef struct {
	void *data;
	uint32_t len;
} IoVec;

int IOS_Open(const char *path, uint32_t mode);
int IOS_Close(int fd);
int IOS_Ioctl(int fd, uint32_t cmd, void *in, uint32_t in_len, void *out, uint32_t out_len);
int IOS_Ioctlv(int fd, uint32_t cmd, uint32_t n_in, uint32_t n_out, IoVec *vec);
void DCFlushRange(void *p, uint32_t len);
void OSSleepTicks(int64_t ticks);

#define IOCTL_SO_BIND 0x02
#define IOCTL_SO_CLOSE 0x03
#define IOCTLV_SO_RECVFROM 0x0C
#define IOCTLV_SO_SENDTO 0x0D
#define IOCTL_SO_SOCKET 0x0F
#define IOCTL_SO_GETHOSTID 0x10
#define IOCTL_SO_GETHOSTBYNAME 0x11
#define IOCTL_SO_STARTUP 0x1F
#define IOCTL_NWC24_STARTUP 0x06

/* IOS reads and writes memory directly: requests are flushed from the cache before, and what IOS
 * wrote is dropped from the cache (dcbi; the buffers are whole 32-byte lines of their own) after. */
static void cache_drop(void *p, uint32_t len)
{
	uint8_t *a = (uint8_t *)((uintptr_t)p & ~(uintptr_t)31), *end = (uint8_t *)p + len;
	for (; a < end; a += 32)
		__asm__ volatile("dcbi 0, %0" ::"r"(a) : "memory");
	__asm__ volatile("sync" ::: "memory");
}

static int top_fd = -1;
typedef struct OSThread OSThread;
int OSCreateThread(OSThread *thread, void *(*func)(void *), void *arg, void *stack_top, uint32_t stack_size,
                   int32_t priority, uint16_t attr);
int32_t OSResumeThread(OSThread *thread);
void OSInitMutex(void *mutex);
void OSLockMutex(void *mutex);
void OSUnlockMutex(void *mutex);
uint32_t OSGetTick(void);
void OSReport(const char *fmt, ...);

#define TICKS_PER_MS 60750u /* the Wii's timer: 243 MHz bus / 4 */

/* The online arena: ENet's hosts, peers and packets. Static, so nothing is taken from the game's
 * heaps. First fit with a header per block; adjacent free blocks merge on free. */
#define ARENA_SIZE (48 * 1024)
typedef struct Block {
	uint32_t size; /* bytes after the header */
	uint32_t used;
} Block;
static uint8_t *arena; /* from the game's Network heap (setup()), as PPS1 takes its buffers */
static uint32_t arena_used, arena_peak, arena_fails; /* bytes with block headers; refused allocations */
static int arena_ready;

static volatile int net_state; /* 0 starting / not started, 1 up, -1 failed */
static int sock = -1, sock2 = -1;
static uint16_t sock_port;
static uint32_t rng = 0x9E3779B9u;
static uint32_t last_tick, ms_now, tick_rem;

/* The log the plugin writes to the SD card (and OSReport, for Dolphin's log). */
#define LOG_SIZE 4096
static char *log_buf;
#define STACK_SIZE 0x4000
static uint8_t *start_stack;
static uint32_t log_len;

/* The plugin's big buffers live in the game's Network heap, not in the plugin: a plugin with a
 * large .bss froze P+ at boot on our test Wii (PPS1, with 1.4 KB, loads fine). Taken on first use,
 * after boot. */
typedef void *(*HeapAllocFn)(int heap, uint32_t size);
#define HEAP_ALLOC ((HeapAllocFn)0x800249E4) /* gfHeapManager::alloc(HeapType, u32) */
#define HEAP_NETWORK 6
typedef void (*HeapFreeFn)(void *p);
#define HEAP_FREE ((HeapFreeFn)0x80024A4C) /* gfHeapManager::free */
static int setup(void)
{
	static int done;
	uint8_t *block;
	if (done)
		return done > 0;
	block = HEAP_ALLOC(HEAP_NETWORK, ARENA_SIZE + LOG_SIZE + STACK_SIZE + 32);
	if (!block) {
		done = -1;
		OSReport("[ppw] no room in the Network heap\n");
		return 0;
	}
	block = (uint8_t *)(((uintptr_t)block + 31) & ~(uintptr_t)31);
	arena = block;
	log_buf = (char *)block + ARENA_SIZE;
	start_stack = block + ARENA_SIZE + LOG_SIZE;
	log_buf[0] = '\0';
	done = 1;
	return 1;
}

/* The online arena's use: now and its peak in bytes (with block headers), its size, refused allocations. */
void ppw_wii_arena(uint32_t out[4])
{
	out[0] = arena_used;
	out[1] = arena_peak;
	out[2] = ARENA_SIZE;
	out[3] = arena_fails;
}

const char *ppw_wii_log(uint32_t *len)
{
	*len = log_len;
	return log_buf ? log_buf : "";
}

/* Full: the older half goes (from a line's start), so the log always ends with the newest lines. */
static void log_append(const char *t)
{
	while (*t) {
		if (log_len + 2 >= LOG_SIZE) {
			uint32_t cut = LOG_SIZE / 2, i;
			while (cut < log_len && log_buf[cut - 1] != '\n')
				++cut;
			for (i = cut; i < log_len; ++i)
				log_buf[i - cut] = log_buf[i];
			log_len -= cut;
		}
		log_buf[log_len++] = *t++;
	}
}

static void u32_text(uint32_t v, char *out)
{
	char t[11];
	int n = 0, i = 0;
	do {
		t[n++] = (char)('0' + v % 10);
		v /= 10;
	} while (v);
	while (n)
		out[i++] = t[--n];
	out[i] = '\0';
}

void ppw_log(const char *text)
{
	char ms[12];
	if (!setup()) {
		OSReport("[ppw] %s\n", text);
		return;
	}
	u32_text(ppw_time_ms(), ms);
	log_append(ms);
	log_append(" ms  ");
	log_append(text);
	log_append("\n");
	log_buf[log_len] = '\0';
	OSReport("[ppw] %s\n", text);
}

/* The entropy pool (ppw_seed): time base readings, each rotated into the word it lands on, so earlier
 * readings stay in. Fed at every ppw_time_ms (the game thread asks it at many points of every frame,
 * whose times jitter with the game's work and IOS's replies), every datagram received and every
 * asynchronous IOS reply. The low bits of a 60.75 MHz counter at those moments are not visible to
 * anyone on the network. Written without a lock (also from IOS's reply callbacks): a lost or torn
 * update only loses that reading. */
static uint32_t pool[32], pool_n;

static void stir(uint32_t v)
{
	uint32_t i = pool_n++ & 31;
	pool[i] = (pool[i] << 7 | pool[i] >> 25) ^ v ^ OSGetTick();
}

void ppw_seed(uint8_t *out, uint32_t n)
{
	uint32_t i;
	stir(n);
	for (i = 0; i < n; ++i)
		out[i] = (uint8_t)(pool[(i >> 2) & 31] >> ((i & 3) * 8)); /* past 128 bytes the pool repeats */
}

/* The time base: ticks since 2000-01-01 in the console's local time (set at boot from the RTC).
 * Seconds = ticks / 60,750,000, done as (ticks >> 25) * 2^25 / 60,750,000 with a 32x32 multiply's high
 * word (no 64-bit division on the Wii's libc): to the second for a century. */
uint32_t ppw_unix_time(void)
{
	uint32_t hi, lo, hi2;
	do {
		__asm__ volatile("mftbu %0" : "=r"(hi));
		__asm__ volatile("mftb %0" : "=r"(lo));
		__asm__ volatile("mftbu %0" : "=r"(hi2));
	} while (hi != hi2);
	/* 2^57 / 60,750,000 = 2,372,227,905.6 */
	return (uint32_t)(((uint64_t)(hi << 7 | lo >> 25) * 2372227906u) >> 32) + 946684800u;
}

uint32_t ppw_time_ms(void)
{
	uint32_t t = OSGetTick(), d;
	stir(t);
	if (!last_tick)
		last_tick = t;
	d = t - last_tick + tick_rem;
	last_tick = t;
	ms_now += d / TICKS_PER_MS;
	tick_rem = d % TICKS_PER_MS;
	return ms_now;
}

uint32_t ppw_random(void)
{
	rng ^= OSGetTick();
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng;
}

void *ppw_malloc(size_t size)
{
	Block *b, *end;
	uint32_t need = ((uint32_t)size + 7u) & ~7u;

	if (!setup())
		return NULL;
	end = (Block *)(arena + ARENA_SIZE);
	b = (Block *)arena;

	if (!arena_ready) {
		b->size = ARENA_SIZE - sizeof(Block);
		b->used = 0;
		arena_ready = 1;
	}
	for (; b < end; b = (Block *)((uint8_t *)(b + 1) + b->size)) {
		if (b->used || b->size < need)
			continue;
		if (b->size >= need + sizeof(Block) + 16) {
			Block *rest = (Block *)((uint8_t *)(b + 1) + need);
			rest->size = b->size - need - sizeof(Block);
			rest->used = 0;
			b->size = need;
		}
		b->used = 1;
		arena_used += b->size + (uint32_t)sizeof(Block);
		if (arena_used > arena_peak)
			arena_peak = arena_used;
		return b + 1;
	}
	++arena_fails;
	ppw_log("arena full");
	return NULL;
}

void ppw_free(void *p)
{
	Block *b, *next, *end;
	if (!p || !arena)
		return;
	end = (Block *)(arena + ARENA_SIZE);
	((Block *)p - 1)->used = 0;
	arena_used -= ((Block *)p - 1)->size + (uint32_t)sizeof(Block);
	/* merge every run of free blocks */
	for (b = (Block *)arena; b < end; b = (Block *)((uint8_t *)(b + 1) + b->size)) {
		if (b->used)
			continue;
		next = (Block *)((uint8_t *)(b + 1) + b->size);
		while (next < end && !next->used) {
			b->size += sizeof(Block) + next->size;
			next = (Block *)((uint8_t *)(b + 1) + b->size);
		}
	}
}

/* The Ranked reports' worker (ppw_net.h), on the network start's 16 KB stack, which no thread used
 * since the start became a step per frame: priority 30 (0 is the highest, 31 the lowest), so it runs
 * only while every thread of the game waits (a frame's idle time) and never holds a frame. Its clock is
 * its own: ppw_time_ms keeps the game thread's. */
static uint8_t worker_thread[0x400] __attribute__((aligned(32))); /* OSThread is 0x318 bytes */
static uint32_t worker_mutex[8] __attribute__((aligned(32)));    /* OSMutex is 0x18 bytes */
static volatile int worker_up;
/* its jobs (the Ranked reports', the mirror's), each called every pass */
static void (*volatile worker_steps[2])(uint32_t now_ms);
static volatile int worker_count;

static void *worker_main(void *arg)
{
	uint32_t last = OSGetTick(), ms = 0, rem = 0;
	int i;
	(void)arg;
	for (;;) {
		uint32_t t = OSGetTick(), d = t - last + rem;
		last = t;
		ms += d / TICKS_PER_MS;
		rem = d % TICKS_PER_MS;
		for (i = 0; i < worker_count; ++i)
			worker_steps[i](ms);
		OSSleepTicks((int64_t)(4 * TICKS_PER_MS));
	}
	return 0;
}

int ppw_worker_start(void (*step)(uint32_t now_ms))
{
	if (worker_up) {
		/* a second job for the running thread */
		if (worker_count >= 2)
			return -1;
		worker_steps[worker_count] = step;
		++worker_count;
		return 0;
	}
	if (!setup())
		return -1;
	OSInitMutex(worker_mutex);
	worker_steps[0] = step;
	worker_count = 1;
	if (!OSCreateThread((OSThread *)worker_thread, worker_main, 0, start_stack + STACK_SIZE, STACK_SIZE, 30, 1))
		return -1;
	worker_up = 1;
	OSResumeThread((OSThread *)worker_thread);
	return 0;
}

void ppw_lock(void)
{
	if (worker_up)
		OSLockMutex(worker_mutex);
}

void ppw_unlock(void)
{
	if (worker_up)
		OSUnlockMutex(worker_mutex);
}

int ppw_net_fd(void) { return net_state == 1 ? top_fd : -1; }

/* What the start-up returned, for the SD log (OSReport shows nowhere on a real Wii). */
static volatile int so_init_rc, so_start_rc, so_waited_ms;
static volatile uint32_t so_host;

void ppw_wii_net_status(int *init_rc, int *start_rc, uint32_t *host, int *waited_ms)
{
	*init_rc = so_init_rc;
	*start_rc = so_start_rc;
	*host = so_host;
	*waited_ms = so_waited_ms;
}

static const char kd_path[32] __attribute__((aligned(32))) = "/dev/net/kd/request";
static const char top_path[32] __attribute__((aligned(32))) = "/dev/net/ip/top";

/* The start-up, one step per call of ppw_net_ready() (once per frame), each step logged before it
 * runs, so a crash names its step in the SD log. On the main thread: the SO start blocks the game
 * for as long as DHCP takes (seconds). NWC24 only when asked (ppw_wii_nwc24): Brawl's own
 * "Play Online" (which starts it) crashes the same way ours did. */
int ppw_wii_nwc24;
static int stage;
static uint32_t stage_since;

static void step_log(const char *what, int rc)
{
	char t[96], n[12];
	int i = 0, j = 0;
	while (what[i] && i < 70)
		t[j++] = what[i++];
	if (rc != 0x7fffffff) {
		t[j++] = ':';
		t[j++] = ' ';
		if (rc < 0) {
			t[j++] = '-';
			rc = -rc;
		}
		u32_text((uint32_t)rc, n);
		for (i = 0; n[i]; ++i)
			t[j++] = n[i];
	}
	t[j] = '\0';
	ppw_log(t);
}
#define NO_RC 0x7fffffff

typedef int (*ios_cb_t)(int, void *);
#define IOS_IoctlAsync ((int (*)(int, uint32_t, void *, uint32_t, void *, uint32_t, ios_cb_t, void *))0x80212C08)
static volatile int start_done, start_res;
static uint32_t start_req;
static int start_cb(int res, void *arg)
{
	(void)arg;
	__asm__ volatile("mtspr 1013,%0; isync" ::"r"(0)); /* clear the write watch before the request is freed */
	start_res = res;
	start_done = 1;
	return 0;
}

static void hex_log(const char *what, uint32_t v)
{
	char t[48];
	int i = 0, k;
	while (what[i] && i < 30) {
		t[i] = what[i];
		++i;
	}
	t[i++] = ' ';
	for (k = 28; k >= 0; k -= 4)
		t[i++] = "0123456789abcdef"[(v >> k) & 15];
	t[i] = '\0';
	ppw_log(t);
}

/* Each frame while the SO start is pending: log (on change) the request's callback word, cached and
 * uncached, and which 4 KB pages of the IPC buffer hold 0xCCCCCCCC words. */
static void watch_start(void)
{
	static uint32_t last_cb = 1, last_ucb = 1, last_sig = 1;
	char t[200];
	uint32_t cb = 0, ucb = 0, sig = 0, a;
	int j = 0, k;
	if (start_req) {
		cb = *(volatile uint32_t *)(start_req + 0x20);
		ucb = *(volatile uint32_t *)(start_req + 0x20 + 0x40000000); /* 0x9... -> 0xD... uncached */
	}
	for (a = 0x935E0000; a < 0x93600000; a += 0x1000) {
		uint32_t n = 0, b;
		for (b = a; b < a + 0x1000; b += 4)
			if (*(volatile uint32_t *)b == 0xCCCCCCCC)
				n++;
		if (n) {
			sig = sig * 31 + a + n;
			if (j < 180) {
				t[j++] = ' ';
				for (k = 16; k >= 12; k -= 4) /* page number within the buffer: 0x935E0..0x935FF */
					t[j++] = "0123456789abcdef"[(a >> k) & 15];
				t[j++] = ':';
				char n10[12];
				u32_text(n, n10);
				for (k = 0; n10[k]; ++k)
					t[j++] = n10[k];
			}
		}
	}
	t[j] = '\0';
	if (cb != last_cb || ucb != last_ucb || sig != last_sig) {
		hex_log("req cb", cb);
		hex_log("req cb uncached", ucb);
		step_log(j ? "0xCC pages (page:count):" : "0xCC pages: none", NO_RC);
		if (j)
			ppw_log(t);
		last_cb = cb;
		last_ucb = ucb;
		last_sig = sig;
	}
}

int ppw_net_init(void)
{
	if (!setup())
		return -1;
	stage = 0;
	stage_since = ppw_time_ms();
	return 0;
}

int ppw_net_ready(void)
{
	static uint8_t nwc[32] __attribute__((aligned(32)));
	int kd;

	if (net_state != 0)
		return net_state;
	switch (stage) {
	case 0:
		step_log("next: IOS_Open /dev/net/ip/top", NO_RC);
		stage = 1;
		return 0; /* the log is written between steps */
	case 1:
		top_fd = IOS_Open(top_path, 0);
		step_log("IOS_Open /dev/net/ip/top", top_fd);
		if (top_fd < 0) {
			so_start_rc = top_fd;
			return net_state = -1;
		}
		stage = ppw_wii_nwc24 ? 2 : 4;
		if (stage == 4)
			step_log("next: SO start (blocks while DHCP runs; NWC24 skipped)", NO_RC);
		else
			step_log("next: NWC24 start (/dev/net/kd/request)", NO_RC);
		return 0;
	case 2:
		kd = IOS_Open(kd_path, 0);
		step_log("IOS_Open /dev/net/kd/request", kd);
		if (kd >= 0) {
			DCFlushRange(nwc, sizeof(nwc));
			so_init_rc = IOS_Ioctl(kd, IOCTL_NWC24_STARTUP, 0, 0, nwc, sizeof(nwc));
			IOS_Close(kd);
			step_log("NWC24 start", so_init_rc);
		}
		step_log("next: SO start (blocks while DHCP runs)", NO_RC);
		stage = 4;
		return 0;
	case 4: {
		/* Async, so the game keeps running and we can watch the pending request each frame
		 * (the crash is its reply calling a callback of 0xCCCCCCCC). */
		uint32_t a;
		start_done = 0;
		so_start_rc = IOS_IoctlAsync(top_fd, IOCTL_SO_STARTUP, 0, 0, 0, 0, start_cb, 0);
		step_log("SO start sent (async)", so_start_rc);
		start_req = 0;
		for (a = 0x935E0000; a < 0x93600000; a += 0x20) {
			volatile uint32_t *r = (volatile uint32_t *)a;
			if (r[0] == 6 && r[2] == (uint32_t)top_fd && r[3] == IOCTL_SO_STARTUP && r[8] == (uint32_t)start_cb) {
				start_req = a;
				break;
			}
		}
		step_log("request at (hex below)", NO_RC);
		hex_log("req", start_req);
		/* Hardware write watch (DABR: BT|DW) on the callback double word: any CPU write to it now
		 * stops the game with a crash screen whose SRR0 is the writing instruction. */
		if (start_req) {
			__asm__ volatile("mtspr 1013,%0; isync" ::"r"((start_req + 0x20) | 6));
			step_log("write watch set on req+0x20", NO_RC);
		}
		stage = 6;
		stage_since = ppw_time_ms();
		return 0;
	}
	case 6:
		watch_start();
		if (start_done) {
			so_start_rc = start_res;
			step_log("SO start done", start_res);
			step_log("next: SO get host id, each frame for up to 30 s", NO_RC);
			stage = 5;
			stage_since = ppw_time_ms();
		} else if (ppw_time_ms() - stage_since > 60000) {
			step_log("SO start: no reply after 60 s", NO_RC);
			return net_state = -1;
		}
		return 0;
	default:
		so_host = (uint32_t)IOS_Ioctl(top_fd, IOCTL_SO_GETHOSTID, 0, 0, 0, 0);
		so_waited_ms = (int)(ppw_time_ms() - stage_since);
		if (so_host != 0) {
			step_log("SO get host id: got an address", NO_RC);
			return net_state = 1;
		}
		if (so_waited_ms > 30000) {
			step_log("SO get host id: still none after 30 s", NO_RC);
			return net_state = -1;
		}
		return 0;
	}
}


void ppw_net_shutdown(void) { ppw_sock_close(); }

/* IOS's gethostbyname (libogc net_gethostbyname, Dolphin's NetIPTopDevice::
 * HandleGetHostByNameRequest): in the name, out a 0x460-byte hostent whose h_addrtype (+8) and
 * h_length (+10) say IPv4 and whose first address is at +0x110, big-endian. The pointers in it are
 * IOS's, so they are not followed. Blocks until IOS answers (once, at the search's start). */
static int so_gethostbyname(const char *name, uint32_t *host)
{
	static char in[256] __attribute__((aligned(32)));
	static uint8_t out[0x460] __attribute__((aligned(32)));
	uint32_t n = (uint32_t)strlen(name) + 1;
	int r;
	if (n > sizeof(in) || net_state != 1 || top_fd < 0)
		return -1;
	memcpy(in, name, n);
	memset(out, 0, sizeof(out));
	DCFlushRange(in, sizeof(in));
	DCFlushRange(out, sizeof(out));
	r = IOS_Ioctl(top_fd, IOCTL_SO_GETHOSTBYNAME, in, n, out, sizeof(out));
	if (r < 0 || out[8] != 0 || out[9] != SO_AF_INET || out[10] != 0 || out[11] != 4)
		return -1;
	*host = (uint32_t)out[0x110] << 24 | (uint32_t)out[0x111] << 16 | (uint32_t)out[0x112] << 8 | out[0x113];
	return *host ? 0 : -1;
}

int ppw_resolve(const char *name, uint32_t *host)
{
	/* A dotted address, else a name for IOS's DNS. */
	uint32_t parts[4] = {0, 0, 0, 0};
	int i = 0;
	const char *c = name;
	for (; *c; ++c) {
		if (*c == '.') {
			if (++i > 3)
				return so_gethostbyname(name, host);
		} else if (*c >= '0' && *c <= '9') {
			parts[i] = parts[i] * 10 + (uint32_t)(*c - '0');
			if (parts[i] > 255)
				return so_gethostbyname(name, host);
		} else {
			return so_gethostbyname(name, host);
		}
	}
	if (i != 3)
		return so_gethostbyname(name, host);
	*host = parts[0] << 24 | parts[1] << 16 | parts[2] << 8 | parts[3]; /* big-endian: network order */
	return 0;
}

uint32_t ppw_local_ip(void) { return net_state == 1 ? so_host : 0; }

/* The start's state (1 up, 0 starting or not started, -1 failed), for PPS1's boot confirmation
 * (ppw_api.h PpwMain::netState). */
int ppw_wii_net_state(void) { return net_state; }

static int so_socket(void)
{
	static uint32_t p[8] __attribute__((aligned(32)));
	p[0] = SO_AF_INET;
	p[1] = SO_SOCK_DGRAM;
	p[2] = 0;
	DCFlushRange(p, sizeof(p));
	return IOS_Ioctl(top_fd, IOCTL_SO_SOCKET, p, 12, 0, 0);
}

static int so_bind(int s, uint16_t port)
{
	static uint32_t p[16] __attribute__((aligned(32))); /* {socket, has_name, name[28]} */
	SoAddr *a = (SoAddr *)&p[2];
	memset(p, 0, sizeof(p));
	p[0] = (uint32_t)s;
	p[1] = 1;
	a->len = 8;
	a->family = SO_AF_INET;
	a->port = port;
	a->addr = 0;
	DCFlushRange(p, sizeof(p));
	return IOS_Ioctl(top_fd, IOCTL_SO_BIND, p, 36, 0, 0);
}

static void so_close(int s)
{
	static uint32_t p[8] __attribute__((aligned(32)));
	p[0] = (uint32_t)s;
	DCFlushRange(p, sizeof(p));
	IOS_Ioctl(top_fd, IOCTL_SO_CLOSE, p, 4, 0, 0);
}

static int open_on(uint16_t port, uint16_t *bound)
{
	int tries;

	if (net_state != 1 || top_fd < 0)
		return -1;
	for (tries = 0; tries < 15; ++tries) {
		uint16_t p = port ? port : (uint16_t)(41000 + ppw_random() % 10000);
		int s = so_socket();
		if (s < 0)
			return -1;
		if (so_bind(s, p) >= 0) {
			*bound = p;
			return s;
		}
		so_close(s);
		if (port)
			return -1;
	}
	return -1;
}

int ppw_sock_open(uint16_t port)
{
	if (sock >= 0)
		return (port == 0 || port == sock_port) ? 0 : -1;
	sock = open_on(port, &sock_port);
	return sock < 0 ? -1 : 0;
}

int ppw_sock2_open(void)
{
	uint16_t unused;
	if (sock2 < 0)
		sock2 = open_on(0, &unused);
	return sock2 < 0 ? -1 : 0;
}

void ppw_sock2_close(void)
{
	if (sock2 >= 0)
		so_close(sock2);
	sock2 = -1;
}

int ppw_sock_is_open(void) { return sock >= 0; }
uint16_t ppw_sock_port(void) { return sock_port; }

static int sendv_on(int sock, uint32_t host, uint16_t port, const PpwSlice *slices, int count)
{
	static uint8_t buf[1504] __attribute__((aligned(32)));
	static uint32_t p[16] __attribute__((aligned(32))); /* {socket, flags, has_destaddr, addr[28]} */
	static IoVec vec[2] __attribute__((aligned(32)));
	SoAddr *to = (SoAddr *)&p[3];
	uint32_t len = 0;
	int i, r;

	if (sock < 0)
		return -1;
	for (i = 0; i < count; ++i) {
		if (len + slices[i].len > sizeof(buf))
			return -1;
		memcpy(buf + len, slices[i].data, slices[i].len);
		len += slices[i].len;
	}
	memset(p, 0, sizeof(p));
	p[0] = (uint32_t)sock;
	p[1] = 0; /* real IOS rejects SO_MSG_NONBLOCK on sendto with -63 EOPNOTSUPP (Dolphin accepts it) */
	p[2] = 1;
	to->len = 8;
	to->family = SO_AF_INET;
	to->port = port;
	to->addr = host;
	vec[0].data = buf;
	vec[0].len = len;
	vec[1].data = p;
	vec[1].len = 40;
	DCFlushRange(buf, sizeof(buf));
	DCFlushRange(p, sizeof(p));
	DCFlushRange(vec, sizeof(vec));
	r = IOS_Ioctlv(top_fd, IOCTLV_SO_SENDTO, 2, 0, vec);
	{
		static int logged;
		if (logged < 8) {
			++logged;
			step_log(len == 0 ? "sendto (empty)" : "sendto result (bytes, or IOS error)", r);
		}
	}
	if (r < 0)
		return 0; /* ENet resends; a send error here is treated as a full buffer */
	return r;
}

static int recv_on(int sock, uint32_t *host, uint16_t *port, void *buf, uint32_t cap)
{
	static uint8_t data[1504] __attribute__((aligned(32)));
	static uint32_t p[8] __attribute__((aligned(32)));    /* {socket, flags} */
	static SoAddr from[4] __attribute__((aligned(32)));   /* one line of its own */
	static IoVec vec[3] __attribute__((aligned(32)));
	int r;

	if (sock < 0)
		return -1;
	p[0] = (uint32_t)sock;
	p[1] = SO_MSG_NONBLOCK;
	memset(from, 0, sizeof(from));
	from[0].len = 8;
	from[0].family = SO_AF_INET;
	vec[0].data = p;
	vec[0].len = 8;
	vec[1].data = data;
	vec[1].len = cap < sizeof(data) ? cap : sizeof(data);
	vec[2].data = from;
	vec[2].len = 8;
	DCFlushRange(p, sizeof(p));
	DCFlushRange(data, sizeof(data));
	DCFlushRange(from, sizeof(from));
	DCFlushRange(vec, sizeof(vec));
	r = IOS_Ioctlv(top_fd, IOCTLV_SO_RECVFROM, 1, 2, vec);
	{
		static int last = 1, changes;
		if (r != last && (r <= 0 || last <= 0) && changes < 12) { /* log each change between data / none / error */
			++changes;
			last = r;
			step_log("recvfrom result changed to", r);
		}
	}
	if (r <= 0)
		return 0; /* nothing waiting (or an error: ENet's timeouts deal with a dead socket) */
	cache_drop(data, (uint32_t)r);
	cache_drop(from, sizeof(from));
	stir(from[0].addr ^ (uint32_t)from[0].port << 16 ^ (uint32_t)r);
	memcpy(buf, data, (uint32_t)r);
	*host = from[0].addr;
	*port = from[0].port;
	return r;
}

int ppw_sock_sendv(uint32_t host, uint16_t port, const PpwSlice *slices, int count) { return sendv_on(sock, host, port, slices, count); }
int ppw_sock_recv(uint32_t *host, uint16_t *port, void *buf, uint32_t cap) { return recv_on(sock, host, port, buf, cap); }
int ppw_sock2_sendv(uint32_t host, uint16_t port, const PpwSlice *slices, int count) { return sendv_on(sock2, host, port, slices, count); }
int ppw_sock2_recv(uint32_t *host, uint16_t *port, void *buf, uint32_t cap) { return recv_on(sock2, host, port, buf, cap); }

int ppw_sock_wait(uint32_t timeout_ms)
{
	/* ENet only waits with a timeout of 0 here (mm.c and p2p.c poll each frame). */
	(void)timeout_ms;
	return 0;
}

void ppw_sock_flush(void)
{
	static uint8_t b[1504];
	uint32_t h;
	uint16_t p;
	int n = 0;
	while (n++ < 64 && ppw_sock_recv(&h, &p, b, sizeof(b)) > 0)
		;
}

void ppw_sock_close(void)
{
	if (sock >= 0)
		so_close(sock);
	sock = -1;
	sock_port = 0;
}

/* In a match: the same requests, sent to IOS asynchronously so a slow reply never holds a frame
 * (stage S1). Each slot is one request with its own buffers, every one in
 * 32-byte cache lines of its own; the flags the IPC callback sets are kept apart from them, since
 * dropping a buffer from the cache would drop a flag sharing its line. recvfrom stays non-blocking:
 * a blocking request left waiting in IOS might stall the sends queued behind it. IOS_IoctlvAsync
 * is the function before IOS_Ioctlv (OpenRVL ipcclt.c order), read in the game's memory in Dolphin. */
#define IOS_IoctlvAsync ((int (*)(int, uint32_t, uint32_t, uint32_t, IoVec *, ios_cb_t, void *))0x80212FAC)
#define FAST_SEND 4
#define FAST_RECV 4
typedef struct {
	uint8_t data[1504];      /* 47 lines */
	uint32_t p[16];          /* sendto {socket, flags, has_dest, addr[28]}; recvfrom {socket, flags} */
	SoAddr from[4];          /* recvfrom's source address, one line */
	IoVec vec[4];            /* one line */
} FastReq;
static FastReq fast_req[FAST_SEND + FAST_RECV] __attribute__((aligned(32)));
static volatile int fast_busy[FAST_SEND + FAST_RECV], fast_res[FAST_SEND + FAST_RECV];
static int fast_next_recv; /* the recv slot to read next: datagrams come out in the order asked */
static PpwFastStats fast;

static int fast_cb(int res, void *arg)
{
	fast_res[(int)(intptr_t)arg] = res;
	fast_busy[(int)(intptr_t)arg] = 0;
	stir((uint32_t)res);
	return 0;
}

static int fast_post(int i, uint32_t cmd, uint32_t n_in, uint32_t n_out)
{
	int r;
	DCFlushRange(&fast_req[i], sizeof(FastReq));
	fast_busy[i] = 1;
	r = IOS_IoctlvAsync(top_fd, cmd, n_in, n_out, fast_req[i].vec, fast_cb, (void *)(intptr_t)i);
	if (r < 0) {
		fast_busy[i] = 0;
		fast.last_error = r;
	}
	return r;
}

int ppw_fast_send(uint32_t host, uint16_t port, const void *data, uint32_t len)
{
	int i;
	FastReq *q;
	SoAddr *to;
	if (sock < 0 || len > sizeof(q->data))
		return -1;
	for (i = 0; i < FAST_SEND && fast_busy[i]; ++i)
		;
	if (i == FAST_SEND) {
		++fast.send_busy;
		return -1;
	}
	if (fast_res[i] < 0) { /* the last send from this slot failed */
		++fast.send_errors;
		fast.last_error = fast_res[i];
	}
	q = &fast_req[i];
	memcpy(q->data, data, len);
	memset(q->p, 0, sizeof(q->p));
	q->p[0] = (uint32_t)sock;
	q->p[2] = 1;
	to = (SoAddr *)&q->p[3];
	to->len = 8;
	to->family = SO_AF_INET;
	to->port = port;
	to->addr = host;
	q->vec[0].data = q->data;
	q->vec[0].len = len;
	q->vec[1].data = q->p;
	q->vec[1].len = 40;
	fast_res[i] = 0;
	if (fast_post(i, IOCTLV_SO_SENDTO, 2, 0) < 0) {
		++fast.send_errors;
		return -1;
	}
	++fast.sent;
	return 0;
}

static void fast_post_recv(int i)
{
	FastReq *q = &fast_req[i];
	q->p[0] = (uint32_t)sock;
	q->p[1] = SO_MSG_NONBLOCK;
	memset(q->from, 0, sizeof(q->from));
	q->from[0].len = 8;
	q->from[0].family = SO_AF_INET;
	q->vec[0].data = q->p;
	q->vec[0].len = 8;
	q->vec[1].data = q->data;
	q->vec[1].len = sizeof(q->data);
	q->vec[2].data = q->from;
	q->vec[2].len = 8;
	fast_res[i] = 0x7fffffff; /* not posted */
	if (fast_post(i, IOCTLV_SO_RECVFROM, 1, 2) >= 0)
		fast_res[i] = 0;
}

int ppw_fast_recv(uint32_t *host, uint16_t *port, void *buf, uint32_t cap)
{
	static int ready;
	int i, k;
	if (sock < 0)
		return -1;
	if (!ready) {
		for (i = FAST_SEND; i < FAST_SEND + FAST_RECV; ++i)
			fast_res[i] = 0x7fffffff;
		ready = 1;
	}
	for (i = FAST_SEND; i < FAST_SEND + FAST_RECV; ++i)
		if (!fast_busy[i] && fast_res[i] == 0x7fffffff) /* never posted, or the post failed */
			fast_post_recv(i);
	/* Read the slots in the order they were asked, while their requests are back. */
	for (k = 0; k < FAST_RECV; ++k) {
		int got, r = 0;
		i = FAST_SEND + fast_next_recv;
		if (fast_busy[i] || fast_res[i] == 0x7fffffff)
			return 0;
		got = fast_res[i];
		fast_next_recv = (fast_next_recv + 1) % FAST_RECV;
		if (got > 0) {
			FastReq *q = &fast_req[i];
			cache_drop(q->data, (uint32_t)got);
			cache_drop(q->from, sizeof(q->from));
			r = got < (int)cap ? got : (int)cap;
			memcpy(buf, q->data, (uint32_t)r);
			*host = q->from[0].addr;
			*port = q->from[0].port;
			++fast.received;
		} else if (got < 0 && got != -6 && got != -11 && got != -35) { /* EAGAIN as IOS or Dolphin report it */
			++fast.recv_errors;
			fast.last_error = got;
		}
		fast_post_recv(i);
		if (r > 0)
			return r;
	}
	return 0;
}

void ppw_fast_reset(void)
{
	uint32_t t0 = OSGetTick();
	int i;
	for (i = FAST_SEND; i < FAST_SEND + FAST_RECV; ++i) {
		while (fast_busy[i] && OSGetTick() - t0 < 50u * TICKS_PER_MS)
			OSSleepTicks((int64_t)TICKS_PER_MS);
		if (!fast_busy[i])
			fast_res[i] = 0x7fffffff;
	}
	fast_next_recv = 0;
	ppw_sock_flush(); /* (what IOS still holds) */
}

void ppw_fast_stats(PpwFastStats *out) { *out = fast; }
