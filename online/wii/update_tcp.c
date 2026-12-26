/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * update_tcp.c: the updater's TCP socket (PPWUPD.rel only; update_tcp.h). It was ppw_net_wii.c's
 * until the updater became its own module: the main module
 * stays resident in the Network heap for the whole session, the updater does not, so the TCP code
 * left with it. It runs on the /dev/net/ip/top descriptor the updater opened for its own network
 * start at boot (update.cpp), passed to ppw_tcp_open.
 *
 * On the same device and ioctls as the main module's UDP socket: SOCKET with SOCK_STREAM, FCNTL
 * F_SETFL with IOS's non-blocking flag, CONNECT, and SENDTO/RECVFROM without an address (libogc
 * network_wii.c net_socket, net_fcntl, net_connect, net_send, net_recv; Dolphin IOS/Network/Socket.cpp).
 * Non-blocking, so every request returns at once and the plain synchronous IOS_Ioctl(v) serves:
 * connect answers "in progress" and is asked again each frame until it answers "connected" (EISCONN)
 * or an error, as a BSD socket is. Error numbers are IOS's (Dolphin IOS/Network/Socket.h: EAGAIN 6,
 * EALREADY 7, EINPROGRESS 26, EISCONN 30); -11 and -35 are what a Dolphin on another host has
 * reported for EAGAIN (ppw_net_wii.c ppw_fast_recv). Request layouts and the cache handling are
 * ppw_net_wii.c's: IOS reads and writes memory directly, so requests are flushed from the cache
 * before, and what IOS wrote is dropped from it (dcbi; every buffer is whole 32-byte lines of its own)
 * after. A sendto with flags 0: real IOS refuses SO_MSG_NONBLOCK there (-63).
 */
#include <stdint.h>
#include <string.h>
#include "update_tcp.h"

typedef struct {
	uint8_t len;
	uint8_t family;
	uint16_t port;
	uint32_t addr;
} SoAddr;

typedef struct {
	void *data;
	uint32_t len;
} IoVec;

int IOS_Ioctl(int fd, uint32_t cmd, void *in, uint32_t in_len, void *out, uint32_t out_len);
int IOS_Ioctlv(int fd, uint32_t cmd, uint32_t n_in, uint32_t n_out, IoVec *vec);
void DCFlushRange(void *p, uint32_t len);

#define IOCTL_SO_CLOSE 0x03
#define IOCTL_SO_CONNECT 0x04
#define IOCTL_SO_FCNTL 0x05
#define IOCTLV_SO_RECVFROM 0x0C
#define IOCTLV_SO_SENDTO 0x0D
#define IOCTL_SO_SOCKET 0x0F
#define SO_AF_INET 2
#define SO_SOCK_STREAM 1
#define SO_MSG_NONBLOCK 0x04
#define SO_F_SETFL 4
#define SO_O_NONBLOCK 0x04
#define SO_EAGAIN 6
#define SO_EALREADY 7
#define SO_EINPROGRESS 26
#define SO_EISCONN 30

int ppw_tcp_rc;

static int fd = -1;
/* two connections (ppw_tcp_select): the Ranked reports' and the mirror's */
static int tcps[2] = {-1, -1};
static int tcp_states[2]; /* 0 connecting, 1 connected, -1 failed */
static SoAddr tcp_tos[2];
static int cur;
#define tcp tcps[cur]
#define tcp_state tcp_states[cur]
#define tcp_to tcp_tos[cur]

void ppw_tcp_select(int which) { cur = which & 1; }

static void cache_drop(void *p, uint32_t len)
{
	uint8_t *a = (uint8_t *)((uintptr_t)p & ~(uintptr_t)31), *end = (uint8_t *)p + len;
	for (; a < end; a += 32)
		__asm__ volatile("dcbi 0, %0" ::"r"(a) : "memory");
	__asm__ volatile("sync" ::: "memory");
}

static int would_block(int r) { return r == -SO_EAGAIN || r == -11 || r == -35; }

static int failed(int r)
{
	ppw_tcp_rc = r;
	return -1;
}

static int tcp_connect_call(void)
{
	static uint32_t p[16] __attribute__((aligned(32))); /* {socket, has_addr, addr[28]} */
	memset(p, 0, sizeof(p));
	p[0] = (uint32_t)tcp;
	p[1] = 1;
	memcpy(&p[2], &tcp_to, sizeof(tcp_to));
	DCFlushRange(p, sizeof(p));
	return IOS_Ioctl(fd, IOCTL_SO_CONNECT, p, 36, 0, 0);
}

