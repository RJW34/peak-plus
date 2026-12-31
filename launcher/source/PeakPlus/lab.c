/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 RJW34
 *
 * lab.c: see lab.h. The PC sends one line at a time and gets one answer:
 *   PUT <size> <sha256> <path>, then the bytes   OK, once they are on the card with that hash
 *   GET <path>                                   OK <size>, then the bytes
 *   HASH <path>                                  OK <size> <sha256>
 *   LIST <folder>                                OK, then "D <name>" or "F <size> <name>" a line, then "."
 *   MOVE <path>|<path>                           OK
 *   DEL <path>                                   OK
 *   BOOT / HOME                                  OK, and the connection ends
 * or NO <why>. Paths are from the card's root and only in Project+/ and apps/project+online/.
 */
#ifdef PEAK_LAB
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <gccore.h>
#include <network.h>
#include <ogc/lwp_watchdog.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "lab.h"
#include "net.h"
#include "sd.h"
#include "crypto/sha256.h"

static int s;
static char in[8192] __attribute__((aligned(32)));
static int have, at;

static int fill(void)
{
	have = net_recv(s, in, sizeof(in), 0);
	at = 0;
	return have > 0 ? 0 : -1;
}

static int line(char *out, int cap)
{
	int n = 0;
	for (;;) {
		if (at >= have && fill() != 0)
			return -1;
		if (in[at] == '\n') {
			++at;
			out[n] = 0;
			return n;
		}
		if (n < cap - 1)
			out[n++] = in[at];
		++at;
	}
}

static int out(const void *data, uint32_t n)
{
	const char *p = data;
	while (n) {
		const int w = net_send(s, p, n > 4096 ? 4096 : n, 0);
		if (w <= 0)
			return -1;
		p += w;
		n -= (uint32_t)w;
	}
	return 0;
}

static int say(const char *text) { return out(text, strlen(text)); }

static int ours(const char *path)
{
	return (strncmp(path, "Project+/", 9) == 0 || strncmp(path, "apps/project+online/", 20) == 0) && !strstr(path, "..") &&
	       !strchr(path, ':') && strlen(path) < 140;
}

static void hex(const uint8_t sha[32], char text[65])
{
	int i;
	for (i = 0; i < 32; ++i)
		sprintf(text + 2 * i, "%02x", sha[i]);
}

/* The bytes that follow a PUT are always read to their end, whatever becomes of the file. */
static int put(char *arg)
{
	char *sha = strchr(arg, ' '), *path = sha ? strchr(sha + 1, ' ') : NULL, full[160], tmp[168], got[65];
	uint32_t left = strtoul(arg, NULL, 10), size;
	uint8_t hash[32];
	FILE *f = NULL;
	int ok;
	if (!path)
		return say("NO not a PUT\n");
	*sha++ = 0;
	*path++ = 0;
	ok = ours(path);
	if (ok) {
		sd_mkdirs(path);
		sd_full(path, full, sizeof(full));
		snprintf(tmp, sizeof(tmp), "%s.tmp", full);
		f = fopen(tmp, "wb");
		ok = f != NULL;
	}
	while (left) {
		uint32_t n;
		if (at >= have && fill() != 0) {
			if (f)
				fclose(f);
			return -1;
		}
		n = have - at;
		if (n > left)
			n = left;
		if (ok && fwrite(in + at, 1, n, f) != n)
			ok = 0;
		at += n;
		left -= n;
	}
	if (f && fclose(f) != 0)
		ok = 0;
	if (!ok)
		return say("NO could not write it\n");
	snprintf(tmp, sizeof(tmp), "%s.tmp", path);
	if (sd_hash(tmp, &size, hash) != 0)
		return say("NO could not read it back\n");
	hex(hash, got);
	if (strcmp(got, sha) != 0)
		return say("NO it came out different\n");
	return say(sd_commit_tmp(path) == 0 ? "OK\n" : "NO could not rename it\n");
}

static int get(const char *path)
{
	static char buf[16384] __attribute__((aligned(32)));
	char full[160], head[32];
	struct stat st;
	FILE *f;
	uint32_t left;
	sd_full(path, full, sizeof(full));
	f = stat(full, &st) == 0 ? fopen(full, "rb") : NULL;
	if (!f)
		return say("NO such file\n");
	left = (uint32_t)st.st_size;
	sprintf(head, "OK %u\n", (unsigned)left);
	if (say(head) != 0) {
		fclose(f);
		return -1;
	}
	while (left) {
		const size_t n = fread(buf, 1, left < sizeof(buf) ? left : sizeof(buf), f);
		if (!n || out(buf, n) != 0) { /* cut short: the PC sees the connection end */
			fclose(f);
			return -1;
		}
		left -= n;
	}
	fclose(f);
	return 0;
}

