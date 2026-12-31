/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * ppw_net.h on Winsock: the PC test backend. It runs the same ENet layer, matchmaking client
 * and ticket code as the Wii, so they can be tested against a local mm before the console.
 */
#define WIN32_LEAN_AND_MEAN
#define _CRT_RAND_S /* rand_s, for ppw_seed */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "ppw_net.h"

#pragma comment(lib, "ws2_32.lib")

static SOCKET sock = INVALID_SOCKET, sock2 = INVALID_SOCKET;
static uint16_t sock_port;
static uint32_t rng;

int ppw_net_init(void)
{
	WSADATA wsa;
	rng = (uint32_t)GetTickCount() ^ (uint32_t)GetCurrentProcessId() * 2654435761u;
	return WSAStartup(MAKEWORD(2, 2), &wsa) == 0 ? 0 : -1;
}

int ppw_net_ready(void) { return 1; }

void ppw_net_shutdown(void)
{
	ppw_sock_close();
	WSACleanup();
}

uint32_t ppw_time_ms(void) { return (uint32_t)GetTickCount64(); }

uint32_t ppw_random(void)
{
	/* xorshift32: enough for ports and ENet's connect IDs */
	rng ^= rng << 13;
	rng ^= rng >> 17;
	rng ^= rng << 5;
	return rng;
}

void *ppw_malloc(size_t size) { return malloc(size); }
void ppw_free(void *p) { free(p); }
void ppw_log(const char *text) { fprintf(stderr, "[ppw] %s\n", text); }

int ppw_resolve(const char *name, uint32_t *host)
{
	struct addrinfo hints = {0}, *res = NULL;
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_DGRAM;
	if (getaddrinfo(name, NULL, &hints, &res) != 0 || !res)
		return -1;
	*host = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
	freeaddrinfo(res);
	return 0;
}

uint32_t ppw_local_ip(void)
{
	/* The address a route to the internet leaves from (no packet is sent). */
	struct sockaddr_in to = {0}, me = {0};
	int len = sizeof(me);
	uint32_t ip = 0;
	SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
	if (s == INVALID_SOCKET)
		return 0;
	to.sin_family = AF_INET;
	to.sin_port = htons(53);
	inet_pton(AF_INET, "8.8.8.8", &to.sin_addr);
	if (connect(s, (struct sockaddr *)&to, sizeof(to)) == 0 && getsockname(s, (struct sockaddr *)&me, &len) == 0)
		ip = me.sin_addr.s_addr;
	closesocket(s);
	return ip;
}

static SOCKET open_on(uint16_t port, uint16_t *bound)
{
	struct sockaddr_in a = {0};
	u_long nonblocking = 1;
	int tries;

	for (tries = 0; tries < 15; ++tries) {
		uint16_t p = port ? port : (uint16_t)(41000 + ppw_random() % 10000);
		SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
		if (s == INVALID_SOCKET)
			return INVALID_SOCKET;
		a.sin_family = AF_INET;
		a.sin_addr.s_addr = INADDR_ANY;
		a.sin_port = htons(p);
		if (bind(s, (struct sockaddr *)&a, sizeof(a)) == 0) {
			/* A Windows UDP socket reports an ICMP port-unreachable as a recv error and can
			 * then stop delivering: turn that off, as the games do. */
			BOOL off = FALSE;
			DWORD ret = 0;
			WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &off, sizeof(off), NULL, 0, &ret, NULL, NULL);
			ioctlsocket(s, FIONBIO, &nonblocking);
			*bound = p;
			return s;
		}
		closesocket(s);
		if (port)
			return INVALID_SOCKET;
	}
	return INVALID_SOCKET;
}

int ppw_sock_open(uint16_t port)
{
	if (sock != INVALID_SOCKET)
		return (port == 0 || port == sock_port) ? 0 : -1;
	sock = open_on(port, &sock_port);
	return sock == INVALID_SOCKET ? -1 : 0;
}

int ppw_sock2_open(void)
{
	uint16_t unused;
	if (sock2 == INVALID_SOCKET)
		sock2 = open_on(0, &unused);
	return sock2 == INVALID_SOCKET ? -1 : 0;
}

int ppw_sock_is_open(void) { return sock != INVALID_SOCKET; }
uint16_t ppw_sock_port(void) { return sock_port; }

static int sendv_on(SOCKET sock, uint32_t host, uint16_t port, const PpwSlice *slices, int count)
{
	WSABUF bufs[8];
	struct sockaddr_in to = {0};
	DWORD sent = 0;
	int i;

	if (sock == INVALID_SOCKET || count > 8)
		return -1;
	for (i = 0; i < count; ++i) {
		bufs[i].buf = (char *)slices[i].data;
		bufs[i].len = slices[i].len;
	}
	to.sin_family = AF_INET;
	to.sin_addr.s_addr = host;
	to.sin_port = htons(port);
	if (WSASendTo(sock, bufs, (DWORD)count, &sent, 0, (struct sockaddr *)&to, sizeof(to), NULL, NULL) == SOCKET_ERROR)
		return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : -1;
	return (int)sent;
}