int ppw_tcp_open(int top_fd, uint32_t host, uint16_t port)
{
	static uint32_t p[8] __attribute__((aligned(32)));
	int r;
	ppw_tcp_close();
	if (top_fd < 0)
		return failed(0);
	fd = top_fd;
	p[0] = SO_AF_INET;
	p[1] = SO_SOCK_STREAM;
	p[2] = 0;
	DCFlushRange(p, sizeof(p));
	tcp = IOS_Ioctl(fd, IOCTL_SO_SOCKET, p, 12, 0, 0);
	if (tcp < 0) {
		r = tcp;
		tcp = -1;
		return failed(r);
	}
	p[0] = (uint32_t)tcp;
	p[1] = SO_F_SETFL;
	p[2] = SO_O_NONBLOCK;
	DCFlushRange(p, sizeof(p));
	r = IOS_Ioctl(fd, IOCTL_SO_FCNTL, p, 12, 0, 0);
	if (r < 0) {
		ppw_tcp_close();
		return failed(r);
	}
	tcp_to.len = 8;
	tcp_to.family = SO_AF_INET;
	tcp_to.port = port;
	tcp_to.addr = host;
	tcp_state = 0;
	r = tcp_connect_call();
	if (r == 0 || r == -SO_EISCONN) {
		tcp_state = 1;
	} else if (r != -SO_EINPROGRESS && r != -SO_EALREADY && !would_block(r)) {
		ppw_tcp_close();
		return failed(r);
	}
	return 0;
}

int ppw_tcp_connected(void)
{
	int r;
	if (tcp < 0)
		return -1;
	if (tcp_state != 0)
		return tcp_state;
	r = tcp_connect_call();
	if (r == 0 || r == -SO_EISCONN) {
		tcp_state = 1;
	} else if (r != -SO_EINPROGRESS && r != -SO_EALREADY && !would_block(r)) {
		ppw_tcp_rc = r;
		tcp_state = -1;
	}
	return tcp_state;
}

int ppw_tcp_send(const void *data, uint32_t len)
{
	static uint8_t buf[512] __attribute__((aligned(32)));
	static uint32_t p[16] __attribute__((aligned(32))); /* {socket, flags, has_destaddr, addr[28]} */
	static IoVec vec[2] __attribute__((aligned(32)));
	int r;
	if (tcp < 0 || tcp_state != 1)
		return -1;
	if (len > sizeof(buf))
		len = sizeof(buf);
	memcpy(buf, data, len);
	memset(p, 0, sizeof(p));
	p[0] = (uint32_t)tcp;
	vec[0].data = buf;
	vec[0].len = len;
	vec[1].data = p;
	vec[1].len = 40;
	DCFlushRange(buf, sizeof(buf));
	DCFlushRange(p, sizeof(p));
	DCFlushRange(vec, sizeof(vec));
	r = IOS_Ioctlv(fd, IOCTLV_SO_SENDTO, 2, 0, vec);
	if (would_block(r))
		return 0;
	return r < 0 ? failed(r) : r;
}

int ppw_tcp_recv(void *out, uint32_t cap)
{
	static uint8_t data[2048] __attribute__((aligned(32)));
	static uint32_t p[8] __attribute__((aligned(32))); /* {socket, flags} */
	static IoVec vec[3] __attribute__((aligned(32)));
	int r;
	if (tcp < 0 || tcp_state != 1)
		return -1;
	p[0] = (uint32_t)tcp;
	p[1] = SO_MSG_NONBLOCK;
	vec[0].data = p;
	vec[0].len = 8;
	vec[1].data = data;
	vec[1].len = cap < sizeof(data) ? cap : sizeof(data);
	vec[2].data = 0; /* no source address (libogc net_recv) */
	vec[2].len = 0;
	DCFlushRange(p, sizeof(p));
	DCFlushRange(data, sizeof(data));
	DCFlushRange(vec, sizeof(vec));
	r = IOS_Ioctlv(fd, IOCTLV_SO_RECVFROM, 1, 2, vec);
	if (r > 0) {
		cache_drop(data, (uint32_t)r);
		memcpy(out, data, (uint32_t)r);
		return r;
	}
	if (r == 0)
		return -2; /* the other end closed */
	if (would_block(r))
		return 0;
	return failed(r);
}

void ppw_tcp_close(void)
{
	static uint32_t p[8] __attribute__((aligned(32)));
	if (tcp >= 0) {
		p[0] = (uint32_t)tcp;
		DCFlushRange(p, sizeof(p));
		IOS_Ioctl(fd, IOCTL_SO_CLOSE, p, 4, 0, 0);
	}
	tcp = -1;
	tcp_state = -1;
}