static int list(const char *path)
{
	char full[160], item[420], text[400];
	struct dirent *e;
	DIR *d;
	sd_full(path, full, sizeof(full));
	d = opendir(full);
	if (!d)
		return say("NO such folder\n");
	if (say("OK\n") != 0) {
		closedir(d);
		return -1;
	}
	while ((e = readdir(d)) != NULL) {
		struct stat st;
		if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, ".."))
			continue;
		snprintf(item, sizeof(item), "%s/%s", full, e->d_name);
		if (stat(item, &st) != 0)
			continue;
		if (S_ISDIR(st.st_mode))
			snprintf(text, sizeof(text), "D %s\n", e->d_name);
		else
			snprintf(text, sizeof(text), "F %u %s\n", (unsigned)st.st_size, e->d_name);
		if (say(text) != 0) {
			closedir(d);
			return -1;
		}
	}
	closedir(d);
	return say(".\n");
}

static int serve(void)
{
	char cmd[400], a[160], b[160], text[120], sha[65];
	for (;;) {
		char *arg;
		int r;
		if (line(cmd, sizeof(cmd)) < 0)
			return -1;
		arg = strchr(cmd, ' ');
		if (arg)
			*arg++ = 0;
		else
			arg = cmd + strlen(cmd);
		if (!strcmp(cmd, "BOOT") || !strcmp(cmd, "HOME")) {
			say("OK\n");
			return cmd[0] == 'B';
		}
		if (!strcmp(cmd, "PUT")) {
			r = put(arg);
		} else if (!strcmp(cmd, "MOVE")) {
			char *to = strchr(arg, '|');
			if (to)
				*to++ = 0;
			if (!to || !ours(arg) || !ours(to)) {
				r = say("NO not Peak+'s\n");
			} else {
				sd_full(arg, a, sizeof(a));
				sd_full(to, b, sizeof(b));
				r = say(rename(a, b) == 0 ? "OK\n" : "NO could not rename it\n");
			}
		} else if (!ours(arg)) {
			r = say("NO not Peak+'s\n");
		} else if (!strcmp(cmd, "GET")) {
			r = get(arg);
		} else if (!strcmp(cmd, "LIST")) {
			r = list(arg);
		} else if (!strcmp(cmd, "DEL")) {
			sd_full(arg, a, sizeof(a));
			r = say(remove(a) == 0 ? "OK\n" : "NO could not delete it\n");
		} else if (!strcmp(cmd, "HASH")) {
			uint8_t hash[32];
			uint32_t size;
			if (sd_hash(arg, &size, hash) != 0) {
				r = say("NO such file\n");
			} else {
				hex(hash, sha);
				snprintf(text, sizeof(text), "OK %u %s\n", (unsigned)size, sha);
				r = say(text);
			}
		} else {
			r = say("NO such command\n");
		}
		if (r != 0)
			return -1;
	}
}

/* A blocking connect to a PC that does not answer can hang for minutes: this one gives up after 5 s. */
static int reach(struct sockaddr_in *sa)
{
	int i, r = -1;
	s = net_socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
	if (s < 0)
		return -1;
	net_fcntl(s, F_SETFL, 4); /* O_NONBLOCK, as IOS numbers it */
	for (i = 0; i < 100; ++i) {
		r = net_connect(s, (struct sockaddr *)sa, sizeof(*sa));
		if (r >= 0 || r == -EISCONN) {
			net_fcntl(s, F_SETFL, 0);
			return 0;
		}
		if (r != -EINPROGRESS && r != -EALREADY)
			break;
		usleep(50 * 1000);
	}
	net_close(s);
	return -1;
}

int lab_run(const char *pc)
{
	char where[80];
	char *port;
	struct sockaddr_in sa;
	int r = -1;
	u64 since;
	if (pc) {
		snprintf(where, sizeof(where), "%s", pc);
	} else {
		if (sd_read("Project+/lab.txt", where, sizeof(where)) <= 0)
			return -1;
		where[strcspn(where, "\r\n")] = 0;
	}
	port = strchr(where, ':');
	if (!port || net_start() != 0)
		return -1;
	*port++ = 0;
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(atoi(port));
	if (!inet_aton(where, &sa.sin_addr))
		return -1;
	for (since = gettime(); r < 0 && ticks_to_secs(gettime() - since) < 40;) {
		if (reach(&sa) != 0) {
			usleep(1000 * 1000);
			continue;
		}
		have = at = 0;
		if (say("PEAKLAB 1\n") == 0)
			r = serve();
		net_close(s);
		since = gettime(); /* cut off: the PC has as long again to come back */
	}
	net_stop();
	return r;
}
#endif