static int recv_on(SOCKET sock, uint32_t *host, uint16_t *port, void *buf, uint32_t cap)
{
	struct sockaddr_in from;
	int len = sizeof(from), n;

	if (sock == INVALID_SOCKET)
		return -1;
	n = recvfrom(sock, (char *)buf, (int)cap, 0, (struct sockaddr *)&from, &len);
	if (n == SOCKET_ERROR) {
		int e = WSAGetLastError();
		return (e == WSAEWOULDBLOCK || e == WSAECONNRESET || e == WSAEMSGSIZE) ? 0 : -1;
	}
	*host = from.sin_addr.s_addr;
	*port = ntohs(from.sin_port);
	return n;
}

int ppw_sock_sendv(uint32_t host, uint16_t port, const PpwSlice *slices, int count) { return sendv_on(sock, host, port, slices, count); }
int ppw_sock_recv(uint32_t *host, uint16_t *port, void *buf, uint32_t cap) { return recv_on(sock, host, port, buf, cap); }
int ppw_sock2_sendv(uint32_t host, uint16_t port, const PpwSlice *slices, int count) { return sendv_on(sock2, host, port, slices, count); }
int ppw_sock2_recv(uint32_t *host, uint16_t *port, void *buf, uint32_t cap) { return recv_on(sock2, host, port, buf, cap); }

void ppw_sock2_close(void)
{
	if (sock2 != INVALID_SOCKET)
		closesocket(sock2);
	sock2 = INVALID_SOCKET;
}

int ppw_sock_wait(uint32_t timeout_ms)
{
	fd_set r;
	struct timeval tv;
	if (sock == INVALID_SOCKET)
		return 0;
	FD_ZERO(&r);
	FD_SET(sock, &r);
	tv.tv_sec = (long)(timeout_ms / 1000);
	tv.tv_usec = (long)(timeout_ms % 1000) * 1000;
	return select(0, &r, NULL, NULL, &tv) > 0;
}

void ppw_sock_flush(void)
{
	char buf[1500];
	uint32_t h;
	uint16_t p;
	while (ppw_sock_recv(&h, &p, buf, sizeof(buf)) > 0)
		;
}

void ppw_sock_close(void)
{
	if (sock != INVALID_SOCKET)
		closesocket(sock);
	sock = INVALID_SOCKET;
	sock_port = 0;
}

/* The PC's socket never blocks, so the match calls are the plain ones. */
static PpwFastStats fast;

int ppw_fast_send(uint32_t host, uint16_t port, const void *data, uint32_t len)
{
	PpwSlice s = {data, len};
	int r = ppw_sock_sendv(host, port, &s, 1);
	if (r <= 0) {
		++fast.send_errors;
		fast.last_error = r;
		return -1;
	}
	++fast.sent;
	return 0;
}

int ppw_fast_recv(uint32_t *host, uint16_t *port, void *buf, uint32_t cap)
{
	int r = ppw_sock_recv(host, port, buf, cap);
	if (r > 0)
		++fast.received;
	else if (r < 0)
		++fast.recv_errors;
	return r;
}

void ppw_fast_reset(void) { ppw_sock_flush(); }

void ppw_fast_stats(PpwFastStats *out) { *out = fast; }

/* ---- the Ranked reports' worker (ppw_net.h): a Windows thread, so the PC tests run the threads as
 * the Wii does */

static CRITICAL_SECTION worker_lock;
static volatile LONG worker_up;
static void (*volatile worker_steps[2])(uint32_t now_ms);
static volatile LONG worker_count;

static DWORD WINAPI worker_main(LPVOID arg)
{
	LONG i;
	(void)arg;
	for (;;) {
		for (i = 0; i < worker_count; ++i)
			worker_steps[i]((uint32_t)GetTickCount64());
		Sleep(4);
	}
}

int ppw_worker_start(void (*step)(uint32_t now_ms))
{
	HANDLE t;
	if (worker_up) {
		if (worker_count >= 2)
			return -1;
		worker_steps[worker_count] = step;
		InterlockedIncrement(&worker_count);
		return 0;
	}
	InitializeCriticalSection(&worker_lock);
	worker_steps[0] = step;
	worker_count = 1;
	worker_up = 1;
	t = CreateThread(NULL, 0, worker_main, NULL, 0, NULL);
	if (!t) {
		worker_up = 0;
		return -1;
	}
	SetThreadPriority(t, THREAD_PRIORITY_LOWEST);
	CloseHandle(t);
	return 0;
}

void ppw_lock(void)
{
	if (worker_up)
		EnterCriticalSection(&worker_lock);
}

void ppw_unlock(void)
{
	if (worker_up)
		LeaveCriticalSection(&worker_lock);
}

void ppw_seed(uint8_t *out, uint32_t n)
{
	uint32_t i;
	for (i = 0; i < n; i += 4) {
		unsigned int v = 0;
		rand_s(&v);
		memcpy(out + i, &v, n - i < 4 ? n - i : 4);
	}
}

uint32_t ppw_unix_time(void) { return (uint32_t)time(NULL); }
int ppw_net_fd(void) { return -1; }
